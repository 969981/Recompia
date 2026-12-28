#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One-command server-side co-op playtest suite (server side only, uncalibrated evidence).

Runs CoopRun(players=0, join=False) with one or more pkp_world_bot.exe bots per compatible
area, schedules waves via playtest_schedule.waves, executes each case via bot_probe.run_case,
retries failed cases from shared runs alone on a fresh server while preserving both results,
and renders the report and exit code via playtest_report.

Scope: server side only (no rendered client or picture, no gate credit, never counts as passed).
"""
from __future__ import annotations

import argparse
from collections.abc import Callable, Sequence
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import difflib
import json
import math
import os
import re
import shutil
import sys
import tempfile
import threading
import time
import traceback
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_request  # noqa: E402
import bot_trip  # noqa: E402
import bot_cases  # noqa: E402
from bot_client import MIN_PHYS_GIB, BotProcess, find_bot, preflight  # noqa: E402
import bot_probe  # noqa: E402
from companion import BridgeError, Failure  # noqa: E402
from coop_run import CoopRun, _copy_exclusive, _is_link, _reserve_out_dir, local_endpoint  # noqa: E402
import playtest_report  # noqa: E402
import playtest_schedule  # noqa: E402
from quests import census as quest_census  # noqa: E402

SCOPE = "server side only, uncalibrated evidence"
CROSSING_AREAS = frozenset(range(1, 6))
CROSSING_CLOSE_GATE_TYPE = 5
CROSSING_SUBSEQUENT_SETTLE_S = 2.0
VALID_KINDS = playtest_schedule.KNOWN_KINDS
_SCHEDULE_CASE_KEYS = frozenset({"name", "kind", "area", "resources", "read_only"})
ALLOWED_CASE_KEYS: dict[str, frozenset[str]] = {
    "world": _SCHEDULE_CASE_KEYS | frozenset({"settle", "observe"}),
    "movement": _SCHEDULE_CASE_KEYS | frozenset({"seconds"}),
    "quest": _SCHEDULE_CASE_KEYS | frozenset({"quest", "settle", "why_timeout", "tp_timeout", "walk_timeout"}),
    "trip": _SCHEDULE_CASE_KEYS | frozenset({"settle_s", "leg_timeout_s", "target", "doll"}),
    "request": _SCHEDULE_CASE_KEYS | frozenset({"request", "open_quests", "choices", "settle", "story_timeout", "offer_timeout", "talk_timeout"}),
}
VALID_STATUSES = frozenset({"observed", "failed", "not reachable", "tool fault"})
BOT_PATH, BOT_RADIUS, BOT_SPEED, BOT_INIT_CMDS = "line", 300.0, 150.0, ("still",)
_SAFE_DIR = re.compile(r"[^A-Za-z0-9._-]+")
_INTERNAL_META_KEYS = frozenset({"log_dir", "bad_exit", "_elapsed_raw", "_executed_count"})
_RETRY_META_KEYS = ("alarms", "problems", "error", "exit_codes", "elapsed_s", "server_peak_gib", "avail_phys_gib")


@dataclass(frozen=True)
class _SuiteCtx:
    game: str
    seed: str
    bot_exe: str
    suite_tmp: str
    join_timeout: float
    max_seconds: int
    min_phys_gib: float
    quick: bool
    experimental_four_players: bool
    preflight_fn: Callable[[float], float]
    run_cls: Any
    bot_cls: Any
    run_case_fn: Callable[[Any, Any, int, dict[str, Any]], dict[str, Any]]
    waves_fn: Callable[[Sequence[dict[str, Any]], int], list[list[dict[str, Any]]]] | None


def _sanitize_label(text: str) -> str:
    return _SAFE_DIR.sub("_", text.strip()).strip("._-")[:48] or "run"


def _append_reason(base: str, extra: str) -> str:
    return f"{base}; {extra}" if (base and extra) else (extra or base)


def _fmt_exc(exc: BaseException) -> str:
    return str(exc) if isinstance(exc, (Failure, BridgeError, OSError)) else traceback.format_exc()


def _cases_per_hour(case_count: int, elapsed_s: float) -> float | None:
    return round(case_count * 3600.0 / elapsed_s, 1) if (case_count > 0 and elapsed_s > 0.0) else None


def _server_peak_gib(run: Any) -> float | None:
    memory = getattr(run, "memory", None)
    val = memory.get("server") if isinstance(memory, dict) else None
    if isinstance(val, (int, float)) and not isinstance(val, bool) and math.isfinite(val) and val >= 0.0:
        return round(float(val), 2)
    return None


def default_cases() -> list[dict[str, Any]]:
    """Default suite: world and movement on one area-0 server, then quest 214 in area 2."""
    return [
        {"name": "world", "kind": "world", "area": 0, "resources": []},
        {"name": "movement", "kind": "movement", "area": 0, "resources": []},
        {"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]},
    ]


def validate_case(raw: Any, index: int = 0) -> dict[str, Any]:
    """Validate and copy one case dict via playtest_schedule."""
    return playtest_schedule.validate_case(raw, index, allowed_kinds=VALID_KINDS, copy=True)


def _validate_case_options(cases: Sequence[dict[str, Any]]) -> None:
    """Validate per-kind supported keys and bot_cases option values before launch."""
    for idx, case in enumerate(cases):
        kind = case["kind"]
        name = case["name"]
        allowed = ALLOWED_CASE_KEYS.get(kind)
        if allowed is None:
            raise ValueError(f"case[{idx}] ({name!r}): unsupported kind {kind!r}")
        unknown = sorted(set(case) - allowed)
        if unknown:
            sorted_allowed = sorted(allowed)
            parts: list[str] = []
            for key in unknown:
                matches = difflib.get_close_matches(key, sorted_allowed, n=1, cutoff=0.6)
                parts.append(f"{key!r} (did you mean {matches[0]!r}?)" if matches else repr(key))
            raise ValueError(
                f"case[{idx}] ({name!r}): unknown option(s) for {kind!r} case: {', '.join(parts)}; "
                f"allowed keys: {', '.join(sorted_allowed)}"
            )
        try:
            bot_cases.validate_case_args(case)
        except Failure as exc:
            raise ValueError(f"case[{idx}] ({name!r}): {exc}") from exc


def discover_crossing_cases(
    census_path: str | None = None,
    rows_path: str | None = None,
    *,
    area: int | None = None,
    load_census_fn: Callable[[str, str | None], Any] | None = None,
) -> list[dict[str, Any]]:
    """Derive gate-only type-5 box-quest crossing candidates from user-provided census/rows.

    Candidates only: static filtering (area 1..5 or --area, close gate type 5, and all
    records with condition == ('and', []), including quests with no records) does not
    guarantee live reachability or completion. Every candidate still runs all live checks.
    """
    resolved_census = os.environ.get("QUEST_CENSUS") if census_path is None else census_path
    resolved_rows = os.environ.get("QUEST_ROWS") if rows_path is None else rows_path
    if not isinstance(resolved_census, str) or not resolved_census.strip():
        raise ValueError("--crossings requires --census (or QUEST_CENSUS) and --rows (or QUEST_ROWS)")
    if not isinstance(resolved_rows, str) or not resolved_rows.strip():
        raise ValueError("--crossings requires --census (or QUEST_CENSUS) and --rows (or QUEST_ROWS)")

    if area is not None:
        if isinstance(area, bool) or not isinstance(area, int) or area < 1:
            raise ValueError(f"--area with --crossings must be an integer >= 1 (got {area!r})")
        allowed_areas = frozenset({area})
    else:
        allowed_areas = CROSSING_AREAS

    loader = quest_census.load if load_census_fn is None else load_census_fn
    census_data = loader(resolved_census.strip(), resolved_rows.strip())
    gates = getattr(census_data, "gates", None)
    areas = getattr(census_data, "areas", None)
    if not isinstance(gates, dict) or not isinstance(areas, dict) or not gates or not areas:
        raise ValueError("crossing candidate discovery requires rows data with quest gates and areas")

    candidates: list[tuple[int, int]] = []
    for qid, gate_info in gates.items():
        if isinstance(qid, bool) or not isinstance(qid, int) or qid <= 0:
            continue
        q_area = areas.get(qid)
        if isinstance(q_area, bool) or not isinstance(q_area, int) or q_area not in allowed_areas:
            continue
        close_gate = gate_info.get("close") if isinstance(gate_info, dict) else None
        if not (isinstance(close_gate, (tuple, list)) and close_gate and close_gate[0] == CROSSING_CLOSE_GATE_TYPE):
            continue
        records = census_data.of(qid)
        if all(getattr(rec, "condition", None) == ("and", []) for rec in records):
            candidates.append((q_area, qid))

    candidates.sort()
    if not candidates:
        scope = f"area {area}" if area is not None else "areas 1..5"
        raise ValueError(f"no crossing candidates found in {scope}")

    cases: list[dict[str, Any]] = []
    seen_areas: set[int] = set()
    for q_area, qid in candidates:
        case: dict[str, Any] = {
            "name": f"quest-{qid}",
            "kind": "quest",
            "area": q_area,
            "quest": qid,
            "resources": ["quest"],
        }
        if q_area in seen_areas:
            case["settle"] = CROSSING_SUBSEQUENT_SETTLE_S
        else:
            seen_areas.add(q_area)
        cases.append(case)

    validated = playtest_schedule.validate_cases(cases, allowed_kinds=VALID_KINDS, copy=True, allow_empty=False)
    _validate_case_options(validated)
    return validated


def load_cases(
    cases_arg: str | None = None,
    quest: int | None = None,
    area: int | None = None,
    *,
    crossings: bool = False,
    trip: bool = False,
    census: str | None = None,
    rows: str | None = None,
    load_census_fn: Callable[[str, str | None], Any] | None = None,
) -> list[dict[str, Any]]:
    """Build the validated list of cases from CLI arguments."""
    if cases_arg is not None:
        if quest is not None or area is not None or crossings or trip:
            raise ValueError("--cases cannot be combined with --quest, --area, --crossings, or --trip")
        if census is not None or rows is not None:
            raise ValueError("--census and --rows can only be used with --crossings")
        if os.path.isfile(cases_arg):
            with open(cases_arg, encoding="utf-8") as f:
                text = f.read()
        else:
            text = cases_arg
        try:
            parsed = json.loads(text)
        except json.JSONDecodeError as exc:
            raise ValueError(f"--cases must be a JSON list (or path to one): {exc}") from exc
        if not isinstance(parsed, list) or not parsed:
            raise ValueError("--cases must be a non-empty JSON list of case objects")
        validated = playtest_schedule.validate_cases(parsed, allowed_kinds=VALID_KINDS, copy=True, allow_empty=False)
        _validate_case_options(validated)
        return validated

    if crossings:
        if quest is not None or trip:
            raise ValueError("--crossings cannot be combined with --cases, --quest, or --trip")
        return discover_crossing_cases(census, rows, area=area, load_census_fn=load_census_fn)

    if census is not None or rows is not None:
        raise ValueError("--census and --rows can only be used with --crossings")

    if trip:
        if quest is not None:
            raise ValueError("--trip cannot be combined with --cases, --quest, or --crossings")
        cases = [validate_case({
            "name": "trip", "kind": "trip", "area": 0 if area is None else area, "resources": [],
        })]
        _validate_case_options(cases)
        return cases

    if quest is not None:
        cases = [validate_case({
            "name": f"quest-{quest}", "kind": "quest", "area": 0 if area is None else area,
            "quest": quest, "resources": ["quest"],
        })]
        _validate_case_options(cases)
        return cases
    if area is not None:
        return playtest_schedule.validate_cases([
            {"name": "world", "kind": "world", "area": area, "resources": []},
            {"name": "movement", "kind": "movement", "area": area, "resources": []},
        ], allowed_kinds=VALID_KINDS, copy=True, allow_empty=False)
    return default_cases()


def group_by_area(cases: Sequence[dict[str, Any]]) -> list[tuple[int, list[tuple[int, dict[str, Any]]]]]:
    """Group indexed cases by compatible area while isolating each trip or request in its own group."""
    groups: list[tuple[int, list[tuple[int, dict[str, Any]]]]] = []
    area_groups: dict[int, list[tuple[int, dict[str, Any]]]] = {}
    for idx, case in enumerate(cases):
        area = case["area"]
        if case.get("kind") in ("trip", "request"):
            groups.append((area, [(idx, case)]))
            continue
        bucket = area_groups.get(area)
        if bucket is None:
            bucket = []
            area_groups[area] = bucket
            groups.append((area, bucket))
        bucket.append((idx, case))
    return groups


def _schedule_waves(
    area_cases: Sequence[dict[str, Any]],
    players: int,
    waves_fn: Callable[[Sequence[dict[str, Any]], int], list[list[dict[str, Any]]]] | None,
    *,
    allow_four: bool = False,
) -> list[list[dict[str, Any]]]:
    """Schedule one area's cases via playtest_schedule.waves and check custom-scheduler invariants."""
    playtest_schedule.validate_players(players, allow_four=allow_four)
    if waves_fn is None:
        return playtest_schedule.waves(area_cases, players, allow_four=allow_four)
    waves = waves_fn(area_cases, players)
    flat = [c for w in waves for c in w]
    if len(flat) != len(area_cases) or any(a is not b for a, b in zip(flat, area_cases)):
        raise Failure("wave scheduler did not preserve input cases in order")
    for wave in waves:
        if not wave or len(wave) > players:
            raise Failure(f"wave scheduler returned invalid wave size {len(wave)} for players={players}")
        if len(wave) > 1 and any(c["kind"] not in playtest_schedule.PARALLEL_KINDS or not c.get("read_only", True) for c in wave):
            raise Failure("wave scheduler placed a non-parallel case in a concurrent wave")
    return waves


