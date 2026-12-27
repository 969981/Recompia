#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only native NPC destination walk observer for bot_probe (server side only)."""
from __future__ import annotations

import math
import time
from dataclasses import dataclass
from typing import Any, Callable, Sequence

SAMPLE_INTERVAL_S = 0.25
GAP_THRESHOLD_S = 1.0
TARGET_STABLE_TOL = 1.0
MIN_STEP_PROGRESS = 1.0
MIN_PROGRESS_STEPS = 3
MIN_NET_PROGRESS = 50.0
MAX_STEP_SPEED = 1500.0
MIN_JUMP_DIST = 350.0
STALL_STUCK_S = 5.0
MAX_EVIDENCE_ITEMS = 20

STATUS_OBSERVED = "observed"
STATUS_FAILED = "failed"
STATUS_NOT_REACHABLE = "not reachable"
STATUS_TOOL_FAULT = "tool fault"

_WALK_KEYS = ("target", "arrived", "failed", "stuck_seconds", "has_path")
_BUCKETS = (
    "observed_walks", "failures", "incomplete_arrivals", "dropped_paths",
    "goal_changes", "load_jumps", "observation_gaps", "invalid_targets",
)
_Vec3 = tuple[float, float, float]


def _is_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _is_num(v: Any) -> bool:
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def _finite3(v: Sequence[float]) -> bool:
    return len(v) == 3 and all(math.isfinite(c) for c in v)


def _hdist(a: _Vec3, b: _Vec3) -> float:
    return math.hypot(b[0] - a[0], b[2] - a[2])


def _r3(v: _Vec3) -> list[float]:
    return [round(v[0], 1), round(v[1], 1), round(v[2], 1)]


def _parse_walk(walk: Any, prefix: str) -> dict[str, Any]:
    if not isinstance(walk, dict):
        raise ValueError(f"{prefix} walk must be a dict")
    missing = [k for k in _WALK_KEYS if k not in walk]
    if missing:
        raise ValueError(f"{prefix} walk missing keys: {', '.join(missing)}")
    target = walk["target"]
    if not isinstance(target, (list, tuple)) or len(target) != 3 or not all(_is_num(v) for v in target):
        raise ValueError(f"{prefix} walk.target must be a 3-number xyz list")
    for flag in ("arrived", "failed", "has_path"):
        if not isinstance(walk[flag], bool):
            raise ValueError(f"{prefix} walk.{flag} must be bool")
    stuck = walk["stuck_seconds"]
    if not _is_num(stuck) or not math.isfinite(float(stuck)) or float(stuck) < 0.0:
        raise ValueError(f"{prefix} walk.stuck_seconds must be a finite non-negative float")
    return {
        "target": (float(target[0]), float(target[1]), float(target[2])),
        "arrived": walk["arrived"], "failed": walk["failed"],
        "stuck_seconds": float(stuck), "has_path": walk["has_path"],
    }


def _parse_payload(payload: Any) -> list[tuple[tuple[int, int], _Vec3, dict[str, Any] | None]]:
    if not isinstance(payload, dict) or not isinstance(payload.get("npcs"), list):
        raise ValueError("npcs payload must be a dict with an 'npcs' list")
    parsed: list[tuple[tuple[int, int], _Vec3, dict[str, Any] | None]] = []
    seen: set[tuple[int, int]] = set()
    for idx, raw in enumerate(payload["npcs"]):
        if not isinstance(raw, dict):
            raise ValueError(f"npcs[{idx}] is not a dict")
        chara, actor_id = raw.get("chara"), raw.get("actor_id")
        if not _is_int(chara) or not _is_int(actor_id):
            raise ValueError(f"npcs[{idx}] missing integer chara/actor_id")
        key = (int(chara), int(actor_id))
        if key in seen:
            raise ValueError(f"duplicate actor {key} in single npcs sample")
        seen.add(key)
        coords = (raw.get("x"), raw.get("y"), raw.get("z"))
        if not all(_is_num(c) for c in coords):
            raise ValueError(f"npcs[{idx}] actor {key} missing numeric x/y/z")
        pos: _Vec3 = (float(coords[0]), float(coords[1]), float(coords[2]))
        walk = _parse_walk(raw["walk"], f"npcs[{idx}] actor {key}") if "walk" in raw else None
        parsed.append((key, pos, walk))
    return parsed


