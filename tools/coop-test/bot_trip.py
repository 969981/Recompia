# SPDX-License-Identifier: GPL-3.0-or-later
"""Server-side bot round-trip travel runner (ordinary travel, dream, and doll inspect)."""
from __future__ import annotations

import math
import os
import re
import sys
import time
from typing import Any, Sequence

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot_client import Failure, SlotMixupError, extract_player_pos  # noqa: E402
from playtest_schedule import MAX_OPT_IN_PLAYERS  # noqa: E402

OBSERVED, FAILED, NOT_REACHABLE, TOOL_FAULT = "observed", "failed", "not reachable", "tool fault"
DREAM_STAGE = 12
POLL_S = 0.25
DEFAULT_LEG_TIMEOUT_S = 180.0
OPENING_TALK_WAIT_S = 90.0
OPENING_TALK_QUIET_S = 2.0
DOLL_BUSY_RETRIES = 3
DOLL_POST_TALK_GRACE_S = 20.0
DOLL_LOG_FLUSH_WAIT_S = 5.0

_RE_GO = re.compile(r"travel go for move (\d+) \(stage (\d+)\b")
_RE_CANCEL = re.compile(r"travel cancel for move (\d+) \(stage (\d+)(?:: ([^)]*))?\)")
_RE_UNKNOWN = re.compile(r"unknown command '([^']+)'")
_RE_BOT_TOOL_FAULT = re.compile(
    r"land(?: \d+)? (?:refused|not applied)|travel ready for move|ignored unexpected Go|doll not sent:"
)
_RE_ANY_TALK_START = re.compile(r"talks: talk (\d+) started: (?:slot \d+\b|the story's event \d+\b)")
_RE_TALK_OVER = re.compile(
    r"talks: talk (\d+) of slot (\d+) [^\n]*? over after [0-9.]+ s: ([^;\n]*); \d+ answers, (\d+) by default"
)
_RE_ASK_SLOT = re.compile(r"talks: ask (\d+) from slot (\d+)\b")
_RE_ASK_INSPECT = re.compile(r"talks: ask (\d+) is craft-station inspect \(param 0x([0-9a-fA-F]+)\)")
_RE_DOLL_NEXT = re.compile(
    r"talks: ask (\d+) from slot (\d+)\b|"
    r"talks: talk (\d+) started: (?:slot (\d+)\b|the story's event (\d+)\b)"
)
_RE_SRV_ASK_NO = re.compile(r"server travel: \S+ asked by [^\n]+ from stage \d+ to [^\n]+?: (?!accepted)([^\n]+)")
_RE_SRV_FAIL = re.compile(
    r"server travel (\d+): (?:refused: ([^\n]+)|no new area after [^\n]+|[^\n]+ cannot be carried on: ([^\n]+))"
)
_RE_NO_LAND = re.compile(r"server travel (\d+): nobody can land on this island")
_RE_DRIFLOON_AREA0 = re.compile(r"Drifloon (?:lives in|was moved to) area 0\b", re.I)
_RE_NOT_REACH = re.compile(
    r"no room|not enough room|Drifloon (?:lives in|was moved to) area [1-9]\d*\b|"
    r"cannot be visited|not unlocked|already|not there|no craft-station inspect",
    re.I,
)
_RE_BUSY_TALK = re.compile(r"talk \d+ of slot \d+ is running|last talk's event has not let go|world is playing an event")
_VALID_DOLL_OUTCOMES = frozenset({"done", "ok", "the area went away"})


def _res(status: str, reason: str, ev: dict[str, Any]) -> dict[str, Any]:
    return {"status": status, "reason": reason, "evidence": ev}


def _is_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _finite(v: Any) -> bool:
    return not isinstance(v, bool) and isinstance(v, (int, float)) and math.isfinite(float(v))


def _classify_refusal(why: str) -> str:
    if _RE_DRIFLOON_AREA0.search(why):
        return FAILED
    return NOT_REACHABLE if _RE_NOT_REACH.search(why) else FAILED


def _alive_err(server: Any, bots: Sequence[Any], where: str, ev: dict[str, Any]) -> dict[str, Any] | None:
    if not server.alive():
        return _res(FAILED, f"server exited unexpectedly {where}", ev)
    for b in bots:
        if not b.alive():
            return _res(TOOL_FAULT, f"bot slot {b.slot} exited unexpectedly {where}", ev)
    return None


