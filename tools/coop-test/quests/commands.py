# SPDX-License-Identifier: GPL-3.0-or-later
"""Compact typed player actions for one real co-op client, returning JSON-safe evidence.

Each public method on PlayerCommands takes positional int arguments only (called by name from an
external parser) and uses existing coop-test helpers without hardcoded game IDs or coordinates.
"""
from __future__ import annotations

import math
import os
import sys
import time
from typing import Any, Callable

_here = os.path.dirname(os.path.abspath(__file__))
for _p in (os.path.join(_here, ".."), os.path.join(_here, "..", "scenarios")):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import bot_cases    # noqa: E402
import bot_client   # noqa: E402
import bot_request  # noqa: E402
import common       # noqa: E402
import request_talk  # noqa: E402

from .errors import ActError, GameGone, SetupError  # noqa: E402
from .port import CoopPort                          # noqa: E402
from .command_checks import CommandChecks
from .command_actions import PlayerActions

_CLEAR_MAX_HITS = 3
_PICKUP_HOLD_FRAMES = 100
_STAND_WAIT_S = 10.0
_STAGE_WAIT_S = 10.0
_STAGE_SETTLE_S = 3.0
_PICKUP_WAIT_S = 15.0
_PICKUP_SETTLE_S = 1.0
_TALK_IDLE_WAIT_S = 10.0
_TALK_TIMEOUT_S = 60.0
_HAND_IN_READY_WAIT_S = 10.0
_HAND_IN_POST_TALK_S = 10.0
_POLL_S = 0.25

# Server request state schema IDs (pkp_world_requests.cpp)
_REQ_STATE_ACCEPTED = 3
_REQ_STATE_READY = 4
_REQ_STATE_DONE = 5


def _int(value: Any, name: str, *, min_value: int | None = None) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValueError(f"{name} must be an int, got {value!r}")
    if min_value is not None and value < min_value:
        raise ValueError(f"{name} must be >= {min_value}, got {value}")
    return value


