# SPDX-License-Identifier: GPL-3.0-or-later
"""Real-client (without picture) fallback for bot_request.py unique-request activation.

Reads the JSON request case from COOP_TEST_REQUEST (same `kind: "request"` schema validated by
bot_cases._parse_request_case), stages prerequisites via native quest.start, targets the bound
resident, talks via real controller input (handling info cards and choices safely), and requires
a fresh offer + live actor, exact matching clean talk with zero defaults, observed 2 -> 3 request
transition, and console confirmation after.
"""
from __future__ import annotations

import json
import os
import re
import sys
import time
from typing import Any, Callable

_HERE = os.path.dirname(os.path.abspath(__file__))
_ROOT = os.path.dirname(_HERE)
for _p in (_ROOT, _HERE):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import bot_cases  # noqa: E402
import bot_request  # noqa: E402
import common  # noqa: E402
from companion import BridgeError, Failure  # noqa: E402
from quests.errors import ActError, GameGone, SetupError  # noqa: E402
from quests.port import CoopPort  # noqa: E402

ENV_CASE = "COOP_TEST_REQUEST"
_B_CLOSE_SCREENS = frozenset({
    "dex", "tips", "requests", "photo", "bag", "main_menu",
    "settings", "challenges", "shop", "pc_top", "pc_items", "dlc",
})
_CHOICE_REVEAL_S = 0.5
_CHOICE_RETRY_S = 2.0
_TALK_RETRY_S = 2.0
_POST_CLOSE_S = 10.0

_RE_SRV_CHOICES = re.compile(
    r"talks: talk (\d+) choices (\d+): (\d+) entries \[(.*)\], cancel index (\d+)"
)
_RE_SRV_ANSWER = re.compile(
    r"talks: talk (\d+) (\d+) answered after [0-9.]+ s: (entry (\d+)|advance)"
)
_RE_CLI_CHOICES = re.compile(
    r"talk: talk (\d+) choices (\d+) shown \((\d+) entries, cancel index (\d+)\)"
)
_RE_CLI_PICKED = re.compile(
    r"talk: talk (\d+) choices (\d+): picked text 0x([0-9a-fA-F]+) index (-?\d+)"
)
_RE_CHOICE_ENTRY = re.compile(r'0x([0-9a-fA-F]+)\s+"([^"]*)"')


def _load_case(
    case: dict[str, Any] | None = None,
) -> tuple[dict[str, Any], tuple[int, int, list[int], list[int], float, float, float, float]]:
    if case is None:
        raw = os.environ.get(ENV_CASE, "").strip()
        if not raw:
            raise Failure(f"{ENV_CASE} is not set")
        try:
            case = json.loads(raw)
        except json.JSONDecodeError as exc:
            raise Failure(f"{ENV_CASE} is not valid JSON: {exc}") from None
        if not isinstance(case, dict) or case.get("kind") != "request":
            raise Failure(f"{ENV_CASE} must be a JSON object with kind='request'")
    elif not isinstance(case, dict) or case.get("kind") != "request":
        raise Failure("request case must be a JSON object with kind='request'")
    return case, bot_cases._parse_request_case(case)


def _alive_err(server: Any, player: Any, where: str, ev: dict[str, Any]) -> dict[str, Any] | None:
    if hasattr(server, "alive") and not server.alive():
        return bot_cases._result(bot_cases.FAILED, f"server exited unexpectedly {where}", ev)
    if hasattr(player, "running") and not player.running():
        return bot_cases._result(bot_cases.FAILED, f"client exited unexpectedly {where}", ev)
    return None


def _active_talks(server: Any) -> list[int]:
    log = server.read_log()
    started = {int(m.group(1)) for m in bot_request._RE_ANY_START.finditer(log)}
    ended = {int(m.group(1)) for m in bot_request._RE_TALK_OVER.finditer(log)}
    return sorted(started - ended)


def _record_screen(ui: dict[str, Any], ev: dict[str, Any]) -> tuple[str, int]:
    kind = str(ui.get("kind", "none"))
    cls = int(ui.get("cls", 0)) if bot_cases.is_int(ui.get("cls")) else 0
    if kind != "none":
        tag = f"{kind}:{cls}" if kind == "other" else kind
        if tag not in ev["screens_seen"]:
            ev["screens_seen"].append(tag)
    return kind, cls