def _group_bot_count(
    area_cases: Sequence[dict[str, Any]],
    waves: Sequence[Sequence[dict[str, Any]]],
    players: int,
) -> int:
    """Compute bot count for one server group: full group for trips, peak wave size otherwise."""
    if any(c["kind"] == "trip" for c in area_cases):
        return players
    return max(1, min(players, max((len(w) for w in waves), default=1)))


def _plan_group(
    area_cases: Sequence[dict[str, Any]],
    players: int,
    waves_fn: Callable[[Sequence[dict[str, Any]], int], list[list[dict[str, Any]]]] | None,
    *,
    allow_four: bool = False,
) -> tuple[list[list[dict[str, Any]]], int, bool]:
    """Schedule one server group and compute its bot count and 4-player opt-in flag."""
    waves = _schedule_waves(area_cases, players, waves_fn, allow_four=allow_four)
    bot_count = _group_bot_count(area_cases, waves, players)
    use_four_players = allow_four and bot_count == playtest_schedule.MAX_OPT_IN_PLAYERS
    return waves, bot_count, use_four_players


def plan_suite(
    cases: Sequence[dict[str, Any]],
    *,
    players: int = 1,
    experimental_four_players: bool = False,
    waves_fn: Callable[[Sequence[dict[str, Any]], int], list[list[dict[str, Any]]]] | None = None,
) -> dict[str, Any]:
    """Build an offline execution plan using live validation, grouping, wave, and bot-count logic."""
    playtest_schedule.validate_players(players, allow_four=experimental_four_players)
    validated = playtest_schedule.validate_cases(cases, allowed_kinds=VALID_KINDS, copy=True, allow_empty=False)
    _validate_case_options(validated)

    servers: list[dict[str, Any]] = []
    for group_idx, (area, indexed_cases) in enumerate(group_by_area(validated), 1):
        area_cases = [case for _, case in indexed_cases]
        waves, bot_count, use_four_players = _plan_group(
            area_cases, players, waves_fn, allow_four=experimental_four_players
        )
        entry: dict[str, Any] = {
            "server": group_idx,
            "label": f"group-{group_idx}",
            "area": area,
            "bots": bot_count,
            "waves": [[case["name"] for case in wave] for wave in waves],
        }
        if any(c["kind"] == "trip" for c in area_cases):
            entry["isolation"] = "trip"
        elif any(c["kind"] == "request" for c in area_cases):
            entry["isolation"] = "request"
        if use_four_players:
            entry["experimental_four_players"] = True
        servers.append(entry)

    return {
        "mode": "plan",
        "plan_only": True,
        "tests_run": False,
        "retries_included": False,
        "scope": SCOPE,
        "players": players,
        "cases": len(validated),
        "initial_server_starts": len(servers),
        "servers": servers,
    }


