# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent server-side bot case runners (server side only, uncalibrated evidence)."""
from __future__ import annotations

import math
import os
import sys
import time
import traceback
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot_client import SlotMixupError, extract_player_pos, player_pos  # noqa: E402
from companion import BridgeError, Failure  # noqa: E402
from quests.drivers.box import CELL, ORIGIN, middle  # noqa: E402
from quests.trace import signed16  # noqa: E402

OBSERVED, FAILED, NOT_REACHABLE, TOOL_FAULT = "observed", "failed", "not reachable", "tool fault"
VALID_STATUSES = frozenset({OBSERVED, FAILED, NOT_REACHABLE, TOOL_FAULT})
DAY_SECONDS = 86400.0
MAX_TIMEOUT_S = 600.0


def _result(status: str, reason: str, evidence: dict[str, Any] | None = None) -> dict[str, Any]:
    return {"status": status, "reason": reason, "evidence": {} if evidence is None else evidence}


def is_int(val: Any) -> bool:
    return isinstance(val, int) and not isinstance(val, bool)


def finite(val: Any) -> bool:
    return not isinstance(val, bool) and isinstance(val, (int, float)) and math.isfinite(val)


def parse_duration(val: Any, name: str, *, allow_zero: bool = False, max_s: float = MAX_TIMEOUT_S) -> float:
    if not finite(val):
        raise Failure(f"invalid {name}: {val!r} (expected finite number)")
    v = float(val)
    if not ((0.0 <= v <= max_s) if allow_zero else (0.0 < v <= max_s)):
        bracket = "[0" if allow_zero else "(0"
        raise Failure(f"invalid {name}: {val!r} (expected finite number in {bracket}, {max_s:g}])")
    return v


def validate_area(area: Any) -> int:
    if area is None:
        return 0
    if not is_int(area) or area < 0:
        raise Failure(f"invalid area value: {area!r}")
    return area


def _pos_xyz(p: dict[str, Any]) -> list[float]:
    return [round(float(p["x"]), 1), round(float(p["y"]), 1), round(float(p["z"]), 1)]


def _require_dict(resp: Any, what: str) -> dict[str, Any]:
    if not isinstance(resp, dict):
        raise Failure(f"unexpected {what} response type: {type(resp).__name__}")
    return resp


def _check_alive(server: Any, bot: Any, where: str) -> None:
    if hasattr(server, "alive") and not server.alive():
        code = getattr(getattr(server, "p", None), "returncode", None)
        raise Failure(f"server exited unexpectedly {where} (exit code {code})")
    if bot is not None and hasattr(bot, "alive") and not bot.alive():
        code = bot.returncode() if hasattr(bot, "returncode") else None
        raise Failure(f"bot exited unexpectedly {where} (exit code {code})")


def _sleep_checked(seconds: float, server: Any, bot: Any) -> None:
    end = time.monotonic() + max(0.0, seconds)
    while True:
        _check_alive(server, bot, "while waiting")
        rem = end - time.monotonic()
        if rem <= 0.0:
            break
        time.sleep(min(0.25, rem))


def _stop_bot_walking(bot: Any) -> None:
    if bot is None:
        return
    try:
        if not hasattr(bot, "alive") or bot.alive():
            bot.send("still")
    except OSError:
        pass


def _check_area(server: Any, area: int, ev: dict[str, Any]) -> dict[str, Any] | None:
    cur_area = _require_dict(server.call("status"), "status").get("area")
    if cur_area is not None and (not is_int(cur_area) or cur_area < 0):
        raise Failure(f"invalid status area: {cur_area!r}")
    ev["area"] = cur_area
    if area:
        if cur_area is None:
            raise Failure("status response missing area")
        if cur_area != area:
            return _result(NOT_REACHABLE, f"area mismatch: expected {area}, server is in {cur_area}", ev)
    return None


def _box_ranges(b: tuple[int, ...]) -> tuple[tuple[float | None, float | None], ...]:
    x0, y0, z0, x1, y1, z1 = b
    return (
        (None if x0 < 0 else x0 * CELL + ORIGIN, None if x1 < 0 else x1 * CELL + ORIGIN),
        (None if y0 < 0 else y0 * CELL, None if y1 < 0 else y1 * CELL),
        (None if z0 < 0 else z0 * CELL + ORIGIN, None if z1 < 0 else z1 * CELL + ORIGIN),
    )


