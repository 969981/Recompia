# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for bot_trip.py with scripted log fixtures and mocked clock:
  python -B -m unittest tools/coop-test/test_bot_trip.py
"""
from __future__ import annotations

import json
import os
import sys
import unittest
from typing import Any, Callable
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_trip as bt  # noqa: E402


class FakeClock:
    def __init__(self, start: float = 100.0) -> None:
        self.now = start

    def monotonic(self) -> float:
        return self.now

    def sleep(self, dt: float) -> None:
        self.now += max(0.0, float(dt))


class ScriptedServer:
    def __init__(
        self,
        *,
        area: int = 2,
        stage_up: bool = True,
        log: str = "",
        pos: dict[str, Any] | None = None,
    ) -> None:
        self.status_reply: dict[str, Any] = {"stage_up": stage_up, "area": area}
        self.pos_reply: dict[str, Any] = {} if pos is None else dict(pos)
        self.log = log
        self._alive = True
        self.calls: list[str] = []

    def alive(self) -> bool:
        return self._alive

    def read_log(self) -> str:
        return self.log

    def append(self, line: str) -> None:
        self.log += line + "\n"

    def call(self, method: str, **kwargs: Any) -> Any:
        self.calls.append(method)
        if method == "status":
            return dict(self.status_reply)
        if method == "pos":
            return dict(self.pos_reply)
        raise AssertionError(f"unexpected server.call({method!r}, {kwargs!r})")


class ScriptedBot:
    def __init__(
        self,
        slot: Any,
        *,
        log: str = "",
        on_send: Callable[[ScriptedBot, str], None] | None = None,
    ) -> None:
        self.slot = slot
        self.log = log
        self.cmds: list[str] = []
        self._alive = True
        self._on_send = on_send

    def alive(self) -> bool:
        return self._alive

    def read_log(self) -> str:
        return self.log

    def append(self, line: str) -> None:
        self.log += line + "\n"

    def send(self, cmd: str) -> None:
        self.cmds.append(cmd)
        if self._on_send is not None:
            self._on_send(self, cmd)


def pos_slot0(area: int, x: float, y: float, z: float) -> dict[str, Any]:
    return {
        "stage_up": True,
        "area": area,
        "players": [{"slot": 0, "x": x, "y": y, "z": z}],
    }


class BotTripTests(unittest.TestCase):
    def _run(
        self,
        server: ScriptedServer,
        bots: list[ScriptedBot],
        case: dict[str, Any],
    ) -> dict[str, Any]:
        clock = FakeClock()
        with mock.patch.object(bt.time, "monotonic", side_effect=clock.monotonic), \
             mock.patch.object(bt.time, "sleep", side_effect=clock.sleep):
            res = bt.run_trip(server, bots, case)
        self.assertIn(res["status"], {bt.OBSERVED, bt.FAILED, bt.NOT_REACHABLE, bt.TOOL_FAULT})
        self.assertIsInstance(res["reason"], str)
        self.assertTrue(res["reason"])
        self.assertIsInstance(res["evidence"], dict)
        self.assertTrue(json.dumps(res))
        return res

    def _make_round_trip(
        self,
        *,
        origin: int = 2,
        dest: int = bt.DREAM_STAGE,
        out_move: int = 7,
        home_move: int = 8,
        slots: tuple[int, ...] = (1, 2, 3),
        use_arrival_log: bool = False,
        stale_server_log: str = "",
        stale_bot_log: str = "",
    ) -> tuple[ScriptedServer, list[ScriptedBot]]:
        srv = ScriptedServer(area=origin, log=stale_server_log)
        bots: list[ScriptedBot] = []
        landed: dict[int, set[int]] = {}

        def on_send(bot: ScriptedBot, cmd: str) -> None:
            if cmd in ("dream 1", f"travel {dest}"):
                for b in bots:
                    b.append(f"travel go for move {out_move} (stage {dest})")
                if use_arrival_log:
                    srv.pos_reply = {"stage_up": False, "area": origin, "players": []}
                    srv.append(
                        f"server travel {out_move}: arrival spot, island in stage {dest}: "
                        f"the server's body (12.5, 4.0, -9.25)"
                    )
                else:
                    srv.pos_reply = pos_slot0(dest, 12.5, 4.0, -9.25)
            elif cmd in ("dream leave", f"travel {origin}"):
                for b in bots:
                    b.append(f"travel go for move {home_move} (stage {origin})")
                if use_arrival_log:
                    srv.pos_reply = {"stage_up": False, "area": dest, "players": []}
                    srv.append(
                        f"server travel {home_move}: arrival spot, home in stage {origin}: "
                        f"the server's body (100.0, 2.0, 50.0)"
                    )
                else:
                    srv.pos_reply = pos_slot0(origin, 100.0, 2.0, 50.0)
            elif cmd.startswith("land "):
                mid = int(cmd.split()[1])
                stage = dest if mid == out_move else origin
                srv.append(f"server travel {mid}: Bot{bot.slot} (slot {bot.slot}) stands in the new area")
                landed.setdefault(mid, set()).add(bot.slot)
                if len(landed[mid]) == len(bots):
                    srv.status_reply = {"stage_up": True, "area": stage}
                    srv.append(f"server travel {mid}: over: nobody is on the way any more")

        bots.extend(ScriptedBot(s, log=stale_bot_log, on_send=on_send) for s in slots)
        return srv, bots

    def test_successful_dynamic_ids_above_one_dream_and_travel(self) -> None:
        # Dream round-trip with move IDs 7 -> 8 via pos coords
        srv, bots = self._make_round_trip(origin=2, dest=bt.DREAM_STAGE, out_move=7, home_move=8)
        res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res["status"], bt.OBSERVED)
        self.assertEqual(res["evidence"]["outbound"]["move_id"], 7)
        self.assertEqual(res["evidence"]["outbound"]["xyz_source"], "pos")
        self.assertEqual(res["evidence"]["home"]["move_id"], 8)
        self.assertEqual(res["evidence"]["home"]["landed_slots"], [1, 2, 3])
        self.assertEqual(bots[0].cmds, ["dream 1", "land 7 12.5 4.0 -9.2", "dream leave", "land 8 100.0 2.0 50.0"])
        for b in bots[1:]:
            self.assertEqual(b.cmds, ["land 7 12.5 4.0 -9.2", "land 8 100.0 2.0 50.0"])

        # Ordinary area travel with move IDs 11 -> 14 via arrival_spot_log fallback
        srv2, bots2 = self._make_round_trip(
            origin=2, dest=4, out_move=11, home_move=14, slots=(1, 2), use_arrival_log=True,
        )
        res2 = self._run(srv2, bots2, {"kind": "trip", "area": 2, "target": 4, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res2["status"], bt.OBSERVED)
        self.assertEqual(res2["evidence"]["mode"], "travel")
        self.assertEqual(res2["evidence"]["outbound"]["move_id"], 11)
        self.assertEqual(res2["evidence"]["outbound"]["xyz_source"], "arrival_spot_log")
        self.assertEqual(res2["evidence"]["home"]["move_id"], 14)
        self.assertEqual(bots2[0].cmds[0], "travel 4")
        self.assertEqual(bots2[0].cmds[2], "travel 2")

    def test_previous_stale_logs_ignored_and_reused_move_id_rejected(self) -> None:
        stale_srv = "\n".join([
            "talks: talk 1 started: slot 1",
            "talks: talk 1 of slot 1 (old) over after 1.0 s: ok; 1 answers, 1 by default",
            "server travel 1: refused: stale error",
            "server travel 1: nobody can land on this island",
            "server travel 1: Bot1 (slot 1) stands in the new area",
            "server travel 1: over: nobody is on the way any more",
        ]) + "\n"
        stale_bot = "\n".join([
            "unknown command 'old'",
            "travel go for move 1 (stage 12)",
            "travel cancel for move 1 (stage 12: stale)",
            "travel ready for move 1",
        ]) + "\n"
        srv, bots = self._make_round_trip(
            origin=2, dest=bt.DREAM_STAGE, out_move=5, home_move=6, slots=(1, 2),
            stale_server_log=stale_srv, stale_bot_log=stale_bot,
        )
        res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res["status"], bt.OBSERVED)
        self.assertEqual(res["evidence"]["outbound"]["move_id"], 5)
        self.assertEqual(res["evidence"]["home"]["move_id"], 6)

        # Reusing outbound move_id on return leg must fail
        srv_dup, bots_dup = self._make_round_trip(origin=2, dest=bt.DREAM_STAGE, out_move=5, home_move=5, slots=(1, 2))
        res_dup = self._run(srv_dup, bots_dup, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res_dup["status"], bt.FAILED)
        self.assertIn("stale travel move id 5", res_dup["reason"])

    def test_full_group_checks_the_fourth_visitor_in_slot_zero(self) -> None:
        srv, bots = self._make_round_trip(origin=2, dest=bt.DREAM_STAGE, out_move=5, home_move=6, slots=(1, 2, 3, 0))
        res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0})
        self.assertEqual(res["status"], bt.OBSERVED, res)
        for leg in ("outbound", "home"):
            self.assertIn(0, res["evidence"][leg]["landed_slots"])

    def test_missing_and_duplicated_slots_never_green(self) -> None:
        srv = ScriptedServer(area=2)
        # Empty bots, invalid slot, duplicate slots -> TOOL_FAULT
        for bad_bots in ([], [ScriptedBot(0)], [ScriptedBot(True)], [ScriptedBot(1), ScriptedBot(1)]):
            res = self._run(srv, bad_bots, {"kind": "trip", "area": 2, "settle_s": 0.0})
            self.assertEqual(res["status"], bt.TOOL_FAULT)

        # Slot 2 never lands even though slot 1 lands twice and server logs "over"
        srv_miss = ScriptedServer(area=2)
        bots_miss: list[ScriptedBot] = []

        def on_send(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "dream 1":
                for b in bots_miss:
                    b.append("travel go for move 4 (stage 12)")
                srv_miss.pos_reply = pos_slot0(12, 1.0, 2.0, 3.0)
            elif cmd.startswith("land ") and bot.slot == 1:
                srv_miss.append("server travel 4: Bot1 (slot 1) stands in the new area")
                srv_miss.append("server travel 4: Bot1 (slot 1) stands in the new area")
                srv_miss.status_reply = {"stage_up": True, "area": 12}
                srv_miss.append("server travel 4: over: nobody is on the way any more")

        bots_miss.extend([ScriptedBot(1, on_send=on_send), ScriptedBot(2, on_send=on_send)])
        res_miss = self._run(srv_miss, bots_miss, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 2.0})
        self.assertEqual(res_miss["status"], bt.FAILED)
        self.assertEqual(res_miss["evidence"]["outbound"]["landed_slots"], [1])

    def test_wrong_stage_rejected(self) -> None:
        srv = ScriptedServer(area=2)
        bots: list[ScriptedBot] = []

        def on_send(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "travel 4":
                for b in bots:
                    b.append("travel go for move 9 (stage 3)")

        bots.extend([ScriptedBot(1, on_send=on_send), ScriptedBot(2, on_send=on_send)])
        res = self._run(srv, bots, {"kind": "trip", "area": 2, "target": 4, "settle_s": 0.0, "leg_timeout_s": 2.0})
        self.assertEqual(res["status"], bt.FAILED)
        self.assertIn("arrived stage 3 != expected 4", res["reason"])

    def test_old_ready_and_land_refused_are_tool_fault(self) -> None:
        for bot_err_line in (
            "travel ready for move 5",
            "land 5 refused",
            "ignored unexpected Go",
            "unknown command 'land'",
        ):
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send(bot: ScriptedBot, cmd: str, err_line: str = bot_err_line) -> None:
                if cmd == "dream 1":
                    for b in bots:
                        b.append("travel go for move 5 (stage 12)")
                    srv.pos_reply = pos_slot0(12, 1.0, 2.0, 3.0)
                elif cmd.startswith("land ") and bot.slot == 2:
                    bot.append(err_line)

            bots.extend([ScriptedBot(1, on_send=on_send), ScriptedBot(2, on_send=on_send)])
            res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 2.0})
            self.assertEqual(res["status"], bt.TOOL_FAULT, bot_err_line)

    def test_refuse_and_cancel_classified(self) -> None:
        scenarios = [
            ("srv", "server travel: dream asked by Bot1 from stage 2 to dream: not unlocked", bt.NOT_REACHABLE),
            ("srv", "server travel: dream asked by Bot1 from stage 2 to dream: host busy", bt.FAILED),
            ("srv", "server travel 5: nobody can land on this island", bt.NOT_REACHABLE),
            ("srv", "server travel 5: refused: no room on island", bt.NOT_REACHABLE),
            ("srv", "server travel 5: refused: internal error", bt.FAILED),
            ("bot", "travel cancel for move 5 (stage 12: already there)", bt.NOT_REACHABLE),
            ("bot", "travel cancel for move 5 (stage 12: aborted by host)", bt.FAILED),
        ]
        for target, line, expected in scenarios:
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send(bot: ScriptedBot, cmd: str, t: str = target, msg: str = line) -> None:
                if cmd == "dream 1":
                    if t == "srv":
                        srv.append(msg)
                    else:
                        bots[1].append(msg)

            bots.extend([ScriptedBot(1, on_send=on_send), ScriptedBot(2, on_send=on_send)])
            res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 2.0})
            self.assertEqual(res["status"], expected, line)

    def test_doll_inspect_defaulted_answers_and_success(self) -> None:
        # Defaulted answer line during talk -> FAILED
        srv_def = ScriptedServer(area=2)
        bots_def: list[ScriptedBot] = []

        def on_send_def(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                srv_def.append("talks: ask 12 from slot 1")
                srv_def.append("talks: ask 12 is craft-station inspect (param 0x1234)")
                srv_def.append("talks: talk 9 started: slot 1")
                srv_def.append("talks: talk 9 1 answered by default")

        bots_def.append(ScriptedBot(1, on_send=on_send_def))
        res_def = self._run(srv_def, bots_def, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 2.0})
        self.assertEqual(res_def["status"], bt.FAILED)
        self.assertTrue(res_def["evidence"]["doll_inspect"]["defaulted"])
        self.assertEqual(bots_def[0].cmds, ["presentation on", "doll 4660"])

        # Talk over reporting >0 defaulted answers -> FAILED
        srv_over = ScriptedServer(area=2)
        bots_over: list[ScriptedBot] = []

        def on_send_over(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                srv_over.append("talks: ask 15 from slot 1")
                srv_over.append("talks: ask 15 is craft-station inspect (param 0x1234)")
                srv_over.append("talks: talk 10 started: slot 1")
                srv_over.append("talks: talk 10 of slot 1 (doll) over after 1.5 s: ok; 2 answers, 1 by default")

        bots_over.append(ScriptedBot(1, on_send=on_send_over))
        res_over = self._run(srv_over, bots_over, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 2.0})
        self.assertEqual(res_over["status"], bt.FAILED)
        self.assertTrue(res_over["evidence"]["doll_inspect"]["defaulted"])

        # Clean doll inspect with 0 defaults + round-trip dynamic IDs 3 -> 4 -> OBSERVED
        srv_ok = ScriptedServer(area=2)
        bots_ok: list[ScriptedBot] = []

        def on_send_ok(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                srv_ok.append("talks: ask 20 from slot 1")
                srv_ok.append("talks: ask 20 is craft-station inspect (param 0x1234)")
                srv_ok.append("talks: talk 11 started: slot 1")
                srv_ok.append("talks: talk 11 of slot 1 (doll) over after 0.8 s: ok; 2 answers, 0 by default")
                bot.append("travel go for move 3 (stage 12)")
                srv_ok.pos_reply = pos_slot0(12, 5.0, 1.0, 5.0)
            elif cmd == "dream leave":
                bot.append("travel go for move 4 (stage 2)")
                srv_ok.pos_reply = pos_slot0(2, 10.0, 1.0, 10.0)
            elif cmd.startswith("land "):
                mid = int(cmd.split()[1])
                stage = 12 if mid == 3 else 2
                srv_ok.append(f"server travel {mid}: Bot1 (slot 1) stands in the new area")
                srv_ok.status_reply = {"stage_up": True, "area": stage}
                srv_ok.append(f"server travel {mid}: over: nobody is on the way any more")

        bots_ok.append(ScriptedBot(1, on_send=on_send_ok))
        res_ok = self._run(srv_ok, bots_ok, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res_ok["status"], bt.OBSERVED)
        self.assertTrue(res_ok["evidence"]["doll_inspect"]["accepted"])
        self.assertFalse(res_ok["evidence"]["doll_inspect"]["defaulted"])

    def test_no_arrival_coords_and_go_timeout(self) -> None:
        # Go received by all bots, but neither pos nor arrival_spot_log yields coords -> FAILED timeout
        srv_nocoord = ScriptedServer(area=2, pos={"stage_up": True, "area": 2, "players": []})
        bots_nc: list[ScriptedBot] = []

        def on_send_nc(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "dream 1":
                for b in bots_nc:
                    b.append("travel go for move 6 (stage 12)")

        bots_nc.extend([ScriptedBot(1, on_send=on_send_nc), ScriptedBot(2, on_send=on_send_nc)])
        res_nc = self._run(srv_nocoord, bots_nc, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 1.5})
        self.assertEqual(res_nc["status"], bt.FAILED)
        self.assertIn("timed out reading arrival xyz", res_nc["reason"])
        self.assertFalse(any(c.startswith("land ") for b in bots_nc for c in b.cmds))

        # Only slot 1 gets Go; slot 2 never receives Go -> FAILED timeout
        srv_to = ScriptedServer(area=2)
        bots_to: list[ScriptedBot] = []

        def on_send_to(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "dream 1":
                bots_to[0].append("travel go for move 6 (stage 12)")

        bots_to.extend([ScriptedBot(1, on_send=on_send_to), ScriptedBot(2, on_send=on_send_to)])
        res_to = self._run(srv_to, bots_to, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 1.5})
        self.assertEqual(res_to["status"], bt.FAILED)
        self.assertIn("timed out waiting for all bots to receive travel Go", res_to["reason"])

    def test_mismatched_go_between_bots(self) -> None:
        for b1_go, b2_go in (
            ("travel go for move 5 (stage 12)", "travel go for move 6 (stage 12)"),
            ("travel go for move 5 (stage 12)", "travel go for move 5 (stage 3)"),
        ):
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send(bot: ScriptedBot, cmd: str, g1: str = b1_go, g2: str = b2_go) -> None:
                if cmd == "dream 1":
                    bots[0].append(g1)
                    bots[1].append(g2)

            bots.extend([ScriptedBot(1, on_send=on_send), ScriptedBot(2, on_send=on_send)])
            res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 2.0})
            self.assertEqual(res["status"], bt.FAILED, (b1_go, b2_go))
            self.assertIn("bots disagreed on Go", res["reason"])

    def test_opening_story_talk_and_chained_events_waited(self) -> None:
        clock = FakeClock()
        srv, bots = self._make_round_trip(origin=2, dest=bt.DREAM_STAGE, out_move=3, home_move=4, slots=(1,))
        srv.append("talks: talk 1 started: the story's event 500 for Bot1, who arrived")
        events_done = {"t1_end": False, "t2_start": False, "t2_end": False}
        orig_read = srv.read_log

        def scripted_read() -> str:
            t = clock.now - 100.0
            if t >= 1.0 and not events_done["t1_end"]:
                events_done["t1_end"] = True
                srv.append("talks: talk 1 of slot 1 with creature 0 over after 1.0 s: done; 1 answers, 0 by default")
            if t >= 2.0 and not events_done["t2_start"]:
                events_done["t2_start"] = True
                srv.append("talks: talk 2 started: the story's event 501 for Bot1, who arrived")
            if t >= 3.0 and not events_done["t2_end"]:
                events_done["t2_end"] = True
                srv.append("talks: talk 2 of slot 1 with creature 0 over after 1.0 s: done; 1 answers, 0 by default")
            return orig_read()

        srv.read_log = scripted_read  # type: ignore[method-assign]
        with mock.patch.object(bt.time, "monotonic", side_effect=clock.monotonic), \
             mock.patch.object(bt.time, "sleep", side_effect=clock.sleep):
            res = bt.run_trip(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 10.0})
        self.assertEqual(res["status"], bt.OBSERVED)
        self.assertTrue(res["evidence"]["opening_talks_settled"])
        self.assertEqual(res["evidence"]["opening_talks"], [1, 2])
        self.assertGreaterEqual(clock.now - 100.0, 3.0 + bt.OPENING_TALK_QUIET_S)

        # Unfinished opening story event -> FAILED
        srv_stuck = ScriptedServer(area=2, log="talks: talk 9 started: the story's event 600 for Bot1, who arrived\n")
        res_stuck = self._run(srv_stuck, [ScriptedBot(1)], {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res_stuck["status"], bt.FAILED)
        self.assertIn("opening talk(s) [9]", res_stuck["reason"])

    def test_zero_move_id_and_lower_home_move_id_rejected(self) -> None:
        srv0, bots0 = self._make_round_trip(origin=2, dest=bt.DREAM_STAGE, out_move=0, home_move=1, slots=(1,))
        res0 = self._run(srv0, bots0, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res0["status"], bt.FAILED)
        self.assertIn("invalid travel move id 0", res0["reason"])

        srv_low, bots_low = self._make_round_trip(origin=2, dest=bt.DREAM_STAGE, out_move=7, home_move=6, slots=(1,))
        res_low = self._run(srv_low, bots_low, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res_low["status"], bt.FAILED)
        self.assertIn("stale travel move id 6", res_low["reason"])

    def test_go_and_landing_catch_cancel_and_tool_faults_before_timeout(self) -> None:
        # Tool faults during Go wait must fail fast as TOOL_FAULT before timeout
        for err_line in (
            "travel ready for move 5",
            "land 5 refused: bad state",
            "land 5 not applied: not joined",
            "ignored unexpected Go for move 5 (current move 0)",
            "unknown command 'dream 1'",
        ):
            clock = FakeClock()
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send(bot: ScriptedBot, cmd: str, line: str = err_line) -> None:
                if cmd == "dream 1":
                    bots[1].append(line)

            bots.extend([ScriptedBot(1, on_send=on_send), ScriptedBot(2, on_send=on_send)])
            with mock.patch.object(bt.time, "monotonic", side_effect=clock.monotonic), \
                 mock.patch.object(bt.time, "sleep", side_effect=clock.sleep):
                res = bt.run_trip(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 30.0})
            self.assertEqual(res["status"], bt.TOOL_FAULT, err_line)
            self.assertLess(clock.now - 100.0, 5.0, err_line)

        # Cancellation during landing wait must fail fast as FAILED before timeout
        clock2 = FakeClock()
        srv2 = ScriptedServer(area=2)
        bots2: list[ScriptedBot] = []

        def on_send_cancel(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "dream 1":
                for b in bots2:
                    b.append("travel go for move 5 (stage 12)")
                srv2.pos_reply = pos_slot0(12, 1.0, 2.0, 3.0)
            elif cmd.startswith("land ") and bot.slot == 2:
                bot.append("travel cancel for move 5 (stage 12: aborted during land)")

        bots2.extend([ScriptedBot(1, on_send=on_send_cancel), ScriptedBot(2, on_send=on_send_cancel)])
        with mock.patch.object(bt.time, "monotonic", side_effect=clock2.monotonic), \
             mock.patch.object(bt.time, "sleep", side_effect=clock2.sleep):
            res2 = bt.run_trip(srv2, bots2, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 30.0})
        self.assertEqual(res2["status"], bt.FAILED)
        self.assertIn("travel cancel", res2["reason"])
        self.assertLess(clock2.now - 100.0, 5.0)

    def test_only_current_move_can_fail_a_landing(self) -> None:
        bots = {1: "travel go for move 9 (stage 2)\ntravel cancel for move 8 (stage 3: cancelled)"}
        old = "server travel 8: nobody can land on this island"
        self.assertIsNone(bt._check_travel_errors(old, bots, "return", {}))
        both = old + "\nserver travel 9: refused: current failure"
        result = bt._check_travel_errors(both, bots, "return", {}, move_id=9)
        self.assertEqual(result["status"], bt.FAILED)
        self.assertIn("current failure", result["reason"])

    def test_extract_player_pos_slot_mixup_and_non_finite_rejected(self) -> None:
        for bad_pos in (
            {"stage_up": True, "area": 12, "players": [{"slot": 0, "member": 2, "x": 1.0, "y": 2.0, "z": 3.0}]},
            {"stage_up": True, "area": 12, "players": [{"slot": 0, "x": float("nan"), "y": 2.0, "z": 3.0}]},
        ):
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send(bot: ScriptedBot, cmd: str, pos_data: dict[str, Any] = bad_pos) -> None:
                if cmd == "dream 1":
                    for b in bots:
                        b.append("travel go for move 5 (stage 12)")
                    srv.pos_reply = pos_data

            bots.append(ScriptedBot(1, on_send=on_send))
            res = self._run(srv, bots, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 5.0})
            self.assertEqual(res["status"], bt.FAILED)
            self.assertIn("invalid server pos", res["reason"])

    def test_doll_inspect_unrelated_or_wrong_talk_rejected(self) -> None:
        bad_logs = [
            # Wrong param
            [
                "talks: ask 12 from slot 1",
                "talks: ask 12 is craft-station inspect (param 0x9999)",
                "talks: talk 9 started: slot 1",
                "talks: talk 9 of slot 1 (doll) over after 0.5 s: done; 1 answers, 0 by default",
            ],
            # Wrong requester slot
            [
                "talks: ask 12 from slot 2",
                "talks: ask 12 is craft-station inspect (param 0x1234)",
                "talks: talk 9 started: slot 2",
                "talks: talk 9 of slot 2 (doll) over after 0.5 s: done; 1 answers, 0 by default",
            ],
            # Intervening ask before unrelated talk
            [
                "talks: ask 12 from slot 1",
                "talks: ask 12 is craft-station inspect (param 0x1234)",
                "talks: ask 13 from slot 1",
                "talks: talk 9 started: slot 1",
                "talks: talk 9 of slot 1 (other) over after 0.5 s: done; 1 answers, 0 by default",
            ],
            # Story event started instead of doll talk
            [
                "talks: ask 12 from slot 1",
                "talks: ask 12 is craft-station inspect (param 0x1234)",
                "talks: talk 9 started: the story's event 500 for Bot1, who arrived",
                "talks: talk 10 started: slot 1",
                "talks: talk 10 of slot 1 (other) over after 0.5 s: done; 1 answers, 0 by default",
            ],
        ]
        for lines in bad_logs:
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send(bot: ScriptedBot, cmd: str, log_lines: list[str] = lines) -> None:
                if cmd == "doll 4660":
                    for ln in log_lines:
                        srv.append(ln)
                    bot.append("travel go for move 3 (stage 12)")
                    srv.pos_reply = pos_slot0(12, 5.0, 1.0, 5.0)

            bots.append(ScriptedBot(1, on_send=on_send))
            res = self._run(srv, bots, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 10.0})
            self.assertEqual(res["status"], bt.FAILED, lines)
            self.assertFalse(res["evidence"]["doll_inspect"]["accepted"], lines)

    def test_doll_inspect_forced_end_rejected_and_travel_ending_allowed(self) -> None:
        # Forced end / given up / gets default answers -> FAILED
        for bad_line in (
            "talks: talk 11 of slot 1 (doll) over after 1.5 s: done, forced: 10 s of default answers did not end it; 2 answers, 0 by default",
            "talks: talk 11 of slot 1 (doll) over after 1.5 s: given up; 2 answers, 0 by default",
            "talks: talk 11 gets default answers from now on (the player did nothing)",
        ):
            srv = ScriptedServer(area=2)
            bots: list[ScriptedBot] = []

            def on_send_bad(bot: ScriptedBot, cmd: str, ln: str = bad_line) -> None:
                if cmd == "doll 4660":
                    srv.append("talks: ask 20 from slot 1")
                    srv.append("talks: ask 20 is craft-station inspect (param 0x1234)")
                    srv.append("talks: talk 11 started: slot 1")
                    srv.append(ln)

            bots.append(ScriptedBot(1, on_send=on_send_bad))
            res = self._run(srv, bots, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 5.0})
            self.assertEqual(res["status"], bt.FAILED, bad_line)

        # Travel ending ("the area went away") -> OBSERVED
        srv_ok = ScriptedServer(area=2)
        bots_ok: list[ScriptedBot] = []

        def on_send_ok(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                srv_ok.append("talks: ask 20 from slot 1")
                srv_ok.append("talks: ask 20 is craft-station inspect (param 0x1234)")
                srv_ok.append("talks: talk 11 started: slot 1 with creature 425, event 3960, scene 0")
                srv_ok.append("talks: talk 11 of slot 1 with creature 425 over after 2.0 s: the area went away; 2 answers, 0 by default")
                bot.append("travel go for move 3 (stage 12)")
                srv_ok.pos_reply = pos_slot0(12, 5.0, 1.0, 5.0)
            elif cmd == "dream leave":
                bot.append("travel go for move 4 (stage 2)")
                srv_ok.pos_reply = pos_slot0(2, 10.0, 1.0, 10.0)
            elif cmd.startswith("land "):
                mid = int(cmd.split()[1])
                stage = 12 if mid == 3 else 2
                srv_ok.append(f"server travel {mid}: Bot1 (slot 1) stands in the new area")
                srv_ok.status_reply = {"stage_up": True, "area": stage}
                srv_ok.append(f"server travel {mid}: over: nobody is on the way any more")

        bots_ok.append(ScriptedBot(1, on_send=on_send_ok))
        res_ok = self._run(srv_ok, bots_ok, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 5.0})
        self.assertEqual(res_ok["status"], bt.OBSERVED)
        self.assertEqual(res_ok["evidence"]["doll_inspect"]["talk_outcome"], "the area went away")

    def test_doll_inspect_grace_timer_starts_at_talk_over_and_no_general_room_guess(self) -> None:
        # Talk takes 25s (>20s grace), bot log has unrelated "already"/"no room" text, Go arrives 5s after talk over -> OBSERVED
        clock = FakeClock()
        srv = ScriptedServer(area=2)
        bots: list[ScriptedBot] = []
        state = {"over": False, "go": False}

        def on_send(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                srv.append("talks: ask 20 from slot 1")
                srv.append("talks: ask 20 is craft-station inspect (param 0x1234)")
                srv.append("talks: talk 11 started: slot 1")
                bot.append("debug: unrelated note mentioning already and no room")
            elif cmd == "dream leave":
                bot.append("travel go for move 4 (stage 2)")
                srv.pos_reply = pos_slot0(2, 10.0, 1.0, 10.0)
            elif cmd.startswith("land "):
                mid = int(cmd.split()[1])
                stage = 12 if mid == 3 else 2
                srv.append(f"server travel {mid}: Bot1 (slot 1) stands in the new area")
                srv.status_reply = {"stage_up": True, "area": stage}
                srv.append(f"server travel {mid}: over: nobody is on the way any more")

        bot1 = ScriptedBot(1, on_send=on_send)
        bots.append(bot1)
        orig_srv_read = srv.read_log

        def srv_read() -> str:
            t = clock.now - 100.0
            if t >= 25.0 and not state["over"]:
                state["over"] = True
                srv.append("talks: talk 11 of slot 1 (doll) over after 25.0 s: done; 2 answers, 0 by default")
            if t >= 30.0 and not state["go"]:
                state["go"] = True
                bot1.append("travel go for move 3 (stage 12)")
                srv.pos_reply = pos_slot0(12, 5.0, 1.0, 5.0)
            return orig_srv_read()

        srv.read_log = srv_read  # type: ignore[method-assign]
        with mock.patch.object(bt.time, "monotonic", side_effect=clock.monotonic), \
             mock.patch.object(bt.time, "sleep", side_effect=clock.sleep):
            res = bt.run_trip(srv, bots, {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 60.0})
        self.assertEqual(res["status"], bt.OBSERVED)

        # Talk ends at t=25s and no travel ever starts -> NOT_REACHABLE after ~45s (20s post-talk grace), not at 25s
        clock2 = FakeClock()
        srv2 = ScriptedServer(area=2)
        over2 = {"done": False}

        def on_send2(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                srv2.append("talks: ask 21 from slot 1")
                srv2.append("talks: ask 21 is craft-station inspect (param 0x1234)")
                srv2.append("talks: talk 12 started: slot 1")

        orig_srv2_read = srv2.read_log

        def srv2_read() -> str:
            if clock2.now - 100.0 >= 25.0 and not over2["done"]:
                over2["done"] = True
                srv2.append("talks: talk 12 of slot 1 (doll) over after 25.0 s: done; 2 answers, 0 by default")
            return orig_srv2_read()

        srv2.read_log = srv2_read  # type: ignore[method-assign]
        with mock.patch.object(bt.time, "monotonic", side_effect=clock2.monotonic), \
             mock.patch.object(bt.time, "sleep", side_effect=clock2.sleep):
            res2 = bt.run_trip(srv2, [ScriptedBot(1, on_send=on_send2)], {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 60.0})
        self.assertEqual(res2["status"], bt.NOT_REACHABLE)
        self.assertGreaterEqual(clock2.now - 100.0, 25.0 + bt.DOLL_POST_TALK_GRACE_S)

    def test_drifloon_lives_in_area_0_is_failed_not_not_reachable(self) -> None:
        for msg, expected in (
            ("Drifloon lives in area 0, not in area 2", bt.FAILED),
            ("Drifloon lives in area 3, not in area 2", bt.NOT_REACHABLE),
        ):
            srv = ScriptedServer(area=2)

            def on_send(bot: ScriptedBot, cmd: str, why: str = msg) -> None:
                if cmd == "doll 4660":
                    srv.append("talks: ask 20 from slot 1")
                    srv.append("talks: ask 20 is craft-station inspect (param 0x1234)")
                    srv.append(f"talks: ask 20 from slot 1 for creature 425 refused: {why}")

            res = self._run(srv, [ScriptedBot(1, on_send=on_send)], {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 5.0})
            self.assertEqual(res["status"], expected, msg)

    def test_doll_inspect_go_before_server_log_flush(self) -> None:
        # Go arrives on bot before server flushes doll talk accepted/over -> waits flush and succeeds
        clock = FakeClock()
        srv = ScriptedServer(area=2)
        flushed = {"done": False}

        def on_send(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "doll 4660":
                bot.append("travel go for move 3 (stage 12)")
                srv.pos_reply = pos_slot0(12, 5.0, 1.0, 5.0)
            elif cmd == "dream leave":
                bot.append("travel go for move 4 (stage 2)")
                srv.pos_reply = pos_slot0(2, 10.0, 1.0, 10.0)
            elif cmd.startswith("land "):
                mid = int(cmd.split()[1])
                stage = 12 if mid == 3 else 2
                srv.append(f"server travel {mid}: Bot1 (slot 1) stands in the new area")
                srv.status_reply = {"stage_up": True, "area": stage}
                srv.append(f"server travel {mid}: over: nobody is on the way any more")

        orig_read = srv.read_log

        def delayed_flush() -> str:
            if clock.now - 100.0 >= 1.0 and not flushed["done"]:
                flushed["done"] = True
                srv.append("talks: ask 20 from slot 1")
                srv.append("talks: ask 20 is craft-station inspect (param 0x1234)")
                srv.append("talks: talk 11 started: slot 1")
                srv.append("talks: talk 11 of slot 1 (doll) over after 0.5 s: the area went away; 2 answers, 0 by default")
            return orig_read()

        srv.read_log = delayed_flush  # type: ignore[method-assign]
        with mock.patch.object(bt.time, "monotonic", side_effect=clock.monotonic), \
             mock.patch.object(bt.time, "sleep", side_effect=clock.sleep):
            res = bt.run_trip(srv, [ScriptedBot(1, on_send=on_send)], {"kind": "trip", "area": 2, "doll": 0x1234, "settle_s": 0.0, "leg_timeout_s": 10.0})
        self.assertEqual(res["status"], bt.OBSERVED)
        self.assertTrue(res["evidence"]["doll_inspect"]["accepted"])

    def test_landing_requires_new_post_land_arrival_and_explicit_trip_over(self) -> None:
        # Pre-land arrival/over lines must not satisfy post-land requirement
        srv_pre = ScriptedServer(area=2)
        bots_pre: list[ScriptedBot] = []

        def on_send_pre(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "dream 1":
                for b in bots_pre:
                    b.append("travel go for move 5 (stage 12)")
                srv_pre.pos_reply = pos_slot0(12, 1.0, 2.0, 3.0)
                srv_pre.status_reply = {"stage_up": True, "area": 12}
                srv_pre.append("server travel 5: Bot1 (slot 1) stands in the new area")
                srv_pre.append("server travel 5: over: nobody is on the way any more")

        bots_pre.append(ScriptedBot(1, on_send=on_send_pre))
        res_pre = self._run(srv_pre, bots_pre, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 2.0})
        self.assertEqual(res_pre["status"], bt.FAILED)
        self.assertEqual(res_pre["evidence"]["outbound"]["landed_slots"], [])

        # Post-land arrival without explicit "over: nobody is on the way any more" must not succeed
        srv_no_over = ScriptedServer(area=2)
        bots_no_over: list[ScriptedBot] = []

        def on_send_no_over(bot: ScriptedBot, cmd: str) -> None:
            if cmd == "dream 1":
                for b in bots_no_over:
                    b.append("travel go for move 5 (stage 12)")
                srv_no_over.pos_reply = pos_slot0(12, 1.0, 2.0, 3.0)
            elif cmd.startswith("land "):
                srv_no_over.append(f"server travel 5: Bot{bot.slot} (slot {bot.slot}) stands in the new area")
                srv_no_over.status_reply = {"stage_up": True, "area": 12}

        bots_no_over.append(ScriptedBot(1, on_send=on_send_no_over))
        res_no_over = self._run(srv_no_over, bots_no_over, {"kind": "trip", "area": 2, "settle_s": 0.0, "leg_timeout_s": 2.0})
        self.assertEqual(res_no_over["status"], bt.FAILED)
        self.assertFalse(res_no_over["evidence"]["outbound"]["trip_over"])


if __name__ == "__main__":
    unittest.main()