class PlayerCommands(CommandChecks, PlayerActions):
    """Reusable typed actions for one real joined client on a co-op server."""

    def __init__(
        self,
        run: Any,
        *,
        sleep: Callable[[float], None] = time.sleep,
        choice_picker: Callable[[dict[str, Any]], int] | None = None,
    ) -> None:
        players = getattr(run, "players", None)
        if not players:
            raise SetupError("run has no joined player")
        self.run = run
        self.server = run.server
        self.player = players[0]
        self._sleep = sleep
        self._choice_picker = choice_picker
        self.port = CoopPort(run, sleep=sleep)
        self._pending_choices: list[int] = []

    def choice(self, index: int) -> dict[str, Any]:
        """Queue an explicit dialogue choice index for the next talk, accept, hand-in, or show-item."""
        index = _int(index, "choice", min_value=0)
        if index > 255:
            raise ValueError(f"choice must be <= 255, got {index}")
        self._pending_choices.append(index)
        return {"choice": index, "queued": list(self._pending_choices)}

    def pending_choices(self) -> list[int]:
        return list(self._pending_choices)

    def _take_choices(self) -> list[int]:
        queued = list(self._pending_choices)
        self._pending_choices.clear()
        return queued

    def _check_alive(self) -> None:
        if hasattr(self.server, "alive") and not self.server.alive():
            raise GameGone("server exited")
        if hasattr(self.player, "running") and not self.player.running():
            raise GameGone("client exited")

    def _slot(self) -> int:
        self._check_alive()
        return _int(common.slot_of(self.player), "slot", min_value=0)

    def _pos(self, slot: int | None = None) -> tuple[int, dict[str, Any], tuple[int, int, int]]:
        self._check_alive()
        s = self._slot() if slot is None else slot
        pos = bot_client.player_pos(self.server, s)
        if pos is None:
            raise SetupError(f"slot {s} has no server position")
        return s, pos, common.cell_of(pos)

    @staticmethod
    def _ahead(cell: tuple[int, int, int]) -> tuple[int, int, int]:
        return (cell[0], cell[1], cell[2] + 1)

    def _choose(self, ability: int) -> None:
        try:
            common.choose(self.player, ability)
        except AssertionError as exc:
            raise SetupError(str(exc)) from exc

    def _active_talks(self) -> list[int]:
        log = self.server.read_log()
        started = {int(m.group(1)) for m in bot_request._RE_ANY_START.finditer(log)}
        ended = {int(m.group(1)) for m in bot_request._RE_TALK_OVER.finditer(log)}
        return sorted(started - ended)

    def settle(self) -> dict[str, Any]:
        self._check_alive()
        try:
            seen = list(common.settle(self.player))
        except AssertionError as exc:
            raise ActError(str(exc)) from exc
        return {"screens": seen, "settled": True}

    def stand(self, x: int, y: int, z: int) -> dict[str, Any]:
        x = _int(x, "x")
        y = _int(y, "y")
        z = _int(z, "z")
        slot = self._slot()
        target = (x, y, z)
        common.stand(self.run, slot, target)

        last_pos: dict[str, Any] | None = None
        last_cell: tuple[int, int, int] | None = None

        def _at_target() -> tuple[dict[str, Any], tuple[int, int, int]] | None:
            nonlocal last_pos, last_cell
            self._check_alive()
            pos = bot_client.player_pos(self.server, slot)
            if pos is None:
                return None
            cell = common.cell_of(pos)
            last_pos, last_cell = pos, cell
            return (pos, cell) if cell == target else None

        try:
            pos, cell = common.wait(f"slot {slot} at cell {list(target)}", _STAND_WAIT_S, _at_target)
        except AssertionError as exc:
            raise ActError(
                f"stand({x}, {y}, {z}) did not land slot {slot} at {list(target)} "
                f"(actual cell={list(last_cell) if last_cell else None}, pos={last_pos})"
            ) from exc

        return {
            "slot": slot,
            "target": [x, y, z],
            "cell": list(cell),
            "ahead": list(self._ahead(cell)),
            "pos": {"x": float(pos["x"]), "y": float(pos["y"]), "z": float(pos["z"])},
        }

    def position(self) -> dict[str, Any]:
        """Current world coordinates as observed by the server."""
        slot, pos, cell = self._pos()
        return {"slot": slot, "cell": list(cell), **{k: float(pos[k]) for k in ("x", "y", "z")}}

    def at(self, x: int, y: int, z: int, tolerance: int) -> dict[str, Any]:
        """Wait for a server position within tolerance in world units."""
        _int(tolerance, "tolerance", min_value=0)
        def observed():
            pos = self.position()
            distance = math.dist((x, y, z), (pos["x"], pos["y"], pos["z"]))
            return pos if distance <= tolerance else None

        try:
            return common.wait("server position", _STAND_WAIT_S, observed)
        except AssertionError as exc:
            raise ActError(f"expected {(x, y, z)} within {tolerance}, got {self.position()}") from exc

    def stick(self, lx: int, ly: int, frames: int) -> dict[str, Any]:
        """The game counts the frames. The server reports the resulting position."""
        if _int(frames, "frames", min_value=1) > 600 or any(
            abs(_int(v, "axis")) > 32767 for v in (lx, ly)
        ):
            raise ValueError("stick axis or duration out of range")
        p = self.player
        before = self.position()
        if p.call("pad.state")["active"]:
            raise SetupError("another controller action is still active")
        try:
            p.call("pad.stick", lx=lx, ly=ly, frames=frames)
            common.wait("stick release", frames / 10 + 5, lambda: not p.call("pad.state")["active"])
        finally:
            p.call("pad.clear")
        return {"frames": frames, "before": before, "after": self.position()}

    def move_to(self, speed, x, y, z, radius, walk):
        return self._move(speed, lambda: (x, y, z), radius, walk)

    def follow_npc(self, chara):
        return self.port.follow_npc(_int(chara, "chara", min_value=0))

    def approach_npc(self, chara):
        return self.port.approach_npc(_int(chara, "chara", min_value=1))

    def move_npc(self, speed, chara, radius, walk):
        return self._move(speed, lambda: self.port.where_is(chara), radius, walk, chara)

    def _move(self, speed, target, radius, walk, chara=None):
        """Track a live destination. Only the player may be moved by setup."""
        if not 1 <= speed <= 100 or radius < 1 or walk not in (0, 1):
            raise ValueError("invalid speed, radius or movement mode")
        x, y, z = target()
        if walk:
            if self.player.call("pad.state")["active"]:
                raise SetupError("another controller action is active")
            self.player.walk(x, z, radius, 30, target=target, speed=speed)
        else:
            # Leave room for the resident. stand() uses the same heading toward +Z.
            offset = min(100, radius / 2) if chara else 0
            self.port.tp(x, y, z - offset, yaw=math.pi)

        def arrived():
            goal = target()
            pos = self.position()
            distance = math.dist((pos["x"], pos["y"], pos["z"]), goal)
            if distance <= radius:
                return dict(position=pos, target=list(goal), distance=distance,
                            radius=radius, chara=chara, walk=walk)
            return None

        return common.wait("server to confirm arrival within range", 5, arrived)

    def scan(self, radius: int) -> dict[str, Any]:
        radius = _int(radius, "radius", min_value=0)
        slot, _, cell = self._pos()
        cx, cy, cz = cell
        rel = common.around(self.run, cell, reach=radius)
        cells = [
            {"x": cx + dx, "y": cy + dy, "z": cz + dz, "block": int(blk)}
            for (dx, dy, dz), blk in sorted(rel.items())
            if blk != 0
        ]
        return {
            "slot": slot,
            "origin": [cx, cy, cz],
            "ahead": list(self._ahead(cell)),
            "radius": radius,
            "cells": cells,
        }

    def clear(self, ability: int) -> dict[str, Any]:
        ability = _int(ability, "ability", min_value=0)
        slot, _, cell = self._pos()
        target = self._ahead(cell)
        before = int(common.block(self.run, *target))
        if before == 0:
            return {
                "slot": slot,
                "target": list(target),
                "ability": ability,
                "before": 0,
                "after": 0,
                "hits": 0,
                "credits": 0,
                "cleared": True,
            }

        self._choose(ability)
        steps: list[dict[str, int]] = []
        after = before
        for _ in range(_CLEAR_MAX_HITS):
            hit = common.strike(self.run, self.player, target)
            after = int(hit["block"])
            steps.append({"block": after, "credits": int(hit["credits"])})
            if after == 0:
                break
        if after != 0:
            raise ActError(
                f"cell {list(target)} still holds block {after} after {len(steps)} hit(s) "
                f"with ability {ability}"
            )
        return {
            "slot": slot,
            "target": list(target),
            "ability": ability,
            "before": before,
            "after": after,
            "hits": len(steps),
            "credits": sum(s["credits"] for s in steps),
            "cleared": True,
        }

    def stage(self, block: int) -> dict[str, Any]:
        """Setup only: place a block in the empty cell ahead via native server setblock."""
        block = _int(block, "block", min_value=1)
        slot, _, cell = self._pos()
        target = self._ahead(cell)
        before = int(common.block(self.run, *target))
        if before != 0:
            raise SetupError(
                f"cannot stage block {block} at {list(target)}: cell is not empty (holds {before})"
            )

        self.server.console(f"setblock {target[0]} {target[1]} {target[2]} {block}")
        try:
            common.wait(
                f"staged block {block} at {list(target)}",
                _STAGE_WAIT_S,
                lambda: int(common.block(self.run, *target)) == block,
            )
        except AssertionError as exc:
            raise SetupError(str(exc)) from exc

        self._sleep(_STAGE_SETTLE_S)
        after = int(common.block(self.run, *target))
        if after != block:
            raise SetupError(
                f"staged block {block} at {list(target)} changed to {after} while settling"
            )
        return {
            "slot": slot,
            "target": list(target),
            "before": before,
            "block": after,
            "staged": True,
        }

    def break_block(self, block: int, ability: int, max_hits: int) -> dict[str, Any]:
        block = _int(block, "block", min_value=1)
        ability = _int(ability, "ability", min_value=0)
        max_hits = _int(max_hits, "max_hits", min_value=1)
        slot, _, cell = self._pos()
        target = self._ahead(cell)
        before = int(common.block(self.run, *target))
        if before != block:
            raise SetupError(f"target ahead {list(target)} holds {before}, expected {block}")

        self._choose(ability)
        steps: list[dict[str, int]] = []
        after = before
        for _ in range(max_hits):
            hit = common.strike(self.run, self.player, target)
            after = int(hit["block"])
            steps.append({"block": after, "credits": int(hit["credits"])})
            if after == 0:
                break
        if after != 0:
            raise ActError(
                f"block {block} at {list(target)} did not break within {max_hits} hit(s) "
                f"with ability {ability} (now {after})"
            )
        return {
            "slot": slot,
            "target": list(target),
            "block": block,
            "ability": ability,
            "max_hits": max_hits,
            "before": before,
            "after": after,
            "hits": len(steps),
            "credits": sum(s["credits"] for s in steps),
            "steps": steps,
        }

    def pickup(self, item: int, count: int) -> dict[str, Any]:
        item = _int(item, "item", min_value=1)
        count = _int(count, "count", min_value=1)
        slot = self._slot()
        before = int(common.bag_count(self.run, slot, item))
        expected = before + count

        self.player.press("Y", _PICKUP_HOLD_FRAMES)

        deadline = time.monotonic() + _PICKUP_WAIT_S
        after = before
        while True:
            self._check_alive()
            after = int(common.bag_count(self.run, slot, item))
            if after > expected:
                raise ActError(
                    f"item {item} gained {after - before}, expected exact {count} "
                    f"(before={before}, after={after})"
                )
            if after == expected:
                break
            if time.monotonic() >= deadline:
                raise ActError(
                    f"item {item} gained {after - before}, expected exact {count} "
                    f"(before={before}, after={after})"
                )
            self._sleep(_POLL_S)

        self._sleep(_PICKUP_SETTLE_S)
        after = int(common.bag_count(self.run, slot, item))
        if after != expected:
            raise ActError(
                f"item {item} count became {after} after settle, expected exact {expected} "
                f"(before={before}, gained={after - before})"
            )
        return {
            "slot": slot,
            "item": item,
            "expected_gain": count,
            "before": before,
            "after": after,
            "gained": after - before,
        }

    def setup_item(self, item: int, count: int) -> dict[str, Any]:
        """Setup only: grant items via native server bag.give and verify exact server delta."""
        item = _int(item, "item", min_value=1)
        count = _int(count, "count", min_value=1)
        slot = self._slot()
        before = int(common.bag_count(self.run, slot, item))
        self.port.give(item, count)
        self._check_alive()
        after = int(common.bag_count(self.run, slot, item))
        delta = after - before
        if delta != count:
            raise SetupError(
                f"setup-item {item} {count} changed server bag by {delta}, "
                f"expected exact {count} (before={before}, after={after})"
            )
        return {
            "slot": slot,
            "item": item,
            "count": count,
            "before": before,
            "after": after,
            "delta": delta,
            "setup_only": True,
        }

    def bag(self, item: int) -> dict[str, Any]:
        item = _int(item, "item", min_value=1)
        slot = self._slot()
        count = int(common.bag_count(self.run, slot, item))
        return {"slot": slot, "item": item, "count": count}

    def nearby(self, radius: int) -> dict[str, Any]:
        radius = _int(radius, "radius", min_value=0)
        slot, pos, cell = self._pos()
        px, py, pz = float(pos["x"]), float(pos["y"]), float(pos["z"])
        resp = self.server.call("npcs")
        raw_npcs = resp.get("npcs", []) if isinstance(resp, dict) else []

        ranked: list[tuple[tuple[float, int, int, float, float, float], dict[str, Any]]] = []
        for npc in raw_npcs:
            if not isinstance(npc, dict):
                continue
            if not all(k in npc for k in ("chara", "x", "y", "z")):
                continue
            chara = int(npc["chara"])
            nx, ny, nz = float(npc["x"]), float(npc["y"]), float(npc["z"])
            dist = math.dist((px, py, pz), (nx, ny, nz))
            if dist > radius:
                continue
            entry: dict[str, Any] = {
                "chara": chara,
                "distance": round(dist, 2),
                "x": nx,
                "y": ny,
                "z": nz,
            }
            actor_id = npc.get("actor_id")
            actor_key = -1
            if isinstance(actor_id, int) and not isinstance(actor_id, bool):
                entry["actor_id"] = actor_id
                actor_key = actor_id
            ranked.append(((dist, chara, actor_key, nx, ny, nz), entry))

        ranked.sort(key=lambda item: item[0])
        return {
            "slot": slot,
            "origin": {"x": px, "y": py, "z": pz},
            "cell": list(cell),
            "radius": radius,
            "npcs": [entry for _, entry in ranked],
        }

    def talk(self, chara: int, *, expected_actor: int | None = None) -> dict[str, Any]:
        chara = _int(chara, "chara", min_value=1)
        slot = self._slot()
        queued = self._take_choices()

        idle_deadline = time.monotonic() + _TALK_IDLE_WAIT_S
        while active := self._active_talks():
            self._check_alive()
            if time.monotonic() >= idle_deadline:
                raise SetupError(f"prior talk(s) {active} still active before talking to {chara}")
            self._sleep(_POLL_S)

        actor = request_talk.prepare_target(self.port, chara, expected_actor)
        ev: dict[str, Any] = {
            "slot": slot,
            "chara": chara,
            "configured_choices": list(queued),
            "picked_choices": [],
            "choices": [],
            "screens_seen": [],
        }
        drive_kwargs: dict[str, Any] = {
            "slot": slot,
            "resident": chara,
            "expected_actor": actor,
            "choices": queued,
            "talk_s": _TALK_TIMEOUT_S,
            "ev": ev,
            "strict_choices": True,
            "sleep": self._sleep,
        }
        if self._choice_picker is not None:
            drive_kwargs["choice_picker"] = self._choice_picker
        err = request_talk.drive_talk(self.server, self.port, **drive_kwargs)
        if err is not None:
            self._check_alive()
            raise ActError(str(err.get("reason") or f"talk with creature {chara} failed"))

        settle_err = request_talk._settle_until_idle(
            self.server,
            self.port,
            ev,
            min_wait_s=0.0,
            quiet_s=0.5,
            deadline=time.monotonic() + request_talk._POST_CLOSE_S,
            where="after talk",
            sleep=self._sleep,
        )
        if settle_err is not None:
            self._check_alive()
            raise ActError(str(settle_err.get("reason") or f"screen stayed open after talk with {chara}"))

        return {
            "slot": slot,
            "chara": chara,
            "talk_id": ev["talk_id"],
            "event": ev["event"],
            "scene": ev["scene"],
            "end": ev["talk_end"],
            "answers": ev["answers"],
            "by_default": ev["by_default"],
            "choices": list(ev.get("picked_choices", [])),
        }

    def quest(self, quest_id: int) -> dict[str, Any]:
        """Read a quest's current server record."""
        quest_id = _int(quest_id, "quest", min_value=1)
        self._check_alive()
        rec = bot_cases._read_quest_get(self.server, quest_id, "read")
        return {
            "quest": quest_id,
            "state": int(rec["state"]),
            "list": str(rec["list"]),
            "met": bool(rec["met"]),
        }

    def quest_start(self, quest_id: int) -> dict[str, Any]:
        """Setup only: open an unstarted quest natively via quest.start (never quest.state)."""
        quest_id = _int(quest_id, "quest", min_value=1)
        self._check_alive()
        before = bot_cases._read_quest_get(self.server, quest_id, "before quest.start")
        s0 = int(before["state"])
        if s0 == 4:
            raise SetupError(f"quest {quest_id} is already complete in this world")
        if s0 == 3:
            return {
                "quest": quest_id,
                "before": s0,
                "after": s0,
                "list": str(before["list"]),
                "met": bool(before["met"]),
                "started": False,
            }
        if s0 == 2 or before["list"] or before["met"]:
            raise SetupError(
                f"quest {quest_id} is already queued "
                f"(state={s0}, list={before['list']!r}, met={before['met']})"
            )
        self.port.start(quest_id)
        after = bot_cases._read_quest_get(self.server, quest_id, "after quest.start")
        s1 = int(after["state"])
        if s1 not in (3, 4):
            raise SetupError(f"quest {quest_id} stayed in state {s1} after quest.start")
        return {
            "quest": quest_id,
            "before": s0,
            "after": s1,
            "list": str(after["list"]),
            "met": bool(after["met"]),
            "started": True,
        }

    def accept(self, request_id: int) -> dict[str, Any]:
        """Activate a unique request (2 -> 3) via scenarios/request_talk._run_request."""
        request_id = _int(request_id, "request", min_value=1)
        self._check_alive()
        queued = self._take_choices()
        case: dict[str, Any] = {"kind": "request", "request": request_id}
        if queued:
            case["choices"] = queued
        req_kwargs: dict[str, Any] = {
            "case": case,
            "strict_choices": True,
            "sleep": self._sleep,
        }
        if self._choice_picker is not None:
            req_kwargs["choice_picker"] = self._choice_picker
        if self.port.follow_target is not None:
            req_kwargs["player_port"] = self.port
        res = request_talk._run_request(self.run, **req_kwargs)
        status = res.get("status")
        reason = str(res.get("reason") or "")
        ev = res.get("evidence") if isinstance(res.get("evidence"), dict) else {}

        if status != bot_cases.OBSERVED:
            self._check_alive()
            detail = {k: ev.get(k) for k in ("resident", "talk_id", "answers", "by_default",
                                             "screens_seen", "request_after", "configured_choices", "picked_choices")}
            reason = f"{reason or status} ({detail})"
            if status in (bot_cases.NOT_REACHABLE, bot_cases.TOOL_FAULT):
                raise SetupError(reason or f"request {request_id} accept failed ({status})")
            raise ActError(reason or f"request {request_id} accept failed ({status})")

        after = ev.get("request_after")
        after_state = after.get("state") if isinstance(after, dict) else None
        if (
            after_state != _REQ_STATE_ACCEPTED
            or ev.get("talk_end") != "done"
            or ev.get("by_default") != 0
            or not isinstance(ev.get("answers"), int)
            or ev["answers"] <= 0
            or ev.get("port_alarms")
        ):
            raise ActError(
                f"request {request_id} did not produce clean activation evidence "
                f"(after={after_state!r}, talk_end={ev.get('talk_end')!r}, "
                f"answers={ev.get('answers')!r}, by_default={ev.get('by_default')!r})"
            )

        before = ev.get("request_before")
        return {
            "slot": ev.get("slot"),
            "request": request_id,
            "resident": ev.get("resident"),
            "actor": ev.get("actor"),
            "talk_id": ev.get("talk_id"),
            "event": ev.get("event"),
            "scene": ev.get("scene"),
            "end": ev.get("talk_end"),
            "answers": ev.get("answers"),
            "by_default": ev.get("by_default"),
            "choices": list(ev.get("picked_choices", [])),
            "before": before.get("state") if isinstance(before, dict) else None,
            "after": after_state,
        }

    def hand_in(
        self,
        request_id: int,
        chara: int,
        item: int,
        count: int,
        *,
        consume: bool = True,
    ) -> dict[str, Any]:
        """Complete a ready unique request via PlayerCommands.talk without granting items."""
        request_id = _int(request_id, "request", min_value=1)
        chara = _int(chara, "chara", min_value=1)
        item = _int(item, "item", min_value=1)
        count = _int(count, "count", min_value=1)
        action = "hand-in" if consume else "show-item"
        expected_loss = count if consume else 0
        slot = self._slot()

        ready_deadline = time.monotonic() + _HAND_IN_READY_WAIT_S
        ready_info: dict[str, Any] | None = None
        last_info: dict[str, Any] | None = None
        while True:
            self._check_alive()
            info, _ = bot_request._query_requests(self.server, request_id)
            last_info = info
            if info is not None:
                if info["state"] == _REQ_STATE_READY:
                    ready_info = info
                    break
                if info["state"] < _REQ_STATE_ACCEPTED:
                    raise SetupError(
                        f"unique request {request_id} is in state {info['state']}, "
                        f"expected ready ({_REQ_STATE_READY}) before {action}"
                    )
            if time.monotonic() >= ready_deadline:
                state_desc = last_info["state"] if last_info is not None else None
                raise SetupError(
                    f"unique request {request_id} did not reach ready ({_REQ_STATE_READY}) "
                    f"before {action} (state={state_desc})"
                )
            self._sleep(_POLL_S)

        assert ready_info is not None
        resident = ready_info["resident"]
        actor = ready_info["actor"]
        if resident != chara:
            raise SetupError(
                f"unique request {request_id} is bound to resident {resident}, expected {chara}"
            )
        if request_talk._find_live_actor(self.server, chara, actor) is None:
            raise SetupError(
                f"unique request {request_id} bound resident {chara} has no live actor {actor!r}"
            )

        bag_before = int(common.bag_count(self.run, slot, item))
        if bag_before < count:
            raise SetupError(
                f"slot {slot} has {bag_before} of item {item}, need at least {count} "
                f"for {action} on request {request_id}"
            )

        srv_mark = len(self.server.read_log())
        talk_res = self.talk(chara, expected_actor=int(actor, 16))

        done_deadline = time.monotonic() + _HAND_IN_POST_TALK_S
        saw_done = False
        after_info: dict[str, Any] | None = None
        bag_after = bag_before
        while True:
            self._check_alive()
            srv_new = self.server.read_log()[srv_mark:]
            talk_start = 0
            for tm in bot_request._RE_TALK_START.finditer(srv_new):
                if int(tm.group(1)) == talk_res["talk_id"]:
                    talk_start = tm.start()
                    break
            saw_done = any(
                int(m.group(1)) == request_id
                and int(m.group(2)) == _REQ_STATE_READY
                and int(m.group(3)) == _REQ_STATE_DONE
                for m in bot_request._RE_REQ_CHG.finditer(srv_new, talk_start)
            )
            after_info, _ = bot_request._query_requests(self.server, request_id)
            bag_after = int(common.bag_count(self.run, slot, item))
            if saw_done and after_info is None and (bag_before - bag_after) == expected_loss:
                break
            if time.monotonic() >= done_deadline:
                break
            self._sleep(_POLL_S)

        if not saw_done:
            raise ActError(
                f"unique request {request_id} did not observe state "
                f"{_REQ_STATE_READY} -> {_REQ_STATE_DONE} after talk {talk_res['talk_id']} "
                f"(console state={after_info['state'] if after_info else None})"
            )
        if after_info is not None:
            raise ActError(
                f"unique request {request_id} still listed in state {after_info['state']} "
                f"after {action}"
            )
        lost = bag_before - bag_after
        if lost != expected_loss:
            if not consume:
                raise ActError(
                    f"item {item} count changed during show-item "
                    f"(before={bag_before}, after={bag_after}, lost={lost})"
                )
            raise ActError(
                f"item {item} lost {lost}, expected exact {count} "
                f"(before={bag_before}, after={bag_after})"
            )
        return {
            "slot": slot,
            "request": request_id,
            "chara": chara,
            "actor": actor,
            "item": item,
            "count": expected_loss,
            "consume": consume,
            "bag_before": bag_before,
            "bag_after": bag_after,
            "lost": lost,
            "before": _REQ_STATE_READY,
            "after": _REQ_STATE_DONE,
            "talk_id": talk_res["talk_id"],
            "event": talk_res["event"],
            "scene": talk_res["scene"],
            "end": talk_res["end"],
            "answers": talk_res["answers"],
            "by_default": talk_res["by_default"],
            "choices": list(talk_res.get("choices", [])),
        }

    def show_item(self, request_id: int, chara: int, item: int) -> dict[str, Any]:
        """Complete a ready unique request by showing an item (>=1 before, unchanged after)."""
        return self.hand_in(request_id, chara, item, 1, consume=False)