def render_plan(plan: dict[str, Any]) -> str:
    """Render a compact human-readable offline execution plan."""
    starts = plan["initial_server_starts"]
    cases = plan["cases"]
    lines = [
        "Co-op Playtest Plan - plan only, no tests run (initial server starts only; retries excluded)",
        (
            f"Summary: {starts} initial server {'start' if starts == 1 else 'starts'}, "
            f"{cases} {'case' if cases == 1 else 'cases'}, players={plan['players']}"
        ),
    ]
    for srv in plan["servers"]:
        bot_note = f" ({srv['isolation']})" if "isolation" in srv else ""
        four_note = " [4p]" if srv.get("experimental_four_players") else ""
        waves_text = " -> ".join("[" + ", ".join(wave) + "]" for wave in srv["waves"])
        lines.append(
            f"{srv['server']}. {srv['label']} | area {srv['area']} | "
            f"bots {srv['bots']}{bot_note}{four_note} | waves: {waves_text}"
        )
    return "\n".join(lines)


class _LockedServer:
    """Thread-safe wrapper around CoopRun.server serializing bridge access via server.call."""

    def __init__(self, server: Any) -> None:
        self._server, self._lock = server, threading.Lock()

    def call(self, method: str, **params: Any) -> dict[str, Any]:
        with self._lock:
            return self._server.call(method, **params)

    def __getattr__(self, name: str) -> Any:
        return getattr(self._server, name)