@dataclass
class _Episode:
    start_t: float
    start_pos: _Vec3
    target: _Vec3
    start_dist: float
    best_dist: float
    progress_steps: int = 0
    observed_progress: float = 0.0
    samples: int = 1
    max_stuck_seconds: float = 0.0
    had_gap: bool = False
    stall_reported: bool = False

    @classmethod
    def start(cls, now: float, pos: _Vec3, target: _Vec3, stuck: float) -> _Episode:
        dist = _hdist(pos, target)
        return cls(now, pos, target, dist, dist, max_stuck_seconds=stuck)

    def step(self, pos: _Vec3, stuck: float, clean: bool) -> float:
        self.samples += 1
        self.max_stuck_seconds = max(self.max_stuck_seconds, stuck)
        cur_dist = _hdist(pos, self.target)
        if clean and cur_dist <= self.best_dist - MIN_STEP_PROGRESS:
            self.observed_progress += self.best_dist - cur_dist
            self.best_dist = cur_dist
            self.progress_steps += 1
        else:
            if not clean:
                self.had_gap = True
            self.best_dist = min(self.best_dist, cur_dist)
        return cur_dist

    def summary(self, actor: tuple[int, int], end_t: float, end_pos: _Vec3, end_dist: float) -> dict[str, Any]:
        return {
            "actor": [actor[0], actor[1]], "start_t": round(self.start_t, 3), "end_t": round(end_t, 3),
            "duration_s": round(max(0.0, end_t - self.start_t), 3),
            "start_pos": _r3(self.start_pos), "end_pos": _r3(end_pos), "target": _r3(self.target),
            "start_horiz_dist": round(self.start_dist, 1), "end_horiz_dist": round(end_dist, 1),
            "observed_progress": round(self.observed_progress, 1), "progress_steps": self.progress_steps,
            "samples": self.samples, "max_stuck_seconds": round(self.max_stuck_seconds, 2), "had_gap": self.had_gap,
        }


@dataclass
class _ActorState:
    last_sample_idx: int
    last_t: float
    last_pos: _Vec3 | None
    episode: _Episode | None = None