def _press_for_screen(
    port: CoopPort,
    kind: str,
    cls: int,
    card_state: dict[str, Any],
    *,
    allow_talk_advance: bool = True,
) -> bool:
    """Close info cards and advance non-choice talk windows with real controller input."""
    if kind == "none":
        card_state["key"] = None
        card_state["count"] = 0
        return False
    if kind == "talk":
        card_state["key"] = None
        card_state["count"] = 0
        if not allow_talk_advance:
            return False
        port.press("A", 6)
        return True
    key = (kind, cls)
    if card_state.get("key") == key:
        card_state["count"] += 1
    else:
        card_state["key"] = key
        card_state["count"] = 1
    if kind in _B_CLOSE_SCREENS:
        port.press("B", 6)
    else:
        # Info cards under "other" may close on A or B; try A twice, then alternate B/A.
        btn = "A" if card_state["count"] <= 2 or (card_state["count"] % 2 == 0) else "B"
        port.press(btn, 6)
    return True


def _settle_until_idle(
    server: Any,
    port: CoopPort,
    ev: dict[str, Any],
    *,
    min_wait_s: float,
    quiet_s: float,
    deadline: float,
    where: str,
    sleep: Any = time.sleep,
) -> dict[str, Any] | None:
    """Drive real controller input until no talk is active on server and no screen is open on client."""
    player = port.me
    t0 = time.monotonic()
    busy_at = t0
    card_state: dict[str, Any] = {"key": None, "count": 0}
    waited_talk = False
    while True:
        if err := _alive_err(server, player, where, ev):
            return err
        active = _active_talks(server)
        ui = player.call("ui.screen")
        kind, cls = _record_screen(ui, ev)
        if active:
            waited_talk = True
            busy_at = time.monotonic()
        if kind != "none":
            busy_at = time.monotonic()
            _press_for_screen(port, kind, cls, card_state, allow_talk_advance=True)
            sleep(0.5)
            continue
        now = time.monotonic()
        if not active and (now - t0) >= min_wait_s and (now - busy_at) >= quiet_s:
            if waited_talk:
                ev["prior_talk_waited"] = True
            return bot_request._wait_talks_idle(server, None, deadline, ev)
        if now >= deadline:
            if active:
                return bot_cases._result(
                    bot_cases.FAILED,
                    f"prior talk(s) {active} did not finish before deadline {where}",
                    ev,
                )
            return bot_cases._result(
                bot_cases.FAILED,
                f"screen {kind!r} stayed open before deadline {where}",
                ev,
            )
        sleep(bot_request.POLL_S)


def _find_live_actor(server: Any, resident: int, actor_hex: str) -> dict[str, Any] | None:
    try:
        want_actor = int(actor_hex, 16)
    except (TypeError, ValueError):
        return None
    if want_actor <= 0:
        return None
    npcs = server.call("npcs").get("npcs", [])
    for npc in npcs:
        if (
            isinstance(npc, dict)
            and npc.get("chara") == resident
            and npc.get("actor_id") == want_actor
        ):
            return npc
    return None


def _collect_choices(
    talk_id: int,
    srv_new: str,
    cli_new: str,
) -> tuple[list[dict[str, Any]], dict[int, int], set[int], set[int]]:
    """Parse server/client choice prompts and picks for `talk_id`."""
    by_seq: dict[int, dict[str, Any]] = {}
    for m in _RE_SRV_CHOICES.finditer(srv_new):
        if int(m.group(1)) != talk_id:
            continue
        seq = int(m.group(2))
        entries = [
            {"id": int(em.group(1), 16), "text": em.group(2)}
            for em in _RE_CHOICE_ENTRY.finditer(m.group(4))
        ]
        by_seq[seq] = {
            "seq": seq,
            "count": int(m.group(3)),
            "cancel": int(m.group(5)),
            "entries": entries,
            "picked": None,
        }

    cli_shown: dict[int, int] = {}
    for m in _RE_CLI_CHOICES.finditer(cli_new):
        if int(m.group(1)) != talk_id:
            continue
        seq = int(m.group(2))
        cnt = int(m.group(3))
        cli_shown[seq] = cnt
        if seq not in by_seq:
            by_seq[seq] = {
                "seq": seq,
                "count": cnt,
                "cancel": int(m.group(4)),
                "entries": [],
                "picked": None,
            }

    answered: set[int] = set()
    for m in _RE_CLI_PICKED.finditer(cli_new):
        if int(m.group(1)) != talk_id:
            continue
        seq = int(m.group(2))
        idx = int(m.group(4))
        answered.add(seq)
        if seq in by_seq:
            by_seq[seq]["picked"] = idx

    for m in _RE_SRV_ANSWER.finditer(srv_new):
        if int(m.group(1)) != talk_id:
            continue
        seq = int(m.group(2))
        if m.group(4) is not None:
            answered.add(seq)
            if seq in by_seq:
                by_seq[seq]["picked"] = int(m.group(4))

    srv_pending = {seq for seq in by_seq if seq not in answered}
    return [by_seq[s] for s in sorted(by_seq)], cli_shown, answered, srv_pending