def _in_box(p: dict[str, Any], b: tuple[int, ...]) -> bool:
    return all(
        (lo is None or c >= lo) and (hi is None or c < hi)
        for c, (lo, hi) in zip((float(p["x"]), float(p["y"]), float(p["z"])), _box_ranges(b))
    )


def _jumped_across_box(p0: dict[str, Any], p1: dict[str, Any], b: tuple[int, ...]) -> bool:
    """Detect an unobserved jump across the box between two outside samples (diagnostic only; never counts as entry)."""
    if _in_box(p0, b) or _in_box(p1, b):
        return False
    a0 = (float(p0["x"]), float(p0["y"]), float(p0["z"]))
    a1 = (float(p1["x"]), float(p1["y"]), float(p1["z"]))
    t_min, t_max = 0.0, 1.0
    for c0, c1, (lo, hi) in zip(a0, a1, _box_ranges(b)):
        d = c1 - c0
        if d == 0.0:
            if (lo is not None and c0 < lo) or (hi is not None and c0 >= hi):
                return False
            continue
        if lo is not None:
            t = (lo - c0) / d
            t_min, t_max = (max(t_min, t), t_max) if d > 0.0 else (t_min, min(t_max, t))
        if hi is not None:
            t = (hi - c0) / d
            t_min, t_max = (t_min, min(t_max, t)) if d > 0.0 else (max(t_min, t), t_max)
        if t_min > t_max:
            return False
    t_mid = (t_min + t_max) * 0.5
    return _in_box({k: a0[i] + (a1[i] - a0[i]) * t_mid for i, k in enumerate(("x", "y", "z"))}, b)


def _daytime_delta(d0: Any, d1: Any, observe_s: float) -> tuple[float, float, bool]:
    """Compute (delta, raw_delta, rolled_over) without treating backward steps or resets as midnight wrap."""
    if not finite(d0) or not finite(d1):
        raise Failure(f"pos response missing finite daytime (start={d0!r}, end={d1!r})")
    v0, v1 = float(d0), float(d1)
    raw = v1 - v0
    if raw >= 0.0:
        return raw, raw, False
    wrapped = raw + DAY_SECONDS
    max_wrap = min(DAY_SECONDS / 4.0, max(300.0, max(0.0, observe_s) * 60.0))
    if (0.0 <= v0 <= DAY_SECONDS and 0.0 <= v1 <= DAY_SECONDS
            and v0 >= DAY_SECONDS - max_wrap and v1 <= max_wrap and 0.0 < wrapped <= max_wrap):
        return wrapped, raw, True
    return raw, raw, False


def _validate_quest_state(state: Any, what: str) -> int:
    if not is_int(state) or not (0 <= state <= 4):
        raise Failure(f"{what} has missing or invalid state: {state!r}")
    return state


def _check_quest_id(resp: dict[str, Any], key: str, qid: int, what: str) -> None:
    got = resp.get(key)
    if not is_int(got) or got != qid:
        raise Failure(f"{what} returned {key} {got!r} (expected {qid})")


def _read_quest_get(server: Any, qid: int, where: str) -> dict[str, Any]:
    what = f"quest.get {where}"
    resp = _require_dict(server.call("quest.get", quest=qid), what)
    _check_quest_id(resp, "id", qid, what)
    _validate_quest_state(resp.get("state"), what)
    if not isinstance(resp.get("list"), str):
        raise Failure(f"{what} has missing or invalid list: {resp.get('list')!r}")
    if not isinstance(resp.get("met"), bool):
        raise Failure(f"{what} has missing or invalid met: {resp.get('met')!r}")
    return resp


def _read_quest_why(server: Any, qid: int, where: str) -> dict[str, Any]:
    what = f"quest.why {where}"
    resp = _require_dict(server.call("quest.why", quest=qid), what)
    _check_quest_id(resp, "quest", qid, what)
    state = _validate_quest_state(resp.get("state"), what)
    if "steps" in resp and resp["steps"] is not None and not isinstance(resp["steps"], list):
        raise Failure(f"{what} has invalid steps type: {type(resp['steps']).__name__}")
    if "gates" in resp:
        if not isinstance(resp["gates"], list):
            raise Failure(f"{what} has invalid gates type: {type(resp['gates']).__name__}")
        for idx, g in enumerate(resp["gates"]):
            if not isinstance(g, dict):
                raise Failure(f"{what} gates[{idx}] is not a dict")
            if "raw16" in g and (not isinstance(g["raw16"], list) or not all(is_int(w) for w in g["raw16"])):
                raise Failure(f"{what} gates[{idx}] has invalid raw16")
    if state == 3 and "steps" not in resp:
        raise Failure(f"{what} for open quest {qid} missing 'steps' field")
    return resp