def _exec_case(run_case_fn: Callable[..., dict[str, Any]], server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
    """Run one case and normalize its result dict without ever fabricating a pass."""
    try:
        raw = run_case_fn(server, bot, slot, dict(case))
    except (Failure, BridgeError, OSError) as exc:
        return {"status": "tool fault", "reason": str(exc), "evidence": {}}
    except Exception as exc:
        return {"status": "tool fault", "reason": f"{type(exc).__name__}: {exc}", "evidence": {}}

    if not isinstance(raw, dict):
        return {"status": "tool fault", "reason": f"run_case returned {type(raw).__name__}, expected dict", "evidence": {}}
    status = raw.get("status")
    if not isinstance(status, str) or status not in VALID_STATUSES:
        return {
            "status": "tool fault",
            "reason": f"run_case returned invalid status: {status!r}",
            "evidence": raw.get("evidence") if raw.get("evidence") is not None else {},
        }
    return {
        "status": status,
        "reason": "" if raw.get("reason") is None else str(raw.get("reason")),
        "evidence": raw.get("evidence") if "evidence" in raw else {},
    }


def _make_meta(label: str, area: int, area_cases: Sequence[dict[str, Any]], *, is_retry: bool, **extra: Any) -> dict[str, Any]:
    elapsed_raw = float(extra.pop("elapsed_raw", 0.0))
    executed = int(extra.pop("executed_count", 0))
    meta: dict[str, Any] = {
        "label": label, "area": area, "shared": len(area_cases) > 1, "retry": is_retry,
        "cases": [c["name"] for c in area_cases], "elapsed_s": round(elapsed_raw, 2),
        "cases_per_hour": _cases_per_hour(executed, elapsed_raw), "server_peak_gib": None,
        "avail_phys_gib": None, "exit_codes": {"server": None, "bots": {}},
        "alarms": [], "problems": [], "error": None, "bad_exit": False, "log_dir": None,
        "_elapsed_raw": elapsed_raw, "_executed_count": executed,
    }
    meta.update(extra)
    return meta


def _run_waves(
    ctx: _SuiteCtx,
    srv: Any,
    waves: Sequence[Sequence[dict[str, Any]]],
    bot_count: int,
    group_dir: str,
) -> tuple[dict[int, tuple[int, dict[str, Any]]], list[str], dict[str, int | None], list[str], str | None, tuple[Any, Any, Any]]:
    """Connect bots, execute waves in guaranteed order, and always stop every started bot."""
    executed: dict[int, tuple[int, dict[str, Any]]] = {}
    bot_dirs: list[str] = []
    bot_exits: dict[str, int | None] = {}
    stop_errors: list[str] = []
    body_error: str | None = None
    exc_info: tuple[Any, Any, Any] = (None, None, None)
    bots: list[Any] = []
    slots: list[int] = []
    try:
        try:
            if srv is None:
                raise Failure("server did not start")
            locked = _LockedServer(srv)
            for idx in range(bot_count):
                bot_dir = tempfile.mkdtemp(prefix=f"bot-{idx + 1}-", dir=group_dir)
                bot_dirs.append(bot_dir)
                bot = ctx.bot_cls(
                    ctx.bot_exe, local_endpoint(srv.port), srv.log, bot_dir,
                    name=f"PlaytestBot{idx + 1}", path=BOT_PATH, radius=BOT_RADIUS,
                    speed=BOT_SPEED, init_cmds=BOT_INIT_CMDS,
                )
                bots.append(bot)
                slot, _ = bot.wait_ready(locked, ctx.join_timeout)
                slots.append(slot)

            pos = 0
            for wave in waves:
                if len(wave) == 1:
                    case = wave[0]
                    if case["kind"] == "trip":
                        executed[pos] = (
                            1,
                            _exec_case(
                                lambda srv_arg, _bot, _slot, c: bot_trip.run_trip(srv_arg, bots, c),
                                locked,
                                bots[0],
                                slots[0],
                                case,
                            ),
                        )
                    elif case["kind"] == "request":
                        executed[pos] = (1, _exec_case(bot_request.case_request, locked, bots[0], slots[0], case))
                    else:
                        executed[pos] = (1, _exec_case(ctx.run_case_fn, locked, bots[0], slots[0], case))
                else:
                    with ThreadPoolExecutor(max_workers=len(wave)) as pool:
                        futs = [(pos + i, i + 1, pool.submit(_exec_case, ctx.run_case_fn, locked, bots[i], slots[i], c))
                                for i, c in enumerate(wave)]
                        for case_pos, player_num, fut in futs:
                            executed[case_pos] = (player_num, fut.result())
                pos += len(wave)
        finally:
            for idx, bot in enumerate(bots):
                key = f"bot{idx + 1}"
                try:
                    bot_exits[key] = bot.stop()
                except Exception as exc:
                    bot_exits[key] = -1
                    stop_errors.append(f"{key} stop failed: {exc}")
    except Exception as exc:
        body_error, exc_info = _fmt_exc(exc), sys.exc_info()
    return executed, bot_dirs, bot_exits, stop_errors, body_error, exc_info


def _run_group(
    ctx: _SuiteCtx,
    area: int,
    area_cases: Sequence[dict[str, Any]],
    players: int,
    *,
    run_label: str,
    is_retry: bool,
) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    """Preflight, start one CoopRun server for an area, run scheduled waves, and audit cleanup."""
    safe_label = _sanitize_label(run_label)
    try:
        waves, bot_count, use_four_players = _plan_group(
            area_cases, players, ctx.waves_fn, allow_four=ctx.experimental_four_players
        )
        avail_gib = round(float(ctx.preflight_fn(ctx.min_phys_gib)), 2)
    except (Failure, ValueError, OSError) as exc:
        err = str(exc)
        rows = [{**c, "status": "tool fault", "reason": err, "evidence": {}, "player": 1} for c in area_cases]
        return rows, _make_meta(safe_label, area, area_cases, is_retry=is_retry, error=err)

    group_dir = tempfile.mkdtemp(prefix=f"{safe_label}-a{area}-", dir=ctx.suite_tmp)
    run_out = os.path.join(group_dir, "run")

    executed: dict[int, tuple[int, dict[str, Any]]] = {}
    bot_dirs: list[str] = []
    bot_exits: dict[str, int | None] = {}
    stop_errors: list[str] = []
    body_error: str | None = None
    teardown_error: str | None = None
    exc_info: tuple[Any, Any, Any] = (None, None, None)
    entered = False
    interrupted = False

    run = ctx.run_cls(
        ctx.game, ctx.seed, players=0, out=run_out, runtimes=None,
        max_seconds=ctx.max_seconds, join=False, keep=False, quick=ctx.quick, area=area,
        experimental_four_players=use_four_players,
    )
    t0 = time.monotonic()
    try:
        run.__enter__()
        entered = True
        executed, bot_dirs, bot_exits, stop_errors, body_error, exc_info = _run_waves(
            ctx, run.server, waves, bot_count, group_dir
        )
    except Exception as exc:
        body_error = _fmt_exc(exc)
        exc_info = sys.exc_info()
    except BaseException:
        interrupted = True
        exc_info = sys.exc_info()
        raise
    finally:
        if entered:
            try:
                run.__exit__(*exc_info)
            except Exception as exc:
                if not interrupted:
                    teardown_error = _fmt_exc(exc)
                else:
                    raise

    elapsed_raw = max(0.0, time.monotonic() - t0)
    post_errors: list[str] = []
    if os.path.isdir(run_out):
        for idx, bot_dir in enumerate(bot_dirs, 1):
            src = os.path.join(bot_dir, "bot.log")
            if os.path.isfile(src):
                try:
                    shutil.copyfile(src, os.path.join(run_out, f"bot-{idx}.log"))
                except OSError as exc:
                    post_errors.append(f"copy bot-{idx}.log failed: {exc}")

    alarms: list[str] = []
    if os.path.isdir(run_out):
        try:
            alarms = list(run.alarms())
        except (Failure, OSError) as exc:
            post_errors.append(f"alarm scan failed: {exc}")

    run_problems = list(getattr(run, "problems", ()))
    problems = run_problems + stop_errors + post_errors
    redundant_td = teardown_error is not None and teardown_error == "; ".join(run_problems)
    if teardown_error is not None and not redundant_td:
        problems.append(f"teardown: {teardown_error}")

    if body_error is not None and teardown_error is not None and not redundant_td:
        run_error: str | None = _append_reason(body_error, f"teardown: {teardown_error}")
    else:
        run_error = body_error if body_error is not None else teardown_error

    server_exit = getattr(run, "exit_codes", {}).get("server")
    server_crashed = server_exit is not None and server_exit != 0
    server_bad = server_crashed or (entered and not ctx.quick and server_exit is None)
    bad_bots = {k: v for k, v in bot_exits.items() if v != 0}
    has_game_fault = bool(alarms) or server_crashed

    post_issues: list[str] = []
    if alarms:
        post_issues.append(f"alarms ({len(alarms)}): {alarms[0]}")
    if server_bad:
        post_issues.append(f"server exit code {server_exit}")
    if bad_bots:
        post_issues.append(f"bot exit codes {bad_bots}")
    if problems:
        post_issues.append(f"run problems: {'; '.join(problems)}")
    if body_error is not None:
        post_issues.append(f"run error: {body_error}")
    elif teardown_error is not None and not problems:
        post_issues.append(f"teardown error: {teardown_error}")
    post_note = "; ".join(post_issues)

    rows: list[dict[str, Any]] = []
    for idx, case in enumerate(area_cases):
        if idx in executed:
            player_num, res = executed[idx]
            status, reason, evidence = res["status"], res["reason"], res["evidence"]
            if post_issues:
                reason = _append_reason(reason, post_note)
                if status == "observed":
                    status = "failed" if has_game_fault else "tool fault"
                elif status == "not reachable" and has_game_fault:
                    status = "failed"
        else:
            player_num = 1
            status = "failed" if has_game_fault else "tool fault"
            reason = post_note or run_error or "case did not execute"
            evidence = {}
        rows.append({**case, "status": status, "reason": reason, "evidence": evidence, "player": player_num})

    meta = _make_meta(
        safe_label, area, area_cases, is_retry=is_retry, elapsed_raw=elapsed_raw,
        executed_count=len(executed), server_peak_gib=_server_peak_gib(run),
        avail_phys_gib=avail_gib, exit_codes={"server": server_exit, "bots": dict(bot_exits)},
        alarms=alarms, problems=problems, error=run_error, bad_exit=server_bad or bool(bad_bots),
        log_dir=run_out if os.path.isdir(run_out) else None,
    )
    return rows, meta


def _bucket_metrics(entries: Sequence[dict[str, Any]]) -> dict[str, Any]:
    elapsed_raw = sum(float(m.get("_elapsed_raw", m["elapsed_s"])) for m in entries)
    executed = sum(int(m.get("_executed_count", len(m["cases"]))) for m in entries)
    peaks = [m["server_peak_gib"] for m in entries if m.get("server_peak_gib") is not None]
    return {
        "count": len(entries),
        "cases": executed,
        "elapsed_s": round(elapsed_raw, 2),
        "cases_per_hour": _cases_per_hour(executed, elapsed_raw),
        "server_peak_gib": max(peaks) if peaks else None,
    }


def _summarize_metrics(runs_meta: Sequence[dict[str, Any]]) -> dict[str, Any]:
    primary = [m for m in runs_meta if not m.get("retry")]
    retries = [m for m in runs_meta if m.get("retry")]
    total_raw = sum(float(m.get("_elapsed_raw", m["elapsed_s"])) for m in runs_meta)
    peaks = [m["server_peak_gib"] for m in runs_meta if m.get("server_peak_gib") is not None]
    return {
        "total_elapsed_s": round(total_raw, 2),
        "groups": _bucket_metrics(primary),
        "retries": _bucket_metrics(retries),
        "server_peak_gib": max(peaks) if peaks else None,
    }


def _save_outputs(target: str, runs_meta: Sequence[dict[str, Any]], table_text: str, payload: dict[str, Any]) -> str:
    """Copy logs, rendered table, and machine JSON into a reserved fresh folder without overwriting."""
    if _is_link(target) or not os.path.isdir(target):
        raise Failure(f"output folder '{target}' is not a usable folder")

    for idx, meta in enumerate(runs_meta, 1):
        log_dir = meta.get("log_dir")
        if not log_dir or _is_link(log_dir) or not os.path.isdir(log_dir):
            continue
        files = [
            n for n in sorted(os.listdir(log_dir))
            if not _is_link(os.path.join(log_dir, n)) and os.path.isfile(os.path.join(log_dir, n))
        ]
        if not files:
            continue
        sub = os.path.join(target, f"{idx:02d}-{meta['label']}")
        os.makedirs(sub, exist_ok=False)
        for name in files:
            _copy_exclusive(os.path.join(log_dir, name), os.path.join(sub, name))

    saved_payload = {**payload, "saved": target}
    with open(os.path.join(target, "report.txt"), "x", encoding="utf-8", newline="\n") as f:
        f.write(table_text + "\n")
    with open(os.path.join(target, "result.json"), "x", encoding="utf-8", newline="\n") as f:
        json.dump(saved_payload, f, indent=1)
    payload["saved"] = target
    return target


def run_suite(
    game: str,
    seed: str,
    cases: Sequence[dict[str, Any]],
    *,
    players: int = 1,
    experimental_four_players: bool = False,
    bot: str | None = None,
    out: str | None = None,
    join_timeout: float = 45.0,
    max_seconds: int = 600,
    min_phys_gib: float = MIN_PHYS_GIB,
    quick: bool = False,
    preflight_fn: Callable[[float], float] = preflight,
    find_bot_fn: Callable[[str | None, str | None], str] = find_bot,
    run_cls: Any = CoopRun,
    bot_cls: Any = BotProcess,
    run_case_fn: Callable[[Any, Any, int, dict[str, Any]], dict[str, Any]] | None = None,
    waves_fn: Callable[[Sequence[dict[str, Any]], int], list[list[dict[str, Any]]]] | None = None,
    report_mod: Any = playtest_report,
) -> tuple[dict[str, Any], str, int]:
    """Execute the full playtest suite and return (machine_json, table_text, exit_code)."""
    playtest_schedule.validate_players(players, allow_four=experimental_four_players)
    validated = playtest_schedule.validate_cases(cases, allowed_kinds=VALID_KINDS, copy=True, allow_empty=False)
    if run_case_fn is None:
        _validate_case_options(validated)

    top_error: str | None = None
    bot_exe: str | None = None
    reserved_out: str | None = None
    resolved_run_case: Callable[[Any, Any, int, dict[str, Any]], dict[str, Any]] | None = None
    try:
        if out:
            reserved_out = _reserve_out_dir(os.path.abspath(out))
        bot_exe = find_bot_fn(bot, game)
        resolved_run_case = run_case_fn if run_case_fn is not None else getattr(bot_probe, "run_case", None)
        if resolved_run_case is None:
            raise Failure("bot_probe.run_case is not available")
    except (Failure, OSError) as exc:
        top_error = str(exc)

    runs_meta: list[dict[str, Any]] = []
    with tempfile.TemporaryDirectory(prefix="coop-playtest-") as suite_tmp:
        if top_error is not None or bot_exe is None or resolved_run_case is None:
            reason = top_error or "setup failed"
            rows = [{**c, "status": "tool fault", "reason": reason, "evidence": {}, "player": 1} for c in validated]
        else:
            ctx = _SuiteCtx(
                game=game, seed=seed, bot_exe=bot_exe, suite_tmp=suite_tmp, join_timeout=join_timeout,
                max_seconds=max_seconds, min_phys_gib=min_phys_gib, quick=quick,
                experimental_four_players=experimental_four_players,
                preflight_fn=preflight_fn, run_cls=run_cls, bot_cls=bot_cls,
                run_case_fn=resolved_run_case, waves_fn=waves_fn,
            )
            rows_by_index: dict[int, dict[str, Any]] = {}
            retry_seq = 0
            for group_idx, (area, indexed_cases) in enumerate(group_by_area(validated), 1):
                orig_indices = [idx for idx, _ in indexed_cases]
                area_cases = [case for _, case in indexed_cases]
                group_rows, group_meta = _run_group(
                    ctx, area, area_cases, players, run_label=f"group-{group_idx}", is_retry=False
                )
                runs_meta.append(group_meta)

                is_shared = len(area_cases) > 1
                for orig_idx, case, row in zip(orig_indices, area_cases, group_rows):
                    if is_shared and row["status"] == "failed":
                        retry_seq += 1
                        retry_rows, retry_meta = _run_group(
                            ctx, area, [case], 1, run_label=f"retry-{retry_seq:02d}-{case['name']}", is_retry=True
                        )
                        runs_meta.append(retry_meta)
                        r_row = retry_rows[0]
                        row["retry"] = {
                            **{k: r_row[k] for k in ("status", "reason", "evidence", "player")},
                            **{k: retry_meta[k] for k in _RETRY_META_KEYS},
                        }
                    rows_by_index[orig_idx] = row
            rows = [rows_by_index[i] for i in range(len(validated))]

        all_alarms = [alarm for m in runs_meta for alarm in m["alarms"]]
        all_problems = [prob for m in runs_meta for prob in m["problems"]]
        any_bad_exit = any(m["bad_exit"] for m in runs_meta)
        first_run_error = next((m["error"] for m in runs_meta if m["error"] is not None), None)
        observed_avails = [m["avail_phys_gib"] for m in runs_meta if m["avail_phys_gib"] is not None]

        table_text = report_mod.render(rows)
        code = int(report_mod.exit_code(rows))
        if code == 0 and (top_error is not None or all_alarms or all_problems or any_bad_exit or first_run_error is not None):
            code = 1

        payload: dict[str, Any] = {
            "scope": SCOPE,
            "ok": code == 0,
            "exit_code": code,
            "avail_phys_gib": min(observed_avails) if observed_avails else None,
            "players": players,
            "metrics": _summarize_metrics(runs_meta),
            "rows": rows,
            "runs": [{k: v for k, v in m.items() if k not in _INTERNAL_META_KEYS} for m in runs_meta],
            "alarms": all_alarms,
            "problems": all_problems,
            "exit_codes": [m["exit_codes"] for m in runs_meta],
        }
        suite_error = top_error if top_error is not None else first_run_error
        if suite_error is not None:
            payload["error"] = suite_error
        if reserved_out is not None:
            try:
                _save_outputs(reserved_out, runs_meta, table_text, payload)
            except (Failure, OSError) as exc:
                save_err = f"saving outputs failed: {exc}"
                all_problems.append(save_err)
                payload["error"] = _append_reason(payload.get("error") or "", save_err)
                for row in rows:
                    row["reason"] = _append_reason(row["reason"], save_err)
                    if row["status"] == "observed":
                        row["status"] = "tool fault"
                table_text = report_mod.render(rows)
                code = int(report_mod.exit_code(rows)) or 1
                payload["ok"] = False
                payload["exit_code"] = code

    return payload, table_text, code


class _PlaytestParser(argparse.ArgumentParser):
    def parse_args(
        self, args: Sequence[str] | None = None, namespace: argparse.Namespace | None = None
    ) -> argparse.Namespace:
        ns = super().parse_args(args, namespace)
        try:
            ns.players = playtest_schedule.validate_players(ns.players, allow_four=ns.experimental_four_players)
        except ValueError as exc:
            msg = (
                "--players 4 requires --experimental-four-players"
                if ns.players == playtest_schedule.MAX_OPT_IN_PLAYERS and not ns.experimental_four_players
                else str(exc)
            )
            self.error(msg)
        return ns


def build_parser() -> argparse.ArgumentParser:
    ap = _PlaytestParser(
        description="One-command server-side co-op playtest suite (server side only, uncalibrated evidence)."
    )
    ap.add_argument("--game", default=os.environ.get("COOP_TEST_GAME"), help="installed game folder (or COOP_TEST_GAME)")
    ap.add_argument("--seed", default=os.environ.get("COOP_TEST_SEED"), help="seed world folder to copy (or COOP_TEST_SEED)")
    ap.add_argument("--bot", default=os.environ.get("COOP_TEST_BOT"), help="path to pkp_world_bot.exe (or COOP_TEST_BOT)")
    ap.add_argument(
        "--players", type=int, default=1,
        help="concurrent bot count 1..3 (4 requires --experimental-four-players; default: 1)",
    )
    ap.add_argument(
        "--experimental-four-players", action="store_true",
        help="opt in to experimental 4th visitor slot for --players 4",
    )
    ap.add_argument("--quest", type=int, help="single quest ID to run instead of the default suite")
    ap.add_argument("--area", type=int, help="area number for --quest, --trip, --crossings, or world+movement without --quest")
    ap.add_argument("--cases", help="JSON list of case objects (or path to a JSON file)")
    ap.add_argument(
        "--crossings", action="store_true",
        help="select possible crossing quests from --census/--rows (or QUEST_CENSUS/QUEST_ROWS) and check them in the game",
    )
    ap.add_argument(
        "--trip", action="store_true",
        help="run a standalone trip case with --area and --players (advanced options via --cases)",
    )
    ap.add_argument("--census", default=None, help="quest census reader .py or saved output for --crossings (or QUEST_CENSUS)")
    ap.add_argument("--rows", default=None, help="quest rows reader .py or saved CSV for --crossings (or QUEST_ROWS)")
    ap.add_argument("--out", help="optional folder to save logs, report.txt, and result.json (fresh subfolder)")
    ap.add_argument("--json", action="store_true", help="print only machine JSON to stdout")
    ap.add_argument("--plan", action="store_true", help="print offline server/wave/bot plan only; no tests run")
    ap.add_argument("--join-timeout", type=float, default=45.0)
    ap.add_argument("--max-seconds", type=int, default=600)
    ap.add_argument("--min-phys-gib", type=float, default=MIN_PHYS_GIB)
    ap.add_argument("--quick", action="store_true", help="end servers without final save")
    return ap


def main(argv: Sequence[str] | None = None) -> int:
    ap = build_parser()
    args = ap.parse_args(argv)
    if not args.plan and (not args.game or not args.seed):
        ap.error("--game and --seed are needed (or set COOP_TEST_GAME and COOP_TEST_SEED)")
    try:
        cases = load_cases(
            args.cases, args.quest, args.area,
            crossings=args.crossings, trip=args.trip, census=args.census, rows=args.rows,
        )
    except (ValueError, OSError, RuntimeError) as exc:
        ap.error(str(exc))

    if args.plan:
        try:
            plan = plan_suite(
                cases,
                players=args.players,
                experimental_four_players=args.experimental_four_players,
            )
        except (Failure, ValueError) as exc:
            ap.error(str(exc))
        if args.json:
            print(json.dumps(plan, indent=1), flush=True)
        else:
            print(render_plan(plan), flush=True)
        return 0

    payload, table_text, code = run_suite(
        args.game, args.seed, cases, players=args.players,
        experimental_four_players=args.experimental_four_players,
        bot=args.bot, out=args.out,
        join_timeout=args.join_timeout, max_seconds=args.max_seconds,
        min_phys_gib=args.min_phys_gib, quick=args.quick,
    )
    if args.json:
        print(json.dumps(payload, indent=1), flush=True)
    else:
        print(table_text, flush=True)
        if args.crossings:
            print(
                f"Selection: {len(cases)} crossing candidate(s) from the quest tables. See each row for its result.",
                flush=True,
            )
        if payload.get("saved"):
            print(f"Saved: {payload['saved']}", flush=True)
    return code


if __name__ == "__main__":
    sys.exit(main())