def validate_choices(
    talk_id: int,
    parsed_choices: list[dict[str, Any]],
    configured_choices: list[int],
    *,
    srv_log: str | None = None,
) -> tuple[list[int], str | None]:
    """Validate observed choice picks against configured (and implicit 0) choices."""
    srv_picks: dict[int, int] | None = None
    if srv_log is not None:
        srv_picks = {}
        for m in _RE_SRV_ANSWER.finditer(srv_log):
            if int(m.group(1)) == talk_id and m.group(4) is not None:
                srv_picks[int(m.group(2))] = int(m.group(4))
        missing = set(srv_picks) - {c["seq"] for c in parsed_choices}
        if missing:
            return [], f"talk {talk_id} missing choice prompts for server answers {sorted(missing)}"

    actual: list[int] = []
    for entry in parsed_choices:
        seq = entry.get("seq")
        picked = srv_picks.get(seq) if srv_picks is not None else entry.get("picked")
        count = entry.get("count", 0)
        if (
            not bot_cases.is_int(picked)
            or picked < 0
            or (bot_cases.is_int(count) and count > 0 and picked >= count)
        ):
            return actual, (
                f"talk {talk_id} choices {seq} has unconfirmed or invalid server pick {picked!r}"
            )
        actual.append(int(picked))

    if len(configured_choices) > len(actual):
        unused = configured_choices[len(actual):]
        return actual, (
            f"unused dialogue choice(s) for talk {talk_id}: {unused} "
            f"(configured {configured_choices}, observed {actual})"
        )

    for idx, got in enumerate(actual):
        want = configured_choices[idx] if idx < len(configured_choices) else 0
        if got != want:
            return actual, (
                f"dialogue choice {idx + 1} mismatch for talk {talk_id}: "
                f"expected {want}, observed {got} "
                f"(configured {configured_choices}, observed {actual})"
            )

    return actual, None


def _choice_prompt_payload(
    talk_id: int,
    seq: int,
    resident: int,
    n_entries: int,
    parsed_choices: list[dict[str, Any]],
    *,
    req_id: int | None = None,
) -> dict[str, Any]:
    """Build a JSON-safe prompt payload with options/labels from parsed_choices."""
    info = next((c for c in parsed_choices if c.get("seq") == seq), None)
    raw_entries = info.get("entries", []) if isinstance(info, dict) else []
    options: list[dict[str, Any]] = []
    for i in range(n_entries):
        opt: dict[str, Any] = {"index": i, "label": ""}
        if i < len(raw_entries) and isinstance(raw_entries[i], dict):
            if "text" in raw_entries[i]:
                opt["label"] = str(raw_entries[i]["text"])
            if "id" in raw_entries[i]:
                opt["id"] = raw_entries[i]["id"]
        options.append(opt)
    payload: dict[str, Any] = {
        "talk_id": talk_id,
        "seq": seq,
        "resident": resident,
        "count": n_entries,
        "cancel": info.get("cancel") if isinstance(info, dict) else None,
        "options": options,
    }
    if req_id is not None:
        payload["request"] = req_id
    return payload


def prepare_target(port: CoopPort, resident: int, expected: int | None = None) -> int:
    """Keep a correct selection, including one made by approach-npc."""
    actor = port.resident_actor(resident, expected)
    if port.follow_target is not None:
        if port.follow_target != (resident, actor):
            raise SetupError("dialogue target differs from followed actor, use follow-npc off first")
        port.track_resident(required=True)
    elif not port.targeting(resident, actor):
        port.bring(resident)
        wait_for_target(port, resident, actor)
    return actor