def _find_open_box_gate(why: dict[str, Any]) -> dict[str, Any] | None:
    for g in why.get("gates") or []:
        raw16 = g.get("raw16") if isinstance(g, dict) else None
        if (isinstance(g, dict) and g.get("type") == 5 and not g.get("start") and not g.get("met")
                and isinstance(raw16, list) and len(raw16) >= 6 and all(is_int(w) for w in raw16[:6])):
            return g
    return None


def _parse_world_case(case: dict[str, Any]) -> tuple[int, float, float]:
    return (
        validate_area(case.get("area", 0)),
        parse_duration(case.get("settle", 10.0), "world settle", allow_zero=True),
        parse_duration(case.get("observe", 10.0), "world observe", allow_zero=False),
    )


def _parse_quest_case(case: dict[str, Any]) -> tuple[int, int, float, float, float, float]:
    qid = case.get("quest")
    if not is_int(qid) or qid <= 0:
        raise Failure(f"invalid quest id: {qid!r}")
    return (
        qid, validate_area(case.get("area", 0)),
        parse_duration(case.get("settle", 12.0), "quest settle", allow_zero=True),
        parse_duration(case.get("why_timeout", 15.0), "why_timeout", allow_zero=False),
        parse_duration(case.get("tp_timeout", 10.0), "tp_timeout", allow_zero=False),
        parse_duration(case.get("walk_timeout", 20.0), "walk_timeout", allow_zero=False),
    )


def _parse_movement_case(case: dict[str, Any]) -> tuple[int, float]:
    return (
        validate_area(case.get("area", 0)),
        parse_duration(case.get("seconds", 45), "movement seconds", allow_zero=False),
    )


def _parse_trip_case(case: dict[str, Any]) -> tuple[int, float | None, int | None, int | None]:
    area = validate_area(case.get("area", 0))
    if area > 5:
        raise Failure(f"invalid trip area: {area!r} (expected int in [0, 5])")
    settle_s = (
        parse_duration(case["settle_s"], "trip settle_s", allow_zero=True, max_s=120.0)
        if "settle_s" in case
        else None
    )
    if "leg_timeout_s" in case:
        parse_duration(case["leg_timeout_s"], "trip leg_timeout_s", max_s=600.0)
    has_target = "target" in case
    has_doll = "doll" in case
    if has_target and has_doll:
        raise Failure("trip case cannot set both 'target' and 'doll'")
    target: int | None = None
    if has_target:
        raw_target = case["target"]
        if not is_int(raw_target) or not (1 <= raw_target <= 5):
            raise Failure(f"invalid trip target: {raw_target!r} (expected int in [1, 5])")
        target = raw_target
    doll: int | None = None
    if has_doll:
        raw_doll = case["doll"]
        if not is_int(raw_doll) or not (1 <= raw_doll <= 65535):
            raise Failure(f"invalid trip doll: {raw_doll!r} (expected int in [1, 65535])")
        doll = raw_doll
    return area, settle_s, target, doll


def _parse_request_case(case: dict[str, Any]) -> tuple[int, int, list[int], list[int], float, float, float, float]:
    req_id = case.get("request")
    if not is_int(req_id) or not (1 <= req_id <= 65535):
        raise Failure(f"invalid request id: {req_id!r} (expected int in [1, 65535])")
    area = validate_area(case.get("area", 0))
    if area > 5:
        raise Failure(f"invalid request area: {area!r} (expected int in [0, 5])")
    raw_q = case.get("open_quests", ())
    if not isinstance(raw_q, (list, tuple)) or not all(is_int(q) and 1 <= q <= 65535 for q in raw_q):
        raise Failure(f"invalid open_quests: {raw_q!r}")
    raw_c = case.get("choices", ())
    if not isinstance(raw_c, (list, tuple)) or not all(is_int(c) and 0 <= c <= 255 for c in raw_c):
        raise Failure(f"invalid choices: {raw_c!r}")
    return (
        req_id,
        area,
        [int(q) for q in raw_q],
        [int(c) for c in raw_c],
        parse_duration(case.get("settle", 10.0), "request settle", allow_zero=True),
        parse_duration(case.get("story_timeout", 90.0), "story_timeout", allow_zero=False),
        parse_duration(case.get("offer_timeout", 15.0), "offer_timeout", allow_zero=False),
        parse_duration(case.get("talk_timeout", 60.0), "talk_timeout", allow_zero=False),
    )


