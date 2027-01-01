# SPDX-License-Identifier: GPL-3.0-or-later
"""Server-side bot unique-request activation case runner."""
from __future__ import annotations

import re
import time
from typing import Any

from bot_cases import (OBSERVED, FAILED, NOT_REACHABLE, TOOL_FAULT, _result as _res,
                       _read_quest_get, _sleep_checked, is_int as _is_int, _parse_request_case)

POLL_S, POST_TALK_S = 0.25, 5.0

_RE_UNIQUE = re.compile(r"unique (\d+): state (\d+), progress (\d+), flags 0x([0-9a-fA-F]+); bound actor 0x([0-9a-fA-F]+), chara (\d+|none)\b")
_RE_BEGUN = re.compile(r"quests begun[^\n]*?\):\s*(.*)")
_RE_REQ_CHG = re.compile(r"requests: unique request (\d+) changed: state (\d+) -> (\d+)")
_RE_ANY_START = re.compile(r"talks: talk (\d+) started:")
_RE_TALK_START = re.compile(r"talks: talk (\d+) started: slot (\d+) with creature (\d+), event (\d+), scene (-?\d+)")
_RE_TALK_OVER = re.compile(r"talks: talk (\d+) of slot (\d+) with creature (\d+) over after [0-9.]+ s: ([^;\n]*); (\d+) answers, (\d+) by default")
_RE_TALK_REFUSE = re.compile(r"talks: ask (\d+) from slot (\d+) for creature (\d+) refused: ([^\n]+)")
_RE_TALK_DEF = re.compile(r"talks: talk (\d+) \d+ answered by default\b")
_RE_UNKNOWN = re.compile(r"unknown command '([^']+)'")
_RE_BOT_CHOICE = re.compile(r"choices (\d+): \[([^\]]*)\]; picks (\d+)")
_RE_BOT_ANS = re.compile(r"answer to talk (\d+) seq (\d+): (pick|advance|command-done)\b")


def _alive_err(server: Any, bot: Any, where: str, ev: dict[str, Any]) -> dict[str, Any] | None:
    if hasattr(server, "alive") and not server.alive():
        return _res(FAILED, f"server exited unexpectedly {where}", ev)
    if bot is not None and hasattr(bot, "alive") and not bot.alive():
        return _res(TOOL_FAULT, f"bot exited unexpectedly {where}", ev)
    return None


def _query_requests(server: Any, req_id: int) -> tuple[dict[str, Any] | None, list[str]]:
    found: dict[str, Any] | None = None
    begun: list[str] = []
    for line in server.console("requests", "quests begun"):
        if (m := _RE_UNIQUE.search(line)) and int(m.group(1)) == req_id:
            found = {"state": int(m.group(2)), "progress": int(m.group(3)), "flags": m.group(4),
                     "actor": m.group(5), "resident": None if m.group(6) == "none" else int(m.group(6))}
        if bm := _RE_BEGUN.search(line):
            begun = re.findall(r"\b\d+:\d+f?\b", bm.group(1))
    return found, begun


def _wait_talks_idle(server: Any, bot: Any, deadline: float, ev: dict[str, Any]) -> dict[str, Any] | None:
    waited = False
    while True:
        if err := _alive_err(server, bot, "waiting for prior talk to end", ev):
            return err
        log = server.read_log()
        active = {int(m.group(1)) for m in _RE_ANY_START.finditer(log)} - {int(m.group(1)) for m in _RE_TALK_OVER.finditer(log)}
        if not active:
            ev["prior_talk_waited"] = ev.get("prior_talk_waited", False) or waited
            return None
        waited = True
        if time.monotonic() >= deadline:
            return _res(FAILED, f"prior talk(s) {sorted(active)} did not finish before deadline", ev)
        time.sleep(POLL_S)


def _parse_case(case: Any, slot: Any) -> tuple[int, int, list[int], list[int], float, float, float, float]:
    if not isinstance(case, dict) or case.get("kind") != "request":
        raise ValueError(f"invalid request case: {case!r}")
    if not _is_int(slot) or slot < 1:
        raise ValueError(f"invalid slot: {slot!r}")
    return _parse_request_case(case)