def _sleep(seconds: float, deadline: float, server: Any, bots: Sequence[Any], where: str, ev: dict[str, Any]) -> dict[str, Any] | None:
    end = min(deadline, time.monotonic() + max(0.0, seconds))
    while True:
        if err := _alive_err(server, bots, where, ev):
            return err
        rem = end - time.monotonic()
        if rem <= 0.0:
            return None
        time.sleep(min(POLL_S, rem))


def _status(server: Any) -> tuple[bool, int]:
    st = server.call("status")
    if not isinstance(st, dict) or not isinstance(st.get("stage_up"), bool) or not _is_int(st.get("area")):
        raise ValueError("invalid status response")
    return st["stage_up"], int(st["area"])


def _check_bot_faults(bot_news: dict[int, str], ev: dict[str, Any]) -> dict[str, Any] | None:
    for slot, txt in bot_news.items():
        if um := _RE_UNKNOWN.search(txt):
            return _res(TOOL_FAULT, f"bot slot {slot} rejected command '{um.group(1)}'", ev)
        if fm := _RE_BOT_TOOL_FAULT.search(txt):
            return _res(TOOL_FAULT, f"bot slot {slot} travel/tool error: {fm.group(0)}", ev)
    return None


def _check_travel_errors(
    srv_new: str, bot_news: dict[int, str], leg_key: str, ev: dict[str, Any], *, allow_not_reach: bool = True, move_id: int | None = None
) -> dict[str, Any] | None:
    # A late line from the preceding leg cannot cancel the current move.
    if move_id is None:
        seen = {int(m.group(1)) for log in bot_news.values() for m in _RE_GO.finditer(log)}
        if len(seen) == 1:
            move_id = seen.pop()

    def matching(pattern: re.Pattern[str], log: str) -> re.Match[str] | None:
        return next((m for m in pattern.finditer(log) if move_id is None or int(m.group(1)) == move_id), None)

    if matching(_RE_NO_LAND, srv_new):
        return _res(NOT_REACHABLE if allow_not_reach else FAILED, f"{leg_key}: server reported nobody can land on island", ev)
    if am := _RE_SRV_ASK_NO.search(srv_new):
        why = am.group(1).strip()
        return _res(_classify_refusal(why) if allow_not_reach else FAILED, f"{leg_key} travel rejected: {why}", ev)
    if fm := matching(_RE_SRV_FAIL, srv_new):
        why = (fm.group(2) or fm.group(3) or "travel failed").strip()
        return _res(_classify_refusal(why) if allow_not_reach else FAILED, f"{leg_key} travel {fm.group(1)} failed: {why}", ev)
    for slot, txt in bot_news.items():
        if cm := matching(_RE_CANCEL, txt):
            why = (cm.group(3) or "cancelled").strip()
            return _res(_classify_refusal(why) if allow_not_reach else FAILED, f"{leg_key} travel cancel on slot {slot}: {why}", ev)
    return None


def _wait_opening_talks(server: Any, bots: Sequence[Any], deadline: float, ev: dict[str, Any]) -> dict[str, Any] | None:
    wait_end = min(deadline, time.monotonic() + OPENING_TALK_WAIT_S)
    waited = False
    last_started: set[int] = set()
    quiet_since: float | None = None
    while True:
        if err := _alive_err(server, bots, "waiting for opening talks", ev):
            return err
        log = server.read_log()
        started = {int(m.group(1)) for m in _RE_ANY_TALK_START.finditer(log)}
        ended = {int(m.group(1)) for m in _RE_TALK_OVER.finditer(log)}
        if not started:
            ev["opening_talks_settled"] = waited
            return None
        active = started - ended
        now = time.monotonic()
        if active:
            waited = True
            last_started = started
            quiet_since = None
        else:
            if started != last_started or quiet_since is None:
                last_started = started
                quiet_since = now
            if now - quiet_since >= OPENING_TALK_QUIET_S:
                ev["opening_talks_settled"] = waited
                ev["opening_talks"] = sorted(started)
                return None
        if now >= wait_end:
            if active:
                return _res(FAILED, f"opening talk(s) {sorted(active)} did not finish before deadline", ev)
            ev["opening_talks_settled"] = waited
            ev["opening_talks"] = sorted(started)
            return None
        time.sleep(POLL_S)