_CASE_PARSERS = {
    "world": _parse_world_case,
    "quest": _parse_quest_case,
    "movement": _parse_movement_case,
    "trip": _parse_trip_case,
    "request": _parse_request_case,
}


def validate_case_args(case: dict[str, Any]) -> None:
    parser = _CASE_PARSERS.get(case.get("kind"))
    if parser is None:
        raise Failure(f"unknown case kind: {case.get('kind')!r}")
    parser(case)


def _sample_world(
    server: Any, slot: int, label: str
) -> tuple[dict[str, Any], dict[str, Any], dict[tuple[int, int], tuple[float, float]], dict[str, Any]]:
    pos_resp = _require_dict(server.call("pos"), f"pos ({label})")
    npcs_resp = _require_dict(server.call("npcs"), f"npcs ({label})")
    quests_resp = _require_dict(server.call("quest.list", all=True), f"quest.list ({label})")
    if "stage_up" in pos_resp and pos_resp["stage_up"] is not True:
        raise Failure(f"server stage is not up at {label} of world probe")
    bot_pos = extract_player_pos(pos_resp, slot)
    if bot_pos is None:
        raise Failure(f"missing server position for slot {slot} at {label} of world probe")
    npcs_raw = npcs_resp.get("npcs")
    if not isinstance(npcs_raw, list):
        raise Failure(f"npcs response missing 'npcs' list at {label} of world probe")
    npc_map = {
        (it["chara"], it["actor_id"]): (float(it["x"]), float(it["z"]))
        for it in npcs_raw
        if isinstance(it, dict) and is_int(it.get("chara")) and is_int(it.get("actor_id"))
        and finite(it.get("x")) and finite(it.get("z"))
    }
    states = quests_resp.get("states")
    if not isinstance(states, dict):
        raise Failure(f"quest.list response missing 'states' dict at {label} of world probe")
    return pos_resp, bot_pos, npc_map, states