def wait_for_target(port: CoopPort, resident: int, expected: int | None = None) -> None:
    """Confirm the client selected this actor before sending any dialogue input."""
    actor = port.resident_actor(resident, expected)
    for attempt in range(2):
        if attempt:
            # Repeat placement only. No A press has been sent yet.
            port.resident_actor(resident, actor)
            port.bring(resident)
        for _ in range(16):
            if port.targeting(resident, actor):
                return
            port.sleep(0.25)
    raise SetupError(f"client did not select actor {actor} for resident {resident}")


def drive_talk(
    server: Any,
    port: CoopPort,
    *,
    slot: int,
    resident: int,
    expected_actor: int,
    choices: list[int],
    talk_s: float,
    ev: dict[str, Any],
    req_id: int | None = None,
    strict_choices: bool = False,
    choice_picker: Callable[[dict[str, Any]], int] | None = None,
    sleep: Any = time.sleep,
) -> dict[str, Any] | None:
    """Drive a real-client conversation with explicit/implicit choice selection and server proof."""
    player = port.me
    ev.setdefault("screens_seen", [])
    ev.setdefault("choices", [])
    ev.setdefault("picked_choices", [])
    ev["configured_choices"] = list(choices)

    srv_mark = len(server.read_log())
    cli_mark = len(player.read_log())

    def start_talk() -> None:
        if not port.targeting(resident, expected_actor):
            raise SetupError(f"lost selection of actor {expected_actor} for resident {resident}")
        port.press("A", 6)

    start_talk()
    first_a_at = time.monotonic()
    retried_a = False

    talk_start = 0
    talk_id: int | None = None
    over_at: float | None = None
    choice_cursor = 0
    expected_choices = list(choices)
    acted_choices: dict[int, float] = {}
    card_state: dict[str, Any] = {"key": None, "count": 0}
    talk_deadline = time.monotonic() + talk_s
    where = "during request talk" if req_id is not None else "during talk"

    while True:
        if err := _alive_err(server, player, where, ev):
            return err
        srv_new = server.read_log()[srv_mark:]
        cli_new = player.read_log()[cli_mark:]

        for rm in bot_request._RE_TALK_REFUSE.finditer(srv_new):
            if int(rm.group(2)) == slot and int(rm.group(3)) == resident:
                return bot_cases._result(
                    bot_cases.FAILED,
                    f"talk refused for slot {slot} resident {resident}: {rm.group(4).strip()}",
                    ev,
                )

        if talk_id is None:
            for tm in bot_request._RE_TALK_START.finditer(srv_new):
                if int(tm.group(2)) == slot and int(tm.group(3)) != resident:
                    return bot_cases._result(
                        bot_cases.FAILED,
                        f"slot {slot} started talking to resident {tm.group(3)}, expected {resident}",
                        ev,
                    )
                if int(tm.group(2)) == slot and int(tm.group(3)) == resident:
                    talk_id = int(tm.group(1))
                    talk_start = tm.start()
                    ev.update({
                        "talk_id": talk_id,
                        "event": int(tm.group(4)),
                        "scene": int(tm.group(5)),
                    })
                    break

        parsed_choices: list[dict[str, Any]] = []
        cli_shown: dict[int, int] = {}
        answered: set[int] = set()
        srv_pending: set[int] = set()
        if talk_id is not None:
            parsed_choices, cli_shown, answered, srv_pending = _collect_choices(talk_id, srv_new, cli_new)
            ev["choices"] = parsed_choices
            ev["picked_choices"] = [c["picked"] for c in parsed_choices if bot_cases.is_int(c.get("picked"))]

            if any(int(m.group(1)) == talk_id for m in bot_request._RE_TALK_DEF.finditer(srv_new)):
                return bot_cases._result(bot_cases.FAILED, f"talk {talk_id} answered by default", ev)

            if over_at is None:
                for om in bot_request._RE_TALK_OVER.finditer(srv_new):
                    if (
                        om.start() > talk_start
                        and int(om.group(1)) == talk_id
                        and int(om.group(2)) == slot
                        and int(om.group(3)) == resident
                    ):
                        how = om.group(4).strip()
                        ans = int(om.group(5))
                        defs = int(om.group(6))
                        ev.update({"talk_end": how, "answers": ans, "by_default": defs})
                        if how != "done" or defs != 0 or not ans:
                            return bot_cases._result(
                                bot_cases.FAILED,
                                f"talk {talk_id} ended uncleanly ({how}; {defs} defaulted)",
                                ev,
                            )
                        over_at = time.monotonic()
                        break

            if req_id is None:
                if over_at is not None:
                    break
            else:
                activated = any(
                    int(m.group(1)) == req_id and int(m.group(2)) == 2 and int(m.group(3)) == 3
                    for m in bot_request._RE_REQ_CHG.finditer(srv_new, talk_start)
                )
                if over_at is not None and activated:
                    break
                if over_at is not None and time.monotonic() >= over_at + bot_request.POST_TALK_S:
                    return bot_cases._result(
                        bot_cases.FAILED,
                        f"talk {talk_id} (event {ev['event']}) ended cleanly without activating "
                        f"unique request {req_id} (2 -> 3)",
                        ev,
                    )

        if time.monotonic() >= talk_deadline:
            timeout_msg = (
                f"timed out waiting for clean talk and unique request {req_id} activation"
                if req_id is not None
                else f"timed out waiting for clean server talk for slot {slot} creature {resident}"
            )
            return bot_cases._result(bot_cases.FAILED, timeout_msg, ev)

        ui = player.call("ui.screen")
        kind, cls = _record_screen(ui, ev)

        open_choices = [seq for seq in sorted(cli_shown) if seq not in answered]
        if talk_id is not None and open_choices:
            seq = open_choices[0]
            n_entries = cli_shown[seq]
            now = time.monotonic()
            if seq not in acted_choices:
                sleep(_CHOICE_REVEAL_S)
                if choice_cursor < len(choices):
                    pick = choices[choice_cursor]
                    choice_cursor += 1
                    pick_source = "configured"
                elif choice_picker is not None:
                    if n_entries <= 0:
                        return bot_cases._result(
                            bot_cases.FAILED,
                            f"talk {talk_id} choices {seq} has no selectable entries ({n_entries})",
                            ev,
                        )
                    prompt = _choice_prompt_payload(
                        talk_id, seq, resident, n_entries, parsed_choices, req_id=req_id
                    )
                    try:
                        pick = choice_picker(prompt)
                    except (EOFError, ValueError) as exc:
                        return bot_cases._result(bot_cases.FAILED, str(exc), ev)
                    if err := _alive_err(server, player, where, ev):
                        return err
                    pick_source = "interactive"
                else:
                    pick = 0
                    pick_source = "configured"
                if not bot_cases.is_int(pick) or pick < 0 or pick >= n_entries:
                    return bot_cases._result(
                        bot_cases.FAILED,
                        f"{pick_source} choice index {pick} out of range for talk {talk_id} "
                        f"choices {seq} ({n_entries} entries)",
                        ev,
                    )
                if pick_source == "interactive":
                    expected_choices.append(int(pick))
                for _ in range(pick):
                    port.press("DOWN", 4)
                    sleep(0.25)
                port.press("A", 6)
                acted_choices[seq] = time.monotonic()
            elif now - acted_choices[seq] >= _CHOICE_RETRY_S:
                port.press("A", 6)
                acted_choices[seq] = now
            sleep(bot_request.POLL_S)
            continue

        if kind != "none":
            # If the server already sent choices that are not yet shown on the client, wait instead of blind A.
            waiting_for_choice_ui = talk_id is not None and kind == "talk" and bool(srv_pending)
            if _press_for_screen(port, kind, cls, card_state, allow_talk_advance=not waiting_for_choice_ui):
                sleep(0.45)
            else:
                sleep(bot_request.POLL_S)
            continue

        if talk_id is None and not retried_a and (time.monotonic() - first_a_at) >= _TALK_RETRY_S:
            start_talk()
            retried_a = True
        sleep(bot_request.POLL_S)

    assert talk_id is not None
    srv_final = server.read_log()[srv_mark:]
    cli_final = player.read_log()[cli_mark:]
    parsed_choices, _, _, _ = _collect_choices(talk_id, srv_final, cli_final)
    ev["choices"] = parsed_choices
    if strict_choices:
        picked, err_reason = validate_choices(
            talk_id, parsed_choices, expected_choices, srv_log=srv_final
        )
        ev["picked_choices"] = picked
        if err_reason is not None:
            return bot_cases._result(bot_cases.FAILED, err_reason, ev)
    else:
        ev["picked_choices"] = [
            int(c["picked"]) for c in parsed_choices if bot_cases.is_int(c.get("picked"))
        ]
    return None