def _arrival_xyz(server: Any, srv_slice: str, move_id: int, stage: int) -> tuple[tuple[float, float, float], str] | None:
    pos = server.call("pos")
    if isinstance(pos, dict) and pos.get("stage_up") is True and pos.get("area") == stage:
        if "players" in pos:
            entry = extract_player_pos(pos, 0)
            if entry is not None:
                return (float(entry["x"]), float(entry["y"]), float(entry["z"])), "pos"
        elif pos.get("present") is True and pos.get("slot") == 0 and all(_finite(pos.get(k)) for k in ("x", "y", "z")):
            return (float(pos["x"]), float(pos["y"]), float(pos["z"])), "pos"
    m = re.search(
        rf"server travel {move_id}: arrival spot, [^:\n]* in stage {stage}: .*?"
        r"the server's body \((-?\d+(?:\.\d+)?),\s*(-?\d+(?:\.\d+)?),\s*(-?\d+(?:\.\d+)?)\)",
        srv_slice,
    )
    return ((float(m.group(1)), float(m.group(2)), float(m.group(3))), "arrival_spot_log") if m else None


def _check_doll_inspect(srv_slice: str, req_slot: int, doll: int, info: dict[str, Any]) -> tuple[str, str] | None:
    want_param = doll & 0xFFFF
    slot_asks = {int(m.group(1)) for m in _RE_ASK_SLOT.finditer(srv_slice) if int(m.group(2)) == req_slot}
    inspect_matches = [
        m for m in _RE_ASK_INSPECT.finditer(srv_slice)
        if int(m.group(1)) in slot_asks and int(m.group(2), 16) == want_param
    ]
    if not inspect_matches:
        return None

    im = inspect_matches[-1]
    seq = int(im.group(1))
    info["ask_seq"] = seq
    after = srv_slice[im.end():]

    rm = re.search(rf"talks: ask {seq} from slot {req_slot} for creature \d+ refused: ([^\n]+)", after)
    if rm:
        why = rm.group(1).strip()
        if _RE_BUSY_TALK.search(why):
            return "retry", why
        return _classify_refusal(why), f"doll inspect refused: {why}"

    tid = info.get("talk_id")
    if tid is None:
        nm = _RE_DOLL_NEXT.search(after)
        if nm is None or nm.group(3) is None or nm.group(4) is None or int(nm.group(4)) != req_slot:
            return None
        tid = int(nm.group(3))
        info.update({"talk_id": tid, "accepted": True})

    if re.search(rf"talks: talk {tid} (?:(?:\d+ answered by default)|gets default answers)\b", after):
        info["defaulted"] = True
        return FAILED, f"doll inspect talk {tid} had defaulted choice/answer"

    om = re.search(
        rf"talks: talk {tid} of slot {req_slot} [^\n]*? over after [0-9.]+ s: ([^;\n]*); \d+ answers, (\d+) by default",
        after,
    )
    if om:
        outcome = om.group(1).strip()
        n_def = int(om.group(2))
        info["talk_over"] = True
        info["talk_outcome"] = outcome
        if n_def > 0:
            info["defaulted"] = True
            return FAILED, f"doll inspect talk {tid} finished with {n_def} defaulted answer(s)"
        if ", forced:" in outcome or outcome not in _VALID_DOLL_OUTCOMES:
            info["forced"] = ", forced:" in outcome or outcome == "given up"
            return FAILED, f"doll inspect talk {tid} ended abnormally: {outcome}"
    return None


def _wait_doll_log_flush(
    server: Any, bots: Sequence[Any], srv_mark: int, bot_marks: dict[int, int],
    doll: int, doll_info: dict[str, Any], deadline: float, leg_key: str, ev: dict[str, Any],
) -> dict[str, Any] | None:
    flush_end = min(deadline, time.monotonic() + DOLL_LOG_FLUSH_WAIT_S)
    while True:
        if err := _alive_err(server, bots, f"flushing {leg_key} doll inspect log", ev):
            return err
        srv_new = server.read_log()[srv_mark:]
        bot_news = {b.slot: b.read_log()[bot_marks[b.slot]:] for b in bots}
        if err := _check_bot_faults(bot_news, ev):
            return err
        if err := _check_travel_errors(srv_new, bot_news, leg_key, ev):
            return err
        if chk := _check_doll_inspect(srv_new, bots[0].slot, doll, doll_info):
            return _res(FAILED if chk[0] == "retry" else chk[0], chk[1], ev)
        if doll_info.get("accepted") and doll_info.get("talk_over"):
            return None
        if time.monotonic() >= flush_end:
            return _res(
                FAILED,
                f"{leg_key}: travel Go seen without accepted/completed doll inspect for param {doll_info['param']}",
                ev,
            )
        time.sleep(POLL_S)