class WalkTracker:
    """Tracks per-(chara, actor_id) native walk telemetry across monotonic samples."""

    def __init__(self, *, stall_stuck_s: float = STALL_STUCK_S, gap_threshold_s: float = GAP_THRESHOLD_S,
                 min_progress_steps: int = MIN_PROGRESS_STEPS, min_net_progress: float = MIN_NET_PROGRESS,
                 max_evidence: int = MAX_EVIDENCE_ITEMS) -> None:
        self.stall_stuck_s = float(stall_stuck_s)
        self.gap_threshold_s = float(gap_threshold_s)
        self.min_progress_steps = int(min_progress_steps)
        self.min_net_progress = float(min_net_progress)
        self.max_evidence = max(1, int(max_evidence))

        self.sample_count = 0
        self.first_t: float | None = None
        self.last_t: float | None = None
        self.tool_fault: str | None = None

        self._actors: dict[tuple[int, int], _ActorState] = {}
        self._seen_actors: set[tuple[int, int]] = set()
        self._walk_actors: set[tuple[int, int]] = set()
        self._walk_missing: set[tuple[int, int]] = set()
        self._events: dict[str, list[dict[str, Any]]] = {k: [] for k in _BUCKETS}
        self._counts: dict[str, int] = {k: 0 for k in _BUCKETS}

    def _set_fault(self, msg: str) -> None:
        if self.tool_fault is None:
            self.tool_fault = msg

    def _record(self, bucket: str, item: dict[str, Any]) -> None:
        self._counts[bucket] += 1
        if len(self._events[bucket]) < self.max_evidence:
            self._events[bucket].append(item)

    def add_sample(self, t: float, payload: Any) -> None:
        if self.tool_fault is not None:
            return
        if not _is_num(t) or not math.isfinite(float(t)):
            self._set_fault("sample timestamp must be a finite number")
            return
        now = float(t)

        is_sample_gap = False
        if self.last_t is not None:
            dt = now - self.last_t
            if dt < 0.0:
                self._set_fault(f"non-monotonic sample timestamp ({now:.3f} < {self.last_t:.3f})")
                return
            if dt > self.gap_threshold_s:
                is_sample_gap = True
                self._record("observation_gaps", {"kind": "sample_gap", "from_t": round(self.last_t, 3),
                                                  "to_t": round(now, 3), "dt": round(dt, 3)})

        try:
            parsed = _parse_payload(payload)
        except ValueError as exc:
            self._set_fault(str(exc))
            return

        sample_idx = self.sample_count
        self.sample_count += 1
        if self.first_t is None:
            self.first_t = now
        self.last_t = now

        for key, pos, walk in parsed:
            self._seen_actors.add(key)
            if walk is None:
                if key not in self._walk_missing:
                    self._walk_missing.add(key)
                    self._record("observation_gaps", {"kind": "walk_missing", "actor": [key[0], key[1]], "t": round(now, 3)})
                st = self._actors.get(key)
                if st is not None and st.episode is not None:
                    st.episode.had_gap = True
                continue
            self._walk_actors.add(key)
            self._update_actor(sample_idx, now, is_sample_gap, key, pos, walk)

    def _update_actor(self, sample_idx: int, now: float, is_sample_gap: bool,
                      key: tuple[int, int], pos: _Vec3, walk: dict[str, Any]) -> None:
        target: _Vec3 = walk["target"]
        arrived, failed, has_path, stuck = walk["arrived"], walk["failed"], walk["has_path"], walk["stuck_seconds"]
        was_walk_missing = key in self._walk_missing
        self._walk_missing.discard(key)

        state = self._actors.get(key)
        missed = (sample_idx - 1 - state.last_sample_idx) if state is not None else 0
        if missed > 0 and state is not None:
            if not was_walk_missing:
                self._record("observation_gaps", {
                    "kind": "actor_missing", "actor": [key[0], key[1]],
                    "from_t": round(state.last_t, 3), "to_t": round(now, 3),
                    "dt": round(now - state.last_t, 3), "missed_samples": missed,
                })
            if state.episode is not None:
                state.episode.had_gap = True

        if not _finite3(pos):
            self._actors[key] = _ActorState(sample_idx, now, None)
            return

        is_jump = False
        if state is not None and state.last_pos is not None:
            dt = max(0.0, now - state.last_t)
            step_dist = _hdist(state.last_pos, pos)
            jump_limit = max(MIN_JUMP_DIST, MAX_STEP_SPEED * dt)
            if step_dist > jump_limit:
                is_jump = True
                self._record("load_jumps", {
                    "actor": [key[0], key[1]], "from_t": round(state.last_t, 3), "to_t": round(now, 3),
                    "dt": round(dt, 3), "step_dist": round(step_dist, 1), "limit": round(jump_limit, 1),
                })
                state.episode = None

        if state is None:
            state = _ActorState(sample_idx, now, pos)
            self._actors[key] = state
        else:
            state.last_sample_idx, state.last_t, state.last_pos = sample_idx, now, pos

        ep = state.episode
        clean_step = not (is_sample_gap or missed or is_jump)

        if failed:
            if ep is not None:  # Native failure counts only on an already-tracked active path.
                rec: dict[str, Any] = {
                    "kind": "native_failed", "actor": [key[0], key[1]], "t": round(now, 3), "pos": _r3(pos),
                    "has_path": has_path, "stuck_seconds": round(stuck, 2),
                    "episode": ep.summary(key, now, pos, _hdist(pos, ep.target)),
                }
                if _finite3(target):
                    rec["target"] = _r3(target)
                self._record("failures", rec)
            state.episode = None
            return

        if arrived:
            if ep is not None:
                target_valid = _finite3(target)
                target_cleared = (not has_path) and target == (0.0, 0.0, 0.0) and ep.target != (0.0, 0.0, 0.0)
                if not target_valid and not target_cleared:
                    self._record("invalid_targets", {"actor": [key[0], key[1]], "t": round(now, 3)})
                elif target_valid and not target_cleared and (delta := math.dist(target, ep.target)) > TARGET_STABLE_TOL:
                    self._record("goal_changes", {"actor": [key[0], key[1]], "t": round(now, 3),
                                                  "old_target": _r3(ep.target), "new_target": _r3(target), "delta": round(delta, 1)})
                else:
                    cur_dist = ep.step(pos, stuck, clean_step)
                    ok = (ep.progress_steps >= self.min_progress_steps
                          and ep.observed_progress >= self.min_net_progress
                          and (ep.start_dist - cur_dist) >= self.min_net_progress)
                    self._record("observed_walks" if ok else "incomplete_arrivals", ep.summary(key, now, pos, cur_dist))
            state.episode = None
            return

        if has_path:
            if not _finite3(target):
                self._record("invalid_targets", {"actor": [key[0], key[1]], "t": round(now, 3)})
                state.episode = None
                return
            if ep is None:
                state.episode = _Episode.start(now, pos, target, stuck)
            elif (delta := math.dist(target, ep.target)) > TARGET_STABLE_TOL:
                self._record("goal_changes", {"actor": [key[0], key[1]], "t": round(now, 3),
                                              "old_target": _r3(ep.target), "new_target": _r3(target), "delta": round(delta, 1)})
                state.episode = _Episode.start(now, pos, target, stuck)
            else:
                cur_dist = ep.step(pos, stuck, clean_step)
                if stuck >= self.stall_stuck_s and not ep.stall_reported:
                    ep.stall_reported = True
                    self._record("failures", {
                        "kind": "native_stalled", "actor": [key[0], key[1]], "t": round(now, 3),
                        "pos": _r3(pos), "target": _r3(ep.target), "stuck_seconds": round(stuck, 2),
                        "threshold_seconds": self.stall_stuck_s, "episode": ep.summary(key, now, pos, cur_dist),
                    })
            return

        if ep is not None:
            self._record("dropped_paths", ep.summary(key, now, pos, _hdist(pos, ep.target)))
            state.episode = None

    def decisive(self) -> bool:
        return self.tool_fault is not None or bool(self._counts["failures"])

    def result(self) -> dict[str, Any]:
        window_s = round(self.last_t - self.first_t, 3) if (self.first_t is not None and self.last_t is not None) else 0.0
        active, active_total = [], 0
        for key, st in sorted(self._actors.items()):
            if st.episode is not None and st.last_pos is not None and st.last_sample_idx == self.sample_count - 1:
                active_total += 1
                if len(active) < self.max_evidence:
                    active.append(st.episode.summary(key, st.last_t, st.last_pos, _hdist(st.last_pos, st.episode.target)))

        evidence: dict[str, Any] = {
            "samples": self.sample_count, "window_s": window_s,
            "actors_seen": len(self._seen_actors), "actors_with_walk": len(self._walk_actors),
            "active_paths_at_end": active, "counts": {**self._counts, "active_paths_at_end": active_total},
            "max_evidence": self.max_evidence, **{k: list(self._events[k]) for k in _BUCKETS},
        }
        if self.tool_fault is not None:
            return {"status": STATUS_TOOL_FAULT, "reason": self.tool_fault, "evidence": evidence}
        if self.sample_count == 0:
            return {"status": STATUS_TOOL_FAULT, "reason": "no samples collected", "evidence": evidence}
        if self._seen_actors and not self._walk_actors:
            reason = (f"missing native walk telemetry: {len(self._seen_actors)} NPC actor(s) seen across "
                      f"{self.sample_count} sample(s), but none ever included 'walk' data")
            return {"status": STATUS_TOOL_FAULT, "reason": reason, "evidence": evidence}

        notes = [f"{self._counts[k]} {lbl}" for k, lbl in (
            ("observation_gaps", "observation gap(s)"), ("goal_changes", "goal change(s)"), ("load_jumps", "load jump(s)")
        ) if self._counts[k]]
        suffix = f" ({'; '.join(notes)})" if notes else ""

        if self._counts["failures"]:
            f0 = self._events["failures"][0]
            a = tuple(f0["actor"])
            reason = (f"native walk failure for actor {a} at t={f0['t']}s" if f0["kind"] == "native_failed"
                      else f"stalled active path for actor {a} at t={f0['t']}s "
                           f"(stuck_seconds={f0['stuck_seconds']} >= {f0['threshold_seconds']})")
            if self._counts["failures"] > 1:
                reason += f"; {self._counts['failures']} failure event(s) total"
            return {"status": STATUS_FAILED, "reason": reason + suffix, "evidence": evidence}

        if self._counts["observed_walks"]:
            w0 = self._events["observed_walks"][0]
            reason = (f"observed native walk arrival for actor {tuple(w0['actor'])}: "
                      f"{w0['observed_progress']} units horizontal progress across {w0['progress_steps']} samples "
                      f"in {w0['duration_s']}s")
            return {"status": STATUS_OBSERVED, "reason": reason + suffix, "evidence": evidence}

        reasons = (
            (not self._seen_actors, "no NPCs present during observation window"),
            (self._counts["incomplete_arrivals"], "native arrival seen without sustained continuous horizontal progress toward a stable destination"),
            (active_total, f"{active_total} active NPC path(s) did not reach native arrival within {window_s}s"),
            (self._counts["dropped_paths"], "active NPC path(s) ended without native arrival or failure"),
            (self._counts["load_jumps"], "NPC path was interrupted by a load jump before sustained continuous progress and native arrival"),
            (self._counts["goal_changes"], "NPC destination changed before sustained continuous progress and native arrival"),
        )
        reason = next((msg for cond, msg in reasons if cond),
                      "no NPC started an active non-arrived path with a valid destination during observation window")
        return {"status": STATUS_NOT_REACHABLE, "reason": reason + suffix, "evidence": evidence}