def _capture_after(server: Any, req_id: int, open_quests: list[int], ev: dict[str, Any]) -> None:
    if not (hasattr(server, "alive") and server.alive()):
        return
    try:
        after, begun_after = bot_request._query_requests(server, req_id)
        ev["request_after"] = after
        ev["open_quests_after"] = begun_after
    except (BridgeError, Failure, OSError):
        pass
    for qid in open_quests:
        key = str(qid)
        if key in ev["quests"]:
            try:
                ev["quests"][key]["after"] = bot_cases._read_quest_get(server, qid, "after talk")["state"]
            except (BridgeError, Failure, OSError):
                pass


def _run_request(
    run: Any,
    case: dict[str, Any] | None = None,
    *,
    player_port: CoopPort | None = None,
    strict_choices: bool = False,
    choice_picker: Callable[[dict[str, Any]], int] | None = None,
    sleep: Any = time.sleep,
) -> dict[str, Any]:
    ev: dict[str, Any] = {
        "slot": None,
        "area": None,
        "request": None,
        "requested_area": None,
        "open_quests": [],
        "configured_choices": [],
        "picked_choices": [],
        "quests": {},
        "resident": None,
        "actor": None,
        "talk_id": None,
        "event": None,
        "scene": None,
        "choices": [],
        "screens_seen": [],
        "request_before": None,
        "offer_at_talk": None,
        "request_after": None,
        "open_quests_before": [],
        "open_quests_after": [],
    }
    req_id: int | None = None
    open_quests: list[int] = []
    server = run.server
    port: CoopPort | None = None

    try:
        if len(run.players) != 1:
            return bot_cases._result(bot_cases.TOOL_FAULT, "request_talk requires one joined client", ev)
        _, parsed = _load_case(case)
        req_id, area, open_quests, choices, settle_s, story_s, offer_s, talk_s = parsed
        ev.update({
            "request": req_id,
            "requested_area": area,
            "open_quests": list(open_quests),
            "configured_choices": list(choices),
        })

        port = player_port or CoopPort(run, sleep=sleep)
        player = port.me
        if err := _alive_err(server, player, "before start", ev):
            return err
        slot = common.slot_of(player)
        if not bot_cases.is_int(slot) or slot < 1:
            return bot_cases._result(bot_cases.TOOL_FAULT, f"invalid client slot: {slot!r}", ev)
        ev["slot"] = slot
        port.mark()

        if settle_s > 0.0:
            if err := _settle_until_idle(
                server,
                port,
                ev,
                min_wait_s=settle_s,
                quiet_s=min(3.0, settle_s),
                deadline=time.monotonic() + max(90.0, settle_s + 30.0),
                where="during initial settle",
                sleep=sleep,
            ):
                return err
        else:
            if err := _settle_until_idle(
                server,
                port,
                ev,
                min_wait_s=0.0,
                quiet_s=0.5,
                deadline=time.monotonic() + 30.0,
                where="clearing open screens at start",
                sleep=sleep,
            ):
                return err

        st = server.call("status")
        if not isinstance(st, dict) or not isinstance(st.get("stage_up"), bool) or not bot_cases.is_int(st.get("area")):
            return bot_cases._result(bot_cases.TOOL_FAULT, f"invalid status response: {st!r}", ev)
        ev["area"] = int(st["area"])
        if not st["stage_up"]:
            return bot_cases._result(bot_cases.FAILED, "server stage is not up", ev)
        if area and int(st["area"]) != area:
            return bot_cases._result(
                bot_cases.NOT_REACHABLE,
                f"area mismatch: expected {area}, server is in {st['area']}",
                ev,
            )

        for qid in open_quests:
            record = bot_cases._read_quest_get(server, qid, "before staging")
            s0 = record["state"]
            ev["quests"][str(qid)] = {"before": s0, "started": False}
            if s0 in (3, 4):
                continue
            if s0 == 2 or record["list"] or record["met"]:
                return bot_cases._result(
                    bot_cases.NOT_REACHABLE,
                    f"prerequisite {qid} is already queued",
                    ev,
                )
            if s0 < 2:
                port.start(qid)
                ev["quests"][str(qid)].update({
                    "started": True,
                    "after_start": bot_cases._read_quest_get(server, qid, "after staging")["state"],
                })

        story_deadline = time.monotonic() + story_s
        if err := _settle_until_idle(
            server,
            port,
            ev,
            min_wait_s=0.0,
            quiet_s=1.5,
            deadline=story_deadline,
            where="after quest staging",
            sleep=sleep,
        ):
            return err

        offer_deadline = time.monotonic() + offer_s
        offer: dict[str, Any] | None = None
        while True:
            if err := _alive_err(server, player, "checking offered request", ev):
                return err
            info, begun = bot_request._query_requests(server, req_id)
            ev["open_quests_before"] = begun
            if info is not None:
                ev["request_before"] = info
                if (
                    info["state"] == 2
                    and info["resident"] is not None
                    and _find_live_actor(server, int(info["resident"]), info["actor"]) is not None
                ):
                    offer = info
                    break
                if info["state"] in (3, 4):
                    return bot_cases._result(
                        bot_cases.NOT_REACHABLE,
                        f"unique request {req_id} already in state {info['state']} before talk",
                        ev,
                    )
            if time.monotonic() >= offer_deadline:
                return bot_cases._result(
                    bot_cases.NOT_REACHABLE,
                    f"unique request {req_id} not offered in state 2 with live bound resident and actor",
                    ev,
                )
            sleep(bot_request.POLL_S)

        if err := _settle_until_idle(
            server,
            port,
            ev,
            min_wait_s=0.0,
            quiet_s=1.0,
            deadline=story_deadline,
            where="before targeting resident",
            sleep=sleep,
        ):
            return err

        resident = int(offer["resident"])
        ev["resident"] = resident
        ev["actor"] = offer["actor"]

        actor = prepare_target(port, resident, int(offer["actor"], 16))
        current, begun = bot_request._query_requests(server, req_id)
        ev.update({"offer_at_talk": current, "open_quests_before": begun})
        if (
            not current
            or current["state"] != 2
            or any(current[k] != offer[k] for k in ("resident", "actor"))
            or _find_live_actor(server, resident, current["actor"]) is None
            or not port.targeting(resident, int(offer["actor"], 16))
        ):
            return bot_cases._result(
                bot_cases.NOT_REACHABLE,
                "offer, bound resident, live actor or selection changed before talk",
                ev,
            )

        if err := drive_talk(
            server,
            port,
            slot=slot,
            resident=resident,
            expected_actor=actor,
            choices=choices,
            talk_s=talk_s,
            ev=ev,
            req_id=req_id,
            strict_choices=strict_choices,
            choice_picker=choice_picker,
            sleep=sleep,
        ):
            return err

        # Let any trailing screen close cleanly after activation.
        if err := _settle_until_idle(
            server, port, ev, min_wait_s=0.0, quiet_s=1.0,
            deadline=time.monotonic() + _POST_CLOSE_S, where="after request activation",
            sleep=sleep,
        ):
            return err

        _capture_after(server, req_id, open_quests, ev)
        after = ev["request_after"]
        if not after or after["state"] != 3:
            return bot_cases._result(
                bot_cases.FAILED,
                f"console check failed: unique request {req_id} state is "
                f"{after['state'] if after else None}, expected 3",
                ev,
            )
        ev["port_alarms"] = port.alarms()
        if ev["port_alarms"]:
            return bot_cases._result(bot_cases.FAILED, "alarms during request activation", ev)
        return bot_cases._result(
            bot_cases.OBSERVED,
            f"unique request {req_id} activated (2 -> 3) via talk {ev['talk_id']} "
            f"(event {ev['event']}) with resident {resident}",
            ev,
        )
    except (Failure, BridgeError, SetupError, ActError, GameGone, OSError) as exc:
        return bot_cases._result(bot_cases.TOOL_FAULT, str(exc), ev)
    finally:
        if req_id is not None and ev["request_after"] is None:
            _capture_after(server, req_id, open_quests, ev)


def run(run_ctx: Any) -> dict[str, Any]:
    t0 = time.time()
    res = _run_request(run_ctx)
    passed = res["status"] == bot_cases.OBSERVED
    item: dict[str, Any] = {
        "result": "passed" if passed else "failed",
        "status": res["status"],
        "seconds": round(time.time() - t0, 1),
        "evidence": res["evidence"],
    }
    if passed:
        item["read"] = res["reason"]
    else:
        item["why"] = res["reason"]
    run_ctx.items["request_talk"] = item
    print("request_talk", item, flush=True)
    return res