def _wait_go(
    server: Any, bots: Sequence[Any], cmd: str, deadline: float, ev: dict[str, Any],
    leg_key: str, doll: int | None, doll_info: dict[str, Any],
) -> tuple[dict[str, Any] | None, tuple[int, int] | None, int, dict[int, int]]:
    srv_mark = 0
    bot_marks: dict[int, int] = {}
    for attempt in range(DOLL_BUSY_RETRIES + 1):
        srv_mark = len(server.read_log())
        bot_marks = {b.slot: len(b.read_log()) for b in bots}
        if doll is not None:
            doll_info.clear()
            doll_info.update({"param": hex(doll & 0xFFFF), "accepted": False, "defaulted": False})
            bots[0].send("presentation on")
        bots[0].send(cmd)

        retry_busy = False
        talk_over_at: float | None = None
        while True:
            if err := _alive_err(server, bots, f"waiting for {leg_key} travel Go", ev):
                return err, None, srv_mark, bot_marks
            srv_new = server.read_log()[srv_mark:]
            bot_news = {b.slot: b.read_log()[bot_marks[b.slot]:] for b in bots}
            if err := _check_bot_faults(bot_news, ev):
                return err, None, srv_mark, bot_marks
            if doll is not None:
                chk = _check_doll_inspect(srv_new, bots[0].slot, doll, doll_info)
                if chk is not None:
                    if chk[0] == "retry" and attempt < DOLL_BUSY_RETRIES and time.monotonic() < deadline:
                        retry_busy = True
                        break
                    return _res(FAILED if chk[0] == "retry" else chk[0], chk[1], ev), None, srv_mark, bot_marks
                if doll_info.get("talk_over") and talk_over_at is None:
                    talk_over_at = time.monotonic()
            if err := _check_travel_errors(srv_new, bot_news, leg_key, ev):
                return err, None, srv_mark, bot_marks

            gos = {b.slot: [(int(m.group(1)), int(m.group(2))) for m in _RE_GO.finditer(bot_news[b.slot])] for b in bots}
            if all(gos.values()):
                picks = {slot: pairs[-1] for slot, pairs in gos.items()}
                unique = set(picks.values())
                if len(unique) != 1:
                    return _res(FAILED, f"{leg_key}: bots disagreed on Go (move, stage): {picks}", ev), None, srv_mark, bot_marks
                if doll is not None:
                    if err := _wait_doll_log_flush(server, bots, srv_mark, bot_marks, doll, doll_info, deadline, leg_key, ev):
                        return err, None, srv_mark, bot_marks
                return None, next(iter(unique)), srv_mark, bot_marks

            req_log = bot_news[bots[0].slot]
            if (
                talk_over_at is not None
                and "travel notice for move" not in req_log
                and "travel begin for move" not in req_log
                and "travel go for move" not in req_log
                and time.monotonic() >= talk_over_at + DOLL_POST_TALK_GRACE_S
            ):
                return (
                    _res(NOT_REACHABLE, "doll conversation ended without travel; check landing space and story prerequisites", ev),
                    None, srv_mark, bot_marks,
                )
            if time.monotonic() >= deadline:
                return _res(FAILED, f"{leg_key}: timed out waiting for all bots to receive travel Go", ev), None, srv_mark, bot_marks
            time.sleep(POLL_S)

        if retry_busy:
            if err := _sleep(1.0, deadline, server, bots, "retrying doll inspect after opening talk", ev):
                return err, None, srv_mark, bot_marks
    return _res(FAILED, f"{leg_key}: exhausted doll inspect retries", ev), None, srv_mark, bot_marks