def case_world(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
    area, settle_s, observe_s = _parse_world_case(case)
    ev: dict[str, Any] = {"slot": slot, "requested_area": area}
    _sleep_checked(settle_s, server, bot)
    if mismatch := _check_area(server, area, ev):
        return mismatch

    p0, b0, m0, s0 = _sample_world(server, slot, "start")
    _sleep_checked(observe_s, server, bot)
    p1, b1, m1, s1 = _sample_world(server, slot, "end")

    day_delta, raw_delta, rolled_over = _daytime_delta(p0.get("daytime"), p1.get("daytime"), observe_s)
    dists = [math.hypot(m1[k][0] - m0[k][0], m1[k][1] - m0[k][1]) for k in m0 if k in m1]
    moved = sum(1 for d in dists if d > 1.0)
    keys = sorted(set(s0) | set(s1), key=lambda k: (0, int(k)) if isinstance(k, str) and k.isdigit() else (1, str(k)))
    ev.update({
        "area": p1.get("area", ev.get("area")),
        "daytime": {
            "start": round(float(p0["daytime"]), 2), "end": round(float(p1["daytime"]), 2),
            "delta": round(day_delta, 3), "raw_delta": round(raw_delta, 3), "rolled_over": rolled_over,
        },
        "npcs_horiz": {"tracked": len(dists), "moved": moved, "max_units": round(max(dists, default=0.0), 1)},
        "bot_pos": {
            "start": _pos_xyz(b0), "end": _pos_xyz(b1),
            "moved_horiz": round(math.hypot(b1["x"] - b0["x"], b1["z"] - b0["z"]), 1),
        },
        "quest_state_diffs": {k: [s0.get(k), s1.get(k)] for k in keys if s0.get(k) != s1.get(k)},
    })
    if day_delta > 0.0 and moved > 0:
        return _result(OBSERVED, f"daytime advanced +{day_delta:.2f}s and {moved}/{len(dists)} NPCs moved horizontally", ev)
    parts = []
    if day_delta <= 0.0:
        parts.append(f"daytime did not advance (delta={day_delta:.3f}s, raw={raw_delta:.3f}s)")
    if moved == 0:
        parts.append(f"no tracked NPCs moved horizontally (0/{len(dists)})")
    return _result(FAILED, "; ".join(parts), ev)


def _stage_box_start(
    bounds: tuple[int, ...], cur: dict[str, Any], bot: Any, qid: int, ev: dict[str, Any]
) -> tuple[float, float, float] | dict[str, Any]:
    x0, y0, z0, x1, y1, z1 = bounds
    if x0 < 0:
        return _result(NOT_REACHABLE, f"quest {qid} box gate has unbounded west x0={x0} (line driver requires x0 >= 0)", ev)
    if (x1 >= 0 and x1 <= x0) or (y0 >= 0 and y1 >= 0 and y1 <= y0) or (z0 >= 0 and z1 >= 0 and z1 <= z0):
        return _result(NOT_REACHABLE, f"quest {qid} box gate has empty bounds {list(bounds)}", ev)

    sx = (x0 - 1.5) * CELL + ORIGIN
    if y0 >= 0:
        sy = (y0 + 1 if y1 < 0 or y0 + 1 < y1 else y0) * CELL
    else:
        sy = min(float(cur["y"]), (y1 - 1) * CELL) if y1 >= 0 else float(cur["y"])
    if z0 >= 0 and z1 >= 0:
        sz = float(middle(z0, z1, cur["z"], ORIGIN))
    elif z0 >= 0:
        sz = max(float(cur["z"]), (z0 + 0.5) * CELL + ORIGIN)
    else:
        sz = min(float(cur["z"]), (z1 - 0.5) * CELL + ORIGIN) if z1 >= 0 else float(cur["z"])

    if _in_box({"x": sx, "y": sy, "z": sz}, bounds) or not _in_box({"x": (x0 + 0.5) * CELL + ORIGIN, "y": sy, "z": sz}, bounds):
        return _result(NOT_REACHABLE, f"quest {qid} box bounds {list(bounds)} incompatible with line-crossing staging", ev)
    radius = getattr(bot, "radius", 300.0)
    if not finite(radius) or 2.0 * float(radius) <= 1.5 * CELL:
        span = 2.0 * float(radius) if finite(radius) else radius
        return _result(TOOL_FAULT, f"bot line span ({span!r}) too short to cross into box", ev)
    return sx, sy, sz


def _quest_prepare(
    server: Any, bot: Any, slot: int, qid: int, area: int, settle_s: float, ev: dict[str, Any]
) -> tuple[dict[str, Any], dict[str, Any]] | dict[str, Any]:
    _sleep_checked(settle_s, server, bot)
    if mismatch := _check_area(server, area, ev):
        return mismatch
    q0 = _read_quest_get(server, qid, "before quest.start")
    ev["q0"] = q0
    if q0["state"] == 4:
        return _result(NOT_REACHABLE, f"quest {qid} is already complete (state 4) in this seed", ev)
    if q0["state"] >= 2 or q0["list"] or q0["met"]:
        return _result(
            NOT_REACHABLE,
            f"quest {qid} is not clean unstarted (state={q0['state']}, list={q0['list']!r}, met={q0['met']})",
            ev,
        )
    _stop_bot_walking(bot)
    p_init = player_pos(server, slot)
    if p_init is None:
        return _result(TOOL_FAULT, f"missing server position for slot {slot} before quest.start", ev)
    ev["init_pos"] = _pos_xyz(p_init)
    return q0, p_init


def _classify_missing_gate(
    qid: int, why_timeout_s: float, last_q: dict[str, Any], last_why: dict[str, Any], ev: dict[str, Any]
) -> dict[str, Any]:
    ev["q_after_start"] = last_q
    if last_why["state"] != 3:
        return _result(
            TOOL_FAULT,
            f"quest.why did not report state=3 within {why_timeout_s:.1f}s after quest.start "
            f"(why.state={last_why['state']}, quest.get.state={last_q['state']})",
            ev,
        )
    steps = last_why["steps"]
    if steps is None:
        return _result(NOT_REACHABLE, f"quest {qid} steps is null (content unavailable or not loaded in area {ev.get('area')})", ev)
    if not isinstance(steps, list) or len(steps) > 0:
        return _result(NOT_REACHABLE, f"quest {qid} has steps (unsupported driver)", ev)
    open_gates = [g for g in (last_why.get("gates") or []) if isinstance(g, dict) and not g.get("start")]
    if any(g.get("type") == 5 and not g.get("met") for g in open_gates):
        return _result(NOT_REACHABLE, f"quest {qid} type-5 gate lacks 6 integer raw16 bounds", ev)
    if any(g.get("type") == 5 and g.get("met") for g in open_gates):
        return _result(NOT_REACHABLE, f"quest {qid} type-5 box gate is already met before walk", ev)
    if open_gates:
        types = sorted({g.get("type") for g in open_gates}, key=str)
        return _result(NOT_REACHABLE, f"quest {qid} has unsupported open gate type(s) {types} (only type-5 box quests supported)", ev)
    return _result(NOT_REACHABLE, f"quest {qid} reported state=3 and steps=[] with no open unmet type-5 gate", ev)


def _quest_open_box_gate(
    server: Any, bot: Any, qid: int, why_timeout_s: float, ev: dict[str, Any]
) -> tuple[int, ...] | dict[str, Any]:
    start_resp = _require_dict(server.call("quest.start", quest=qid, state=3), "quest.start")
    if "id" in start_resp:
        _check_quest_id(start_resp, "id", qid, "quest.start")
    if "state" in start_resp:
        _validate_quest_state(start_resp["state"], "quest.start")

    t0 = time.monotonic()
    deadline = t0 + why_timeout_s
    last_q: dict[str, Any] = {}
    last_why: dict[str, Any] = {}
    gate: dict[str, Any] | None = None
    early: dict[str, Any] | None = None
    while True:
        _check_alive(server, bot, "waiting for quest.why after quest.start")
        last_q = _read_quest_get(server, qid, "after quest.start")
        last_why = _read_quest_why(server, qid, "after quest.start")
        if last_q["state"] == 4:
            ev["q_after_start"] = last_q
            early = _result(NOT_REACHABLE, f"quest {qid} completed during staging before teleport/walk", ev)
            break
        if last_why["state"] == 3:
            steps = last_why["steps"]
            if isinstance(steps, list) and len(steps) > 0:
                early = _result(NOT_REACHABLE, f"quest {qid} has {len(steps)} open step(s); unsupported driver (gate-only box quests only)", ev)
                break
            if steps == [] and (gate := _find_open_box_gate(last_why)) is not None:
                break
        if time.monotonic() >= deadline:
            break
        time.sleep(0.25)

    ev.update({"why_wait_s": round(time.monotonic() - t0, 2), "why": last_why})
    if early is not None:
        return early
    if gate is None:
        return _classify_missing_gate(qid, why_timeout_s, last_q, last_why, ev)
    return tuple(signed16(w) for w in gate["raw16"][:6])


def _quest_stage_and_teleport(
    server: Any, bot: Any, slot: int, qid: int, bounds: tuple[int, ...], p_init: dict[str, Any],
    tp_timeout_s: float, ev: dict[str, Any],
) -> tuple[dict[str, Any], dict[str, Any]] | dict[str, Any]:
    ev["bounds"] = list(bounds)
    cur = player_pos(server, slot)
    if cur is None:
        return _result(TOOL_FAULT, f"missing server position for slot {slot} before teleport", ev)
    init_in_box = _in_box(p_init, bounds) or _in_box(cur, bounds)
    ev["init_in_box"] = init_in_box

    staged = _stage_box_start(bounds, cur, bot, qid, ev)
    if isinstance(staged, dict):
        return staged
    sx, sy, sz = staged
    ev["start_pos"] = [round(sx, 1), round(sy, 1), round(sz, 1)]

    server.call("tp", slot=slot, x=sx, y=sy, z=sz, yaw=0)
    tp_deadline = time.monotonic() + tp_timeout_s
    while True:
        _check_alive(server, bot, "waiting for teleport start")
        last_tp = player_pos(server, slot)
        if last_tp is not None and math.hypot(last_tp["x"] - sx, last_tp["z"] - sz) < 50.0:
            break
        if time.monotonic() >= tp_deadline:
            ev["last_tp_pos"] = _pos_xyz(last_tp) if last_tp is not None else None
            return _result(TOOL_FAULT, f"slot {slot} did not reach teleport start within {tp_timeout_s:.1f}s", ev)
        time.sleep(0.2)

    _sleep_checked(1.0, server, bot)
    q_pre = _read_quest_get(server, qid, "before walk")
    p_pre = player_pos(server, slot)
    ev.update({"pre_pos": _pos_xyz(p_pre) if p_pre is not None else None, "q_pre": q_pre})
    if p_pre is None:
        return _result(TOOL_FAULT, f"missing server position for slot {slot} before walk", ev)
    if _in_box(p_pre, bounds):
        return _result(TOOL_FAULT, f"slot {slot} is inside box before walk (pos={ev['pre_pos']}, bounds={list(bounds)})", ev)
    if q_pre["state"] not in (3, 4):
        return _result(FAILED, f"quest {qid} left state 3 before walk (state={q_pre['state']}, met={q_pre['met']})", ev)
    if q_pre["state"] == 4 or q_pre["met"]:
        if init_in_box:
            what = "completed" if q_pre["state"] == 4 else "gate already met"
            return _result(NOT_REACHABLE, f"quest {qid} {what} before walk (bot started inside box before teleport)", ev)
        what = "completed early (state 4)" if q_pre["state"] == 4 else "already met"
        return _result(FAILED, f"quest {qid} {what} before walk while bot remained outside box", ev)
    return p_pre, q_pre


def _quest_walk_and_observe(
    server: Any, bot: Any, slot: int, qid: int, bounds: tuple[int, ...],
    q0: dict[str, Any], p_pre: dict[str, Any], q_pre: dict[str, Any],
    walk_timeout_s: float, ev: dict[str, Any],
) -> dict[str, Any]:
    walk_t0 = time.monotonic()
    walk_deadline = walk_t0 + walk_timeout_s
    saw_inside = inside_on_completion = jumped_across = False
    jump_pair: list[list[float]] | None = None
    first_inside_pos: list[float] | None = None
    p_prev, p_end, q_end = p_pre, p_pre, q_pre
    missing_streak = missing_total = polls = 0

    def _finish_ev() -> None:
        ev.update({
            "end_pos": _pos_xyz(p_end), "first_inside_pos": first_inside_pos,
            "states": [q0["state"], q_pre["state"], q_end["state"]], "q_end": q_end,
            "crossed": saw_inside, "inside_on_completion": inside_on_completion,
            "jumped_across": jumped_across, "jump_pair": jump_pair,
            "polls": polls, "missing_pos_polls": missing_total, "walk_s": round(time.monotonic() - walk_t0, 2),
        })

    def _done(status: str, reason: str) -> dict[str, Any]:
        _finish_ev()
        return _result(status, reason, ev)

    jump_msg = f"insufficient evidence: slot {slot} jumped across box without a sampled server position inside"
    bot.send("walk")
    try:
        while True:
            _check_alive(server, bot, "during walk")
            polls += 1
            # Sample quest before pos so a genuine inside sample on completion catches the race without interpolation.
            q = _read_quest_get(server, qid, "during walk")
            p = player_pos(server, slot)
            q_end = q
            if p is None:
                missing_streak += 1
                missing_total += 1
            else:
                missing_streak = 0
                p_end = p
                if _in_box(p, bounds):
                    if not saw_inside:
                        saw_inside = True
                        first_inside_pos = _pos_xyz(p)
                        inside_on_completion = q["state"] == 4
                elif not saw_inside and _jumped_across_box(p_prev, p, bounds):
                    jumped_across = True
                    if jump_pair is None:
                        jump_pair = [_pos_xyz(p_prev), _pos_xyz(p)]
                p_prev = p
            if q["state"] == 4:
                if saw_inside:
                    detail = "with verified server position inside box on completion" if inside_on_completion else "after verified box entry"
                    return _done(OBSERVED, f"quest {qid} moved 3 -> 4 {detail}")
                if p is None:
                    return _done(TOOL_FAULT, f"missing server position for slot {slot} when quest {qid} reached state 4")
                if jumped_across:
                    return _done(TOOL_FAULT, f"{jump_msg} when quest {qid} reached state 4")
                return _done(FAILED, f"quest {qid} completed early (state 4) while slot {slot} remained outside box")
            if q["state"] != 3:
                return _done(FAILED, f"quest {qid} left state 3 during walk (state={q['state']}, met={q['met']})")
            if missing_streak >= 5:
                return _done(TOOL_FAULT, f"missing server position for slot {slot} for {missing_streak} consecutive polls during walk")
            if time.monotonic() >= walk_deadline:
                break
            time.sleep(0.2)
    finally:
        _stop_bot_walking(bot)

    _finish_ev()
    try:
        ev["why_end"] = _read_quest_why(server, qid, "after walk")
    except (BridgeError, Failure, OSError):
        pass
    if saw_inside:
        return _result(FAILED, f"quest {qid} did not complete after verified box entry (state={q_end['state']}, met={q_end['met']})", ev)
    if jumped_across:
        return _result(TOOL_FAULT, f"{jump_msg} within {walk_timeout_s:.1f}s (state={q_end['state']})", ev)
    if polls > 0 and missing_total == polls:
        return _result(TOOL_FAULT, f"missing server position for slot {slot} throughout walk ({missing_total} polls)", ev)
    return _result(TOOL_FAULT, f"slot {slot} did not enter box within {walk_timeout_s:.1f}s (state={q_end['state']}, end_pos={ev['end_pos']})", ev)


def case_quest(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
    qid, area, settle_s, why_timeout_s, tp_timeout_s, walk_timeout_s = _parse_quest_case(case)
    ev: dict[str, Any] = {"quest": qid, "requested_area": area, "slot": slot}
    if getattr(bot, "path", "line") != "line":
        return _result(TOOL_FAULT, f"quest box crossing requires line bot path (got {getattr(bot, 'path', None)!r})", ev)

    prep = _quest_prepare(server, bot, slot, qid, area, settle_s, ev)
    if isinstance(prep, dict):
        return prep
    q0, p_init = prep

    bounds = _quest_open_box_gate(server, bot, qid, why_timeout_s, ev)
    if isinstance(bounds, dict):
        return bounds

    staged = _quest_stage_and_teleport(server, bot, slot, qid, bounds, p_init, tp_timeout_s, ev)
    if isinstance(staged, dict):
        return staged
    p_pre, q_pre = staged
    return _quest_walk_and_observe(server, bot, slot, qid, bounds, q0, p_pre, q_pre, walk_timeout_s, ev)


def case_movement(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
    area, seconds = _parse_movement_case(case)
    ev: dict[str, Any] = {"slot": slot, "requested_area": area, "seconds": seconds}
    _check_alive(server, bot, "before movement observation")
    if mismatch := _check_area(server, area, ev):
        return mismatch
    if slot is not None and player_pos(server, slot) is None:
        return _result(TOOL_FAULT, f"missing server position for slot {slot} before movement observation", ev)

    try:
        import bot_walk  # type: ignore[import-not-found]
    except ImportError as exc:
        return _result(TOOL_FAULT, f"bot_walk module is not available: {exc}", ev)
    observe = getattr(bot_walk, "observe", None)
    if not callable(observe):
        return _result(TOOL_FAULT, "bot_walk.observe is missing or not callable", ev)

    raw = observe(server, seconds=seconds)
    _check_alive(server, bot, "after movement observation")
    if not isinstance(raw, dict):
        return _result(TOOL_FAULT, f"bot_walk.observe returned {type(raw).__name__}, expected dict", {**ev, "raw": repr(raw)[:300]})
    status, reason, evidence = raw.get("status"), raw.get("reason"), raw.get("evidence")
    if status not in VALID_STATUSES:
        return _result(TOOL_FAULT, f"bot_walk.observe returned invalid status {status!r}", {**ev, "raw": raw})
    if not isinstance(reason, str) or not isinstance(evidence, dict):
        return _result(TOOL_FAULT, "bot_walk.observe returned invalid reason or evidence", {**ev, "raw": raw})
    return _result(status, reason, evidence)


_CASE_RUNNERS = {"world": case_world, "quest": case_quest, "movement": case_movement}


def run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
    """Run one server-side case (`world`, `quest`, or `movement`) and return {status, reason, evidence}."""
    if not isinstance(case, dict):
        return _result(TOOL_FAULT, f"case must be a dict, got {type(case).__name__}", {"case": repr(case)[:200]})
    runner = _CASE_RUNNERS.get(case.get("kind"))
    if runner is None:
        return _result(TOOL_FAULT, f"unknown case kind: {case.get('kind')!r}", {"case": case})
    try:
        return runner(server, bot, slot, case)
    except (SlotMixupError, Failure, BridgeError, OSError) as exc:
        return _result(TOOL_FAULT, str(exc), {"case": case, "slot": slot})
    except Exception:
        return _result(TOOL_FAULT, "unexpected exception during case", {"case": case, "slot": slot, "traceback": traceback.format_exc()})