def case_request(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
    ev: dict[str, Any] = {"slot": slot, "quests": {}, "choices": []}
    try:
        req_id, area, open_quests, choices, settle_s, story_s, offer_s, talk_s = _parse_case(case, slot)
        ev.update({"request": req_id, "requested_area": area})
        _sleep_checked(settle_s, server, bot)
        st = server.call("status")
        if not isinstance(st, dict) or not isinstance(st.get("stage_up"), bool) or not _is_int(st.get("area")):
            return _res(TOOL_FAULT, f"invalid status response: {st!r}", ev)
        ev["area"] = int(st["area"])
        if not st["stage_up"]:
            return _res(FAILED, "server stage is not up", ev)
        if area and int(st["area"]) != area:
            return _res(NOT_REACHABLE, f"area mismatch: expected {area}, server is in {st['area']}", ev)

        for qid in open_quests:
            record = _read_quest_get(server, qid, "before staging")
            s0 = record["state"]
            ev["quests"][str(qid)] = {"before": s0, "started": False}
            if s0 in (3, 4):
                continue
            if s0 == 2 or record["list"] or record["met"]:
                return _res(NOT_REACHABLE, f"prerequisite {qid} is already queued", ev)
            if s0 < 2:
                server.call("quest.start", quest=qid, state=3)
                ev["quests"][str(qid)].update({"started": True, "after_start": _read_quest_get(server, qid, "after staging")["state"]})

        setup_mark = len(bot.read_log())
        bot.send("presentation on")
        bot.send("answerdelay 0.35")
        story_deadline = time.monotonic() + story_s
        if err := _wait_talks_idle(server, bot, story_deadline, ev):
            return err

        offer_deadline = time.monotonic() + offer_s
        offer: dict[str, Any] | None = None
        while True:
            if err := _alive_err(server, bot, "checking offered request", ev):
                return err
            info, begun = _query_requests(server, req_id)
            ev["open_quests_before"] = begun
            if info is not None:
                ev["request_before"] = info
                if info["state"] == 2 and info["resident"] is not None:
                    offer = info
                    break
                if info["state"] in (3, 4):
                    return _res(NOT_REACHABLE, f"unique request {req_id} already in state {info['state']} before talk", ev)
            if time.monotonic() >= offer_deadline:
                return _res(NOT_REACHABLE, f"unique request {req_id} not offered in state 2 with bound resident", ev)
            time.sleep(POLL_S)
        if err := _wait_talks_idle(server, bot, story_deadline, ev):
            return err

        current, begun = _query_requests(server, req_id)
        ev.update({"offer_at_talk": current, "open_quests_before": begun})
        if not current or current["state"] != 2 or any(current[k] != offer[k] for k in ("resident", "actor")):
            return _res(NOT_REACHABLE, "offer or bound resident changed before talk", ev)
        resident = int(offer["resident"])
        ev["resident"] = resident
        srv_mark, bot_mark = len(server.read_log()), len(bot.read_log())
        if choices:
            bot.send("choose " + " ".join(str(c) for c in choices))
        bot.send(f"talk {resident}")

        talk_start = 0
        talk_id: int | None = None
        over_at: float | None = None
        activated = False
        talk_deadline = time.monotonic() + talk_s
        while True:
            if err := _alive_err(server, bot, "during request talk", ev):
                return err
            srv_new, bot_log = server.read_log()[srv_mark:], bot.read_log()
            bot_new = bot_log[bot_mark:]
            ev["choices"] = [{"seq": int(m.group(1)), "ids": [int(x) for x in m.group(2).split(",") if x.strip().isdigit()],
                              "pick": int(m.group(3))} for m in _RE_BOT_CHOICE.finditer(bot_new)]
            if um := _RE_UNKNOWN.search(bot_log, setup_mark):
                return _res(TOOL_FAULT, f"bot rejected command '{um.group(1)}'", ev)
            for rm in _RE_TALK_REFUSE.finditer(srv_new):
                if int(rm.group(2)) == slot and int(rm.group(3)) == resident:
                    return _res(FAILED, f"talk refused for slot {slot} resident {resident}: {rm.group(4).strip()}", ev)
            if talk_id is None:
                for tm in _RE_TALK_START.finditer(srv_new):
                    if int(tm.group(2)) == slot and int(tm.group(3)) == resident:
                        talk_id = int(tm.group(1))
                        talk_start = tm.start()
                        ev.update({"talk_id": talk_id, "event": int(tm.group(4)), "scene": int(tm.group(5))})
                        break
            if talk_id is None and choices and any(m.group(3) == "pick" for m in _RE_BOT_ANS.finditer(bot_new)):
                return _res(FAILED, "choice pick consumed by a prior or unrelated talk", ev)
            if talk_id is not None:
                if any(int(m.group(1)) == talk_id for m in _RE_TALK_DEF.finditer(srv_new)):
                    return _res(FAILED, f"talk {talk_id} answered by default", ev)
                if choices and any(m.group(3) == "pick" and int(m.group(1)) != talk_id for m in _RE_BOT_ANS.finditer(bot_new)):
                    return _res(FAILED, f"choice pick consumed by another talk instead of talk {talk_id}", ev)
                if over_at is None:
                    for om in _RE_TALK_OVER.finditer(srv_new):
                        if om.start() > talk_start and int(om.group(1)) == talk_id and int(om.group(2)) == slot and int(om.group(3)) == resident:
                            how, ans, defs = om.group(4).strip(), int(om.group(5)), int(om.group(6))
                            ev.update({"talk_end": how, "answers": ans, "by_default": defs})
                            if how != "done" or defs != 0 or not ans:
                                return _res(FAILED, f"talk {talk_id} ended uncleanly ({how}; {defs} defaulted)", ev)
                            over_at = time.monotonic()
                            break
                activated = any(int(m.group(1)) == req_id and int(m.group(2)) == 2 and int(m.group(3)) == 3
                                for m in _RE_REQ_CHG.finditer(srv_new, talk_start))
                if over_at is not None and activated:
                    break
                if over_at is not None and time.monotonic() >= over_at + POST_TALK_S:
                    return _res(FAILED, f"talk {talk_id} ended cleanly without activating unique request {req_id} (2 -> 3)", ev)
            if time.monotonic() >= talk_deadline:
                return _res(FAILED, f"timed out waiting for clean talk and unique request {req_id} activation", ev)
            time.sleep(POLL_S)

        after, begun_after = _query_requests(server, req_id)
        ev.update({"request_after": after, "open_quests_after": begun_after})
        for qid in open_quests:
            ev["quests"][str(qid)]["after"] = _read_quest_get(server, qid, "after staging")["state"]
        if not after or after["state"] != 3:
            return _res(FAILED, f"console check failed: unique request {req_id} state is {after['state'] if after else None}, expected 3", ev)
        return _res(OBSERVED, f"unique request {req_id} activated (2 -> 3) via talk {talk_id} with resident {resident}", ev)
    except Exception as exc:
        return _res(TOOL_FAULT, str(exc), ev)