def _wait_arrival_xyz(
    server: Any, bots: Sequence[Any], srv_mark: int, bot_marks: dict[int, int],
    move_id: int, stage: int, deadline: float, leg_key: str, ev: dict[str, Any],
) -> tuple[dict[str, Any] | None, tuple[tuple[float, float, float], str] | None]:
    while True:
        if err := _alive_err(server, bots, f"reading {leg_key} arrival xyz", ev):
            return err, None
        srv_new = server.read_log()[srv_mark:]
        bot_news = {b.slot: b.read_log()[bot_marks[b.slot]:] for b in bots}
        if err := _check_bot_faults(bot_news, ev):
            return err, None
        if err := _check_travel_errors(srv_new, bot_news, leg_key, ev, move_id=move_id):
            return err, None
        try:
            xyz_pair = _arrival_xyz(server, srv_new, move_id, stage)
        except (SlotMixupError, Failure) as exc:
            return _res(FAILED, f"{leg_key}: invalid server pos while reading arrival xyz: {exc}", ev), None
        if xyz_pair is not None:
            return None, xyz_pair
        if time.monotonic() >= deadline:
            return _res(FAILED, f"{leg_key}: timed out reading arrival xyz for move {move_id} stage {stage}", ev), None
        time.sleep(POLL_S)


def _wait_landing(
    server: Any, bots: Sequence[Any], srv_mark: int, bot_marks: dict[int, int],
    move_id: int, stage: int, xyz: tuple[float, float, float],
    deadline: float, t0: float, leg_key: str, leg_ev: dict[str, Any], ev: dict[str, Any],
) -> dict[str, Any] | None:
    x, y, z = xyz
    land_srv_mark = len(server.read_log())
    for b in bots:
        b.send(f"land {move_id} {x:.1f} {y:.1f} {z:.1f}")

    while True:
        if err := _alive_err(server, bots, f"waiting for {leg_key} landing", ev):
            return err
        srv_log = server.read_log()
        srv_all_new = srv_log[srv_mark:]
        srv_post_land = srv_log[land_srv_mark:]
        bot_news = {b.slot: b.read_log()[bot_marks[b.slot]:] for b in bots}
        if err := _check_bot_faults(bot_news, ev):
            return err
        if err := _check_travel_errors(srv_all_new, bot_news, leg_key, ev, allow_not_reach=False, move_id=move_id):
            return err
        am = re.search(rf"server travel {move_id}: arrived in stage (\d+)\b", srv_all_new)
        if am and int(am.group(1)) != stage:
            return _res(FAILED, f"{leg_key}: server arrived in stage {am.group(1)} != expected {stage}", ev)

        landed = [
            b.slot for b in bots
            if re.search(rf"server travel {move_id}: [^\n]+ \(slot {b.slot}\) stands in the new area", srv_post_land)
        ]
        trip_over = f"server travel {move_id}: over: nobody is on the way any more" in srv_post_land
        up, cur_area = _status(server)
        if len(landed) == len(bots) and trip_over and up and cur_area == stage:
            leg_ev.update({
                "landed_slots": landed,
                "trip_over": True,
                "server_area": cur_area,
                "elapsed_s": round(time.monotonic() - t0, 2),
            })
            return None
        if time.monotonic() >= deadline:
            leg_ev.update({"landed_slots": landed, "trip_over": trip_over, "server_area": cur_area})
            return _res(FAILED, f"{leg_key}: timed out waiting for all slots to land on move {move_id} stage {stage}", ev)
        time.sleep(POLL_S)


def _run_leg(
    server: Any, bots: Sequence[Any], cmd: str, expected_stage: int | None, prev_move_id: int | None,
    deadline: float, ev: dict[str, Any], leg_key: str, doll: int | None = None,
) -> tuple[dict[str, Any] | None, int | None, int | None]:
    t0 = time.monotonic()
    leg_ev: dict[str, Any] = {"cmd": cmd, "expected_stage": expected_stage}
    ev[leg_key] = leg_ev
    doll_info: dict[str, Any] = {}
    if doll is not None:
        ev["doll_inspect"] = doll_info

    err, go_pair, srv_mark, bot_marks = _wait_go(server, bots, cmd, deadline, ev, leg_key, doll, doll_info)
    if err is not None or go_pair is None:
        return err, None, None

    move_id, stage = go_pair
    leg_ev.update({"move_id": move_id, "stage": stage})
    if move_id <= 0:
        return _res(FAILED, f"{leg_key}: invalid travel move id {move_id} (expected > 0)", ev), None, None
    if prev_move_id is not None and move_id <= prev_move_id:
        return _res(FAILED, f"{leg_key}: stale travel move id {move_id} <= prior leg {prev_move_id}", ev), None, None
    if expected_stage is not None and stage != expected_stage:
        return _res(FAILED, f"{leg_key}: arrived stage {stage} != expected {expected_stage}", ev), None, None

    err, xyz_pair = _wait_arrival_xyz(server, bots, srv_mark, bot_marks, move_id, stage, deadline, leg_key, ev)
    if err is not None or xyz_pair is None:
        return err, None, None

    xyz, xyz_src = xyz_pair
    leg_ev.update({"xyz": [round(xyz[0], 1), round(xyz[1], 1), round(xyz[2], 1)], "xyz_source": xyz_src})
    err = _wait_landing(server, bots, srv_mark, bot_marks, move_id, stage, xyz, deadline, t0, leg_key, leg_ev, ev)
    if err is not None:
        return err, None, None
    return None, move_id, stage