def classify(samples: Sequence[tuple[float, Any]], *, stall_stuck_s: float = STALL_STUCK_S,
             gap_threshold_s: float = GAP_THRESHOLD_S, min_progress_steps: int = MIN_PROGRESS_STEPS,
             min_net_progress: float = MIN_NET_PROGRESS, max_evidence: int = MAX_EVIDENCE_ITEMS) -> dict[str, Any]:
    """Classify a sequence of (monotonic_t, npcs_payload) samples offline."""
    tracker = WalkTracker(stall_stuck_s=stall_stuck_s, gap_threshold_s=gap_threshold_s,
                          min_progress_steps=min_progress_steps, min_net_progress=min_net_progress,
                          max_evidence=max_evidence)
    for t, payload in samples:
        tracker.add_sample(t, payload)
        if tracker.tool_fault is not None:
            break
    return tracker.result()


def observe(server: Any, seconds: float = 45.0, *, interval: float = SAMPLE_INTERVAL_S,
            clock: Callable[[], float] = time.monotonic, sleep: Callable[[float], None] = time.sleep) -> dict[str, Any]:
    """Read-only monotonic observer of native NPC walk telemetry via server.call('npcs', walk=True)."""
    if not _is_num(seconds) or not math.isfinite(float(seconds)) or float(seconds) < 0.0:
        return {"status": STATUS_TOOL_FAULT, "reason": f"invalid observation window: {seconds!r}", "evidence": {"samples": 0}}
    if not _is_num(interval) or not math.isfinite(float(interval)) or float(interval) <= 0.0:
        return {"status": STATUS_TOOL_FAULT, "reason": f"invalid sample interval: {interval!r}", "evidence": {"samples": 0}}

    tracker = WalkTracker()
    start_t = float(clock())
    deadline = start_t + float(seconds)
    next_t = start_t

    while True:
        if hasattr(server, "alive") and not server.alive():
            tracker._set_fault("server exited during NPC walk observation")
            return tracker.result()

        now = float(clock())
        try:
            payload = server.call("npcs", walk=True)
        except Exception as exc:
            tracker._set_fault(f"server.call('npcs', walk=True) failed: {exc}")
            return tracker.result()

        tracker.add_sample(now - start_t, payload)
        if tracker.decisive():
            return tracker.result()

        now = float(clock())
        if now >= deadline:
            return tracker.result()

        next_t = max(now, next_t + float(interval))
        wait_s = min(next_t - now, deadline - now)
        if wait_s > 0.0:
            sleep(wait_s)