def run_trip(server: Any, bots: Sequence[Any], case: dict[str, Any]) -> dict[str, Any]:
    """Run a round-trip bot travel case and return {status, reason, evidence}."""
    t0 = time.monotonic()
    ev: dict[str, Any] = {}
    if not isinstance(case, dict) or case.get("kind") != "trip":
        return _res(TOOL_FAULT, f"invalid trip case: {case!r}", ev)
    if not bots or any(not _is_int(getattr(b, "slot", None)) or not 0 <= b.slot < MAX_OPT_IN_PLAYERS for b in bots):
        return _res(TOOL_FAULT, "bots must be a non-empty sequence with valid integer slots", ev)
    slots = [b.slot for b in bots]
    # The experimental fourth visitor occupies the server body's slot.
    if 0 in slots and len(slots) != MAX_OPT_IN_PLAYERS:
        return _res(TOOL_FAULT, f"unexpected slot zero in travel group: {slots}", ev)
    if len(set(slots)) != len(slots):
        return _res(TOOL_FAULT, f"duplicate bot slots: {slots}", ev)

    from bot_cases import _parse_trip_case
    try:
        area, settle_s, target, doll = _parse_trip_case(case)
        if settle_s is None:
            settle_s = 10.0
        leg_s = case.get("leg_timeout_s", DEFAULT_LEG_TIMEOUT_S)
    except Failure as exc:
        return _res(TOOL_FAULT, str(exc), ev)

    mode = "doll" if doll is not None else ("travel" if target is not None else "dream")
    ev.update({"mode": mode, "requested_area": area, "doll": doll, "target": target, "slots": slots})
    deadline = t0 + float(settle_s) + 2.0 * float(leg_s) + OPENING_TALK_WAIT_S
    try:
        if err := _sleep(float(settle_s), deadline, server, bots, "during settle", ev):
            return err
        if err := _wait_opening_talks(server, bots, deadline, ev):
            return err
        up, origin = _status(server)
        ev["origin"] = origin
        if not up or not 1 <= origin <= 5:
            return _res(FAILED, f"server not ready before trip (stage_up={up}, area={origin})", ev)
        if area and origin != area:
            return _res(NOT_REACHABLE, f"area mismatch: expected {area}, server is in {origin}", ev)
        if target is not None and target == origin:
            return _res(NOT_REACHABLE, f"server is already in target area {target}", ev)

        out_cmd = f"doll {doll}" if doll is not None else (f"travel {target}" if target is not None else "dream 1")
        out_stage = target if target is not None else DREAM_STAGE
        err, out_id, arrived = _run_leg(
            server, bots, out_cmd, out_stage, None, min(deadline, time.monotonic() + float(leg_s)), ev, "outbound", doll=doll
        )
        if err is not None:
            return err
        home_cmd = "dream leave" if arrived == DREAM_STAGE else f"travel {origin}"
        err, home_id, returned = _run_leg(
            server, bots, home_cmd, origin, out_id, min(deadline, time.monotonic() + float(leg_s)), ev, "home"
        )
        if err is not None:
            return err
        ev["elapsed_s"] = round(time.monotonic() - t0, 2)
        return _res(OBSERVED, f"round-trip {mode} completed: {origin} -> {arrived} (move {out_id}) -> {returned} (move {home_id})", ev)
    except Exception as exc:
        ev["elapsed_s"] = round(time.monotonic() - t0, 2)
        return _res(TOOL_FAULT, f"trip runner error: {exc}", ev)
