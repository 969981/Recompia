#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for play_commands.py and quests/commands.py:
python -B -m unittest tools/coop-test/test_play_commands.py
"""
from __future__ import annotations

import contextlib
import io
import json
import math
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import play_commands  # noqa: E402
from companion import Failure  # noqa: E402
from quests import commands as qcommands  # noqa: E402
from quests.errors import ActError, SetupError  # noqa: E402
request_talk = qcommands.request_talk


class PlayCommandsParserTests(unittest.TestCase):
    def test_command_library_matches_runner(self) -> None:
        with open(os.path.join(HERE, "commands.md"), encoding="utf-8") as library:
            rows = [line.split("`")[1].split() for line in library if line.startswith("| `")]
        self.assertCountEqual([row[0] for row in rows], list(play_commands.SPECS))
        for name, *args in rows:
            self.assertEqual(len(args), len(play_commands.SPECS[name][1]), name)

    def test_parse_line_valid_comments_slash_and_bounds(self) -> None:
        self.assertIsNone(play_commands.parse_line("", 1))
        self.assertIsNone(play_commands.parse_line("   # comment only", 2))
        self.assertEqual(play_commands.parse_line("/SETTLE # trailing", 3)[1], ("settle", []))
        self.assertEqual(
            play_commands.parse_line("stick -32767 32767 600", 4)[1],
            ("stick", [-32767, 32767, 600]),
        )
        self.assertEqual(
            play_commands.parse_line("/at -102400 102400 0 10000", 5)[1],
            ("at", [-102400, 102400, 0, 10000]),
        )
        self.assertEqual(play_commands.parse_line("mark 1", 6)[1], ("mark", [1]))
        self.assertEqual(play_commands.parse_line("gained 65535 0", 7)[1], ("gained", [65535, 0]))

    def test_parse_line_rejects_invalid_syntax_types_and_bounds(self) -> None:
        bad_lines = (
            "/",                     # empty after slash
            "unknown 1",             # not allowlisted
            "stand 1 2",             # too few args
            "settle 1",              # too many args
            "stick 1.5 0 10",        # float
            "stick +1 0 10",         # plus sign not matched by INT_RE
            "stick 0x10 0 10",       # hex
            "stick 32768 0 10",      # above hi
            "stick -32768 0 10",     # below lo
            "stick 0 0 0",           # frames < 1
            "stick 0 0 601",         # frames > 600
            "mark 0",                # item < 1
            "gained 10 -1",          # expected < 0
        )
        for raw in bad_lines:
            with self.subTest(raw=raw):
                with self.assertRaises(ValueError):
                    play_commands.parse_line(raw, 1)

    def test_load_commands_merges_file_and_inline_and_checks_mark_order(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-play-cmds-") as tmp:
            script = os.path.join(tmp, "script.txt")
            with open(script, "w", encoding="utf-8") as f:
                f.write("# header\n/settle\nmark 10\n")
            steps = play_commands.load_commands([("file", script), ("do", "position\ngained 10 2")])
            self.assertEqual(
                steps,
                [("settle", []), ("mark", [10]), ("position", []), ("gained", [10, 2])],
            )

        with self.assertRaises(ValueError):
            play_commands.load_commands([("do", v) for v in ["# only comments", "   "]])
        with self.assertRaises(ValueError):
            play_commands.load_commands([("do", v) for v in ["gained 10 1"]])
        with self.assertRaises(ValueError):
            play_commands.load_commands([("do", v) for v in ["mark 10", "gained 11 1"]])

    def test_plan_mode_and_cli_validation(self) -> None:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = play_commands.main(["--plan", "--do", "mark 10", "--do", "gained 10 1"])
        self.assertEqual(rc, 0)
        lines = out.getvalue().splitlines()
        self.assertEqual(json.loads(lines[0]), {"plan": True, "step": 1, "cmd": "mark", "args": [10]})
        self.assertEqual(json.loads(lines[1]), {"plan": True, "step": 2, "cmd": "gained", "args": [10, 1]})
        self.assertIn("PLAN: 2 step(s)", lines[2])

        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            rc_bad = play_commands.main(["--plan", "--do", "gained 10 1"])
        self.assertEqual(rc_bad, 2)
        self.assertIn("mark item 10", err.getvalue())

        for bad_argv in (
            ["--plan"],
            ["--plan", "--do", "settle", "--repeat", "0"],
            ["--plan", "--do", "settle", "--area", "6"],
            ["--do", "settle", "--game", ""],
        ):
            with self.subTest(argv=bad_argv):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
                    play_commands.parse_args(bad_argv)
                self.assertEqual(cm.exception.code, 2)


class PlayCommandsMarkGainedTests(unittest.TestCase):
    def test_mark_gained_and_method_dispatch(self) -> None:
        counts = {10: 5}
        run = types.SimpleNamespace(players=[object()])
        common = types.SimpleNamespace(
            slot_of=lambda _p: 0,
            bag_count=lambda _run, _slot, item: counts[item],
        )
        cmds = mock.Mock()
        cmds.break_block.return_value = {"hits": 2}
        marks: dict[int, int] = {}

        # Unmarked gained fails.
        with self.assertRaises(Failure):
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 1])

        # Mark records baseline.
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "mark", [10]),
            {"item": 10, "count": 5},
        )
        self.assertEqual(marks[10], 5)

        # Delta 0 passes when unchanged; mismatch fails.
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 0]),
            {"item": 10, "before": 5, "after": 5, "delta": 0},
        )
        with self.assertRaises(Failure):
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 1])

        # Exact positive delta passes; re-mark updates baseline.
        counts[10] = 8
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 3]),
            {"item": 10, "before": 5, "after": 8, "delta": 3},
        )
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "mark", [10]),
            {"item": 10, "count": 8},
        )
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 0]),
            {"item": 10, "before": 8, "after": 8, "delta": 0},
        )

        # Non-mark/gained command dispatches via SPECS method name.
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "break", [100, 2, 5]),
            {"hits": 2},
        )
        cmds.break_block.assert_called_once_with(100, 2, 5)


class ReplayTests(unittest.TestCase):
    def test_eat_uses_existing_food_only(self):
        import meal_move
        run = mock.Mock(players=[mock.Mock()])
        actions = qcommands.PlayerCommands(run)
        with mock.patch.object(actions, "bag", side_effect=[{"count": n} for n in (0, 2, 1)]), \
                mock.patch.object(actions, "_slot", return_value=1), \
                mock.patch.object(meal_move, "eat_from_bag") as consume:
            with self.assertRaises(SetupError):
                actions.eat(10)
            consume.assert_not_called()
            self.assertEqual(actions.eat(10)["after"], 1)
            consume.assert_called_once_with(run, run.players[0], 1, 10)
            run.server.call.assert_not_called()

    def test_hand_in_all_counts_every_matching_stack(self):
        run = mock.Mock(players=[mock.Mock()])
        run.server.call.return_value = {"slots": [{"item": 3, "count": 2},
                                                 {"item": 5, "count": 9}, {"item": 3, "count": 4}]}
        actions = qcommands.PlayerCommands(run)
        with mock.patch.object(actions, "_slot", return_value=1), mock.patch.object(actions, "hand_in") as give:
            actions.hand_in_all(7, 8, 3)
            give.assert_called_once_with(7, 8, 3, 6)
            with self.assertRaises(SetupError):
                actions.hand_in_all(7, 8, 9)

    def test_request_comparison_ignores_runtime_handle(self):
        observe = play_commands.stable_observation
        for name in ("request", "expect-request"):
            self.assertEqual(observe(name, {"actor": "a", "state": 3}), {"state": 3})

    def test_record_and_replay(self):
        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()):
            path = os.path.join(d, "session.txt")
            result = dict(ok=True, alarms=[], problems=[], bad_exit={}, error=None,
                          observations=[dict(cmd="stick", args=[1, 2, 56]), dict(cmd="position", args=[])])
            with mock.patch.object(play_commands, "preflight"), mock.patch.object(
                play_commands, "run_once", return_value=result
            ) as run:
                argv = ["--interactive", "--record", path, "--game", d, "--seed", d]
                self.assertEqual(play_commands.main(argv), 0)
                with contextlib.redirect_stderr(io.StringIO()):
                    self.assertEqual(play_commands.main(argv), 2)
                run.assert_called_once()
            self.assertEqual(play_commands.load_commands([("file", path), ("do", "repeat 2 position")]),
                             [("stick", [1, 2, 56])] + [("position", [])] * 3)

    def test_interactive_rejects_bad_lines(self):
        stream = io.StringIO("/bad\n/gained 1 2\n/repeat 2 position\n/quit\nbag 1\n")
        with mock.patch.object(sys, "stdin", stream), contextlib.redirect_stdout(io.StringIO()) as log:
            actions = list(play_commands.iter_commands([("settle", [])], True, {}))
        self.assertEqual(actions, [("settle", []), ("position", []), ("position", [])])
        self.assertEqual(log.getvalue().count('"rejected"'), 2)

    def test_release_on_failed_input(self):
        player = mock.Mock()
        player.call.side_effect = [{"active": False}, RuntimeError("lost reply"), {}]
        actions = qcommands.PlayerCommands(mock.Mock(players=[player]))
        with mock.patch.object(actions, "position", return_value={}):
            with self.assertRaisesRegex(RuntimeError, "lost reply"):
                actions.stick(0, 1, 56)
        player.call.assert_called_with("pad.clear")

    def test_busy_pad_left_alone(self):
        player = mock.Mock()
        player.call.return_value = {"active": True}
        actions = qcommands.PlayerCommands(mock.Mock(players=[player]))
        with mock.patch.object(actions, "position", return_value={}):
            with self.assertRaises(SetupError):
                actions.stick(1, 0, 56)
        player.call.assert_called_once_with("pad.state")

    def test_first_difference(self):
        def step(i, cell, x):
            obs = play_commands.stable_observation("position", {"cell": cell, "x": x})
            return dict(step=i, cmd="position", args=[], obs=obs)

        expected = [step(i, [1, 2, 3], 10.5) for i in range(1, 4)]
        actual = [step(i, [1, 2, i + 2], 10.6) for i in range(1, 4)]
        self.assertEqual(play_commands.compare_observations(expected, actual, 1)["step"], 2)
        self.assertIsNone(play_commands.compare_observations(expected[:1], actual[:1], 1))


class _FakeTalkClock:
    def __init__(self) -> None:
        self.now = 100.0

    def monotonic(self) -> float:
        return self.now

    def sleep(self, dt: float) -> None:
        self.now += dt


class _FakeTalkServer:
    def __init__(self, srv_log: list[str], cli_log: list[str] | None = None) -> None:
        self._log = srv_log
        self._cli_log = cli_log

    def alive(self) -> bool:
        return True

    def read_log(self) -> str:
        return "\n".join(self._log)


class _FakeTalkPlayer:
    def __init__(self, cli_log: list[str], on_press: Any) -> None:
        self._log = cli_log
        self._on_press = on_press
        self.presses: list[tuple[str, int]] = []
        self.screen_kind = "talk"

    def running(self) -> bool:
        return True

    def read_log(self) -> str:
        return "\n".join(self._log)

    def press(self, button: str, frames: int = 6) -> None:
        self.presses.append((button, frames))
        self._on_press(button, frames)

    def call(self, method: str, **_kwargs: Any) -> dict[str, Any]:
        if method == "ui.screen":
            return {"kind": self.screen_kind, "cls": 0}
        if method == "wall.violations":
            return {"total": 0}
        return {}


class _FakeTalkPort:
    def __init__(self, player: _FakeTalkPlayer) -> None:
        self.me = player
        self.targeting = mock.Mock(side_effect=[True])

    def press(self, button: str, frames: int = 6) -> None:
        self.me.press(button, frames)


class DialogueChoiceTests(unittest.TestCase):
    def commands(self):
        run = types.SimpleNamespace(server=mock.Mock(), players=[mock.Mock()])
        run.server.call.return_value = {"npcs": [{"chara": 42, "actor_id": 7, "x": 999}]}
        cmds = qcommands.PlayerCommands(run, sleep=lambda _: None)
        cmds.port.tp = mock.Mock()
        return cmds

    def test_follow_syntax_record_and_replay(self):
        steps = play_commands.load_commands([("do", "follow-npc 42\nfollow-npc OFF")])
        self.assertEqual(steps, [("follow-npc", [42]), ("follow-npc", [0])])
        lines = play_commands.recorded_lines([{"cmd": op, "args": args} for op, args in steps])
        self.assertEqual(lines, ["follow-npc 42", "follow-npc off"])
        self.assertEqual(play_commands.load_commands([("do", line) for line in lines]), steps)
        for suffix in ("", "0", "-1", "65536", "on", "off 42"):
            with self.assertRaises(ValueError):
                play_commands.parse_line("follow-npc " + suffix, 1)
        observed = play_commands.stable_observation
        self.assertEqual(observed("follow-npc", {"following": True, "chara": 42, "actor_id": 1}),
                         observed("follow-npc", {"following": True, "chara": 42, "actor_id": 2}))

    def test_follow_refreshes_only_when_needed_and_stops(self):
        cmds = self.commands()
        npc = dict(chara=42, actor_id=7, x=1, y=2, z=3)
        data = {"kind": "none", "active": False, "target_actor_id": 7, "npcs": [npc]}
        cmds.player.call.return_value = data
        cmds.port.tp.side_effect = lambda *args: data.update(target_actor_id=7)
        self.assertTrue(cmds.follow_npc(42)["following"])
        cmds.port.tp.assert_not_called()
        data.update(target_actor_id=0, kind="talk")
        cmds.port.track_resident()
        data.update(kind="none", active=True)
        cmds.port.track_resident()
        cmds.port.tp.assert_not_called()
        npc["x"] = 100
        data.update(active=False)
        self.assertEqual(request_talk.prepare_target(cmds.port, 42), 7)
        cmds.port.tp.assert_called_once_with(100, 2, 88, math.pi)
        cmds.server.console.assert_not_called()
        self.assertFalse(cmds.follow_npc(0)["following"])
        data.update(target_actor_id=0)
        cmds.port.track_resident()
        self.assertEqual(cmds.port.tp.call_count, 1)

    def test_follow_stops_repositioning_when_first_attempt_opens_dialogue(self):
        for required in (True, False):
            cmds = self.commands()
            npc = dict(chara=42, actor_id=7, x=1, y=2, z=3)
            data = {"kind": "none", "active": False, "target_actor_id": 7, "npcs": [npc]}
            cmds.player.call.return_value = data
            cmds.follow_npc(42)
            data.update(target_actor_id=0)
            cmds.port.tp.side_effect = lambda *args: data.update(kind="talk")
            if required:
                with self.assertRaisesRegex(SetupError, "clear screen"):
                    cmds.port.track_resident(required=True)
            else:
                cmds.port.track_resident()
            cmds.port.tp.assert_called_once()
            cmds.player.press.assert_not_called()

    def test_follow_rejects_actor_swap_during_reacquisition(self):
        cmds = self.commands()
        npc = dict(chara=42, actor_id=7, x=1, y=2, z=3)
        data = {"kind": "none", "active": False, "target_actor_id": 7, "npcs": [npc]}
        cmds.player.call.return_value = data
        cmds.follow_npc(42)
        data.update(target_actor_id=0)
        cmds.port.tp.side_effect = lambda *args: cmds.server.call.return_value.update(
            npcs=[dict(npc, actor_id=9)])
        with self.assertRaisesRegex(SetupError, "changed actor"):
            cmds.port.track_resident()
        self.assertEqual(cmds.port.tp.call_count, 1)
        cmds.player.press.assert_not_called()

    def test_follow_idle_worker_stops_before_dispatch_and_propagates_errors(self):
        from threading import Event
        for fail in (False, True):
            started, finished = Event(), Event()

            def maintain(*, stop):
                started.set()
                self.assertTrue(stop.wait(3))
                finished.set()
                if fail:
                    raise SetupError("actor lost")

            def readline():
                self.assertTrue(started.wait(3))
                return "follow-npc off"

            port = types.SimpleNamespace(follow_target=(42, 7), track_resident=maintain)
            with mock.patch.object(sys, "stdin", types.SimpleNamespace(readline=readline)), \
                    mock.patch.object(play_commands, "emit") as emit:
                if fail:
                    with self.assertRaisesRegex(SetupError, "actor lost"):
                        play_commands.read_command(port)
                    self.assertEqual(emit.call_args.args[0]["follow_error"], "actor lost")
                else:
                    self.assertEqual(play_commands.read_command(port), "follow-npc off")
                self.assertTrue(finished.is_set())

    def test_approach_uses_live_client_positions_and_only_moves_player(self):
        self.assertEqual(play_commands.parse_line("approach-npc 42", 1)[1], ("approach-npc", [42]))
        for invalid in (0, 65536):
            with self.assertRaises(ValueError):
                play_commands.parse_line(f"approach-npc {invalid}", 1)
        cmds = self.commands()
        targets = iter([8, 0, 5, 7])
        positions = iter(range(5))

        def probe(method):
            if method == "target":
                return {"target_actor_id": next(targets)}
            self.assertEqual(method, "npcs")
            return {"npcs": [dict(chara=42, actor_id=7, x=next(positions), y=2, z=3)]}

        cmds.player.call.side_effect = probe
        self.assertEqual(cmds.approach_npc(42), {"chara": 42, "actor_id": 7, "setup_only": True})
        self.assertEqual(cmds.port.tp.call_args_list, [
            mock.call(0, 2, 88, math.pi), mock.call(1, 2, -82, 0),
            mock.call(87, 2, 3, -math.pi / 2), mock.call(-82, 2, 3, math.pi / 2)])
        cmds.server.console.assert_not_called()
        cmds.player.press.assert_not_called()

    def test_approach_mismatch_stale_actor_and_bounded_failure(self):
        npc = dict(chara=42, actor_id=7, x=1, y=2, z=3)
        for rows in ([], [npc, npc], [dict(npc, actor_id=8)], [dict(npc, x=float("nan"))]):
            cmds = self.commands()
            cmds.player.call.return_value = {"npcs": rows}
            with self.assertRaises(SetupError):
                cmds.approach_npc(42)
            cmds.port.tp.assert_not_called()
        cmds = self.commands()
        cmds.player.call.return_value = {"npcs": [npc], "target_actor_id": 8}
        with self.assertRaises(SetupError):
            cmds.approach_npc(42)
        self.assertEqual(cmds.port.tp.call_count, 4)
        cmds.server.console.assert_not_called()
        cmds.player.call.return_value["target_actor_id"] = 7
        cmds.server.call.side_effect = [{"npcs": [npc]}] * 2 + [{"npcs": [dict(npc, actor_id=8)]}]
        with self.assertRaisesRegex(SetupError, "changed actor"):
            cmds.approach_npc(42)
        cmds.player.press.assert_not_called()

    def test_request_keeps_target_and_rechecks_before_talk(self):
        for last_actor in (7, 8):
            cmds = self.commands()
            npc = {"chara": 42, "actor_id": 7}
            offer = {"resident": 42, "actor": "0x7", "state": 2}
            cmds.server.read_log.return_value = ""
            cmds.server.call.side_effect = lambda method: (
                {"stage_up": True, "area": 3} if method == "status" else {"npcs": [npc]})
            cmds.player.call.side_effect = [{}, {"target_actor_id": 7}, {"npcs": [npc]},
                                            {"target_actor_id": last_actor}, {"npcs": [npc]}]
            parsed = (81, 3, [], [], 0, 1, 1, 1)
            with (mock.patch.object(request_talk, "_load_case", return_value=({}, parsed)),
                  mock.patch.object(request_talk.common, "slot_of", return_value=1),
                  mock.patch.object(request_talk, "_settle_until_idle", return_value=None),
                  mock.patch.object(request_talk.bot_request, "_query_requests", return_value=(offer, [])),
                  mock.patch.object(request_talk, "_capture_after"),
                  mock.patch.object(request_talk, "drive_talk", return_value={"stop": True}) as drive):
                result = request_talk._run_request(cmds.run, strict_choices=True, sleep=lambda _: None)
            cmds.server.console.assert_not_called()
            if last_actor == 7:
                drive.assert_called_once()
                self.assertEqual(drive.call_args.kwargs["expected_actor"], 7)
            else:
                drive.assert_not_called()
                self.assertIn("selection changed", result["reason"])

    def test_selected_actor_requires_unique_matching_client_resident(self):
        npc = {"chara": 42, "actor_id": 7}
        for rows in ([], [npc, npc], [dict(npc, actor_id=8)]):
            cmds = self.commands()
            cmds.player.call.return_value = {"target_actor_id": 7, "npcs": rows}
            with self.assertRaises(SetupError):
                request_talk.prepare_target(cmds.port, 42)
            cmds.server.console.assert_not_called()
            cmds.player.press.assert_not_called()

    def test_stale_selection_blocks_first_press_and_retry(self):
        for allowed in (0, 1):
            cmds = self.commands()
            clock = _FakeTalkClock()
            cmds.server.read_log.return_value = cmds.player.read_log.return_value = ""
            targets = iter([7] * allowed + [8])

            def probe(method):
                if method == "target":
                    return {"target_actor_id": next(targets), "talk_ready": 0}
                if method == "npcs":
                    return cmds.server.call.return_value
                self.assertEqual(method, "ui.screen")
                return {"kind": "none", "cls": 0}

            cmds.player.call.side_effect = probe
            cmds.port.press = mock.Mock()
            with mock.patch.object(request_talk.time, "monotonic", clock.monotonic), \
                    self.assertRaisesRegex(SetupError, "lost selection"):
                request_talk.drive_talk(cmds.server, cmds.port, slot=1, resident=42,
                                        expected_actor=7, choices=[], talk_s=30, ev={}, sleep=clock.sleep)
            self.assertEqual(cmds.port.press.call_args_list, [mock.call("A", 6)] * allowed)

    def test_target_wait_checks_identity_before_input(self):
        port = self.commands().port
        port.bring = mock.Mock()
        port.press = mock.Mock()
        port.me.call.side_effect = [{"target_actor_id": 8}] * 16 + [{"target_actor_id": 7}, port.server.call.return_value]
        qcommands.request_talk.wait_for_target(port, 42)
        port.bring.assert_called_once_with(42)
        port.press.assert_not_called()
        port.me.call.side_effect = None
        port.me.call.return_value = {"target_actor_id": 0}
        with self.assertRaises(SetupError):
            qcommands.request_talk.wait_for_target(port, 42)
        port.press.assert_not_called()

    def test_server_choices_must_match_prompts_in_sequence_order(self):
        driver = qcommands.request_talk
        server = ('talks: talk 7 choices 2: 1 entries [0x1 "a]b"], cancel index 0\n' * 2
                  + 'talks: talk 7 2 answered after 1.0 s: entry 0')
        client = 'talk: talk 7 choices 1 shown (2 entries, cancel index 1)'
        rows, *_ = driver._collect_choices(7, server, client)
        self.assertEqual([r["seq"] for r in rows], [1, 2])
        self.assertEqual(rows[1]["entries"][0]["text"], "a]b")
        _, error = driver.validate_choices(7, [], [], srv_log=server)
        self.assertIn("missing choice prompts", error)

    def test_unexpected_choice_fails_closed(self):
        with self.assertRaisesRegex(ValueError, "unexpected dialogue choice"):
            play_commands.unexpected_choice({"count": 2})

    def _drive_scripted_talk(
        self,
        *,
        prompts: list[int],
        configured: list[int],
        strict_choices: bool = True,
        server_override: dict[int, int] | None = None,
        omit_server_answer: bool = False,
        defaulted: bool = False,
        req_id: int | None = None,
    ) -> tuple[dict[str, Any] | None, dict[str, Any], list[tuple[str, int]]]:
        clock = _FakeTalkClock()
        srv_log: list[str] = []
        cli_log: list[str] = []
        state = {"started": False, "prompt_idx": 0, "cursor": 0, "done": False}
        server_override = server_override or {}

        def _show_next_prompt_or_finish() -> None:
            idx = state["prompt_idx"]
            if idx < len(prompts):
                seq = idx + 1
                n = prompts[idx]
                entries = ", ".join(f'0x{i + 1:x} "opt{i}"' for i in range(n))
                srv_log.append(
                    f"talks: talk 7 choices {seq}: {n} entries [{entries}], cancel index {n - 1}"
                )
                cli_log.append(
                    f"talk: talk 7 choices {seq} shown ({n} entries, cancel index {n - 1})"
                )
                state["cursor"] = 0
                return
            state["done"] = True
            player.screen_kind = "none"
            if req_id is not None:
                srv_log.append(f"requests: unique request {req_id} changed: state 2 -> 3")
            if defaulted:
                srv_log.append("talks: talk 7 1 answered by default")
                srv_log.append(
                    "talks: talk 7 of slot 1 with creature 42 over after 1.00 s: done; 1 answers, 1 by default"
                )
            else:
                answers = max(1, len(prompts))
                srv_log.append(
                    f"talks: talk 7 of slot 1 with creature 42 over after 1.00 s: done; {answers} answers, 0 by default"
                )

        def on_press(button: str, _frames: int) -> None:
            if not state["started"] and button == "A":
                state["started"] = True
                srv_log.append("talks: talk 7 started: slot 1 with creature 42, event 100, scene 200")
                _show_next_prompt_or_finish()
                return
            if state["done"]:
                return
            if button == "DOWN":
                state["cursor"] += 1
            elif button == "A":
                seq = state["prompt_idx"] + 1
                picked = state["cursor"]
                cli_log.append(f"talk: talk 7 choices {seq}: picked text 0x1 index {picked}")
                if not omit_server_answer:
                    srv_pick = server_override.get(seq, picked)
                    srv_log.append(f"talks: talk 7 {seq} answered after 0.50 s: entry {srv_pick}")
                state["prompt_idx"] += 1
                _show_next_prompt_or_finish()

        server = _FakeTalkServer(srv_log, cli_log)
        player = _FakeTalkPlayer(cli_log, on_press)
        port = _FakeTalkPort(player)
        ev: dict[str, Any] = {}
        with mock.patch.object(request_talk.time, "monotonic", clock.monotonic):
            err = request_talk.drive_talk(
                server,
                port,
                slot=1,
                resident=42,
                expected_actor=7,
                choices=configured,
                talk_s=30.0,
                ev=ev,
                req_id=req_id,
                strict_choices=strict_choices,
                sleep=clock.sleep,
            )
        return err, ev, player.presses

    def test_parse_and_load_choice_commands(self) -> None:
        self.assertEqual(play_commands.parse_line("/choice 0", 1)[1], ("choice", [0]))
        self.assertEqual(play_commands.parse_line("choice 255", 2)[1], ("choice", [255]))
        for bad in ("choice", "choice -1", "choice 256", "choice 1 2", "choice a"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                play_commands.parse_line(bad, 1)

        for target in ("talk 42", "accept 81", "hand-in 81 42 10 2", "hand-in-all 81 42 10", "show-item 81 42 10"):
            with self.subTest(target=target):
                steps = play_commands.load_commands([("do", f"/choice 1\n/{target}")])
                self.assertEqual(steps[0], ("choice", [1]))
                self.assertEqual(steps[1][0], target.split()[0])

        for trailing in ("choice 1", "choice 1\nposition", "choice 0\ntalk 42\nchoice 1"):
            with self.subTest(trailing=trailing), self.assertRaisesRegex(ValueError, "unused dialogue choice"):
                play_commands.load_commands([("do", trailing)])

        self.assertEqual(
            play_commands.load_commands([("do", "choice 1")], allow_trailing_choices=True),
            [("choice", [1])],
        )

        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(play_commands.main(["--plan", "--do", "choice 1"]), 2)
        self.assertIn("unused dialogue choice", err.getvalue())

    def test_drive_talk_explicit_implicit_validation_and_existing_scenario_preserved(self) -> None:
        # Explicit choice 1 presses DOWN once then A, confirmed by server.
        err, ev, presses = self._drive_scripted_talk(prompts=[2], configured=[1])
        self.assertIsNone(err)
        self.assertEqual(ev["picked_choices"], [1])
        self.assertEqual([b for b, _ in presses], ["A", "DOWN", "A"])

        # Implicit choices (none configured) pick 0 for each prompt and record them.
        err, ev, presses = self._drive_scripted_talk(prompts=[2, 3], configured=[])
        self.assertIsNone(err)
        self.assertEqual(ev["picked_choices"], [0, 0])
        self.assertEqual([b for b, _ in presses], ["A", "A", "A"])

        # Partial explicit + implicit records both actual choices.
        err, ev, presses = self._drive_scripted_talk(prompts=[2, 2], configured=[1])
        self.assertIsNone(err)
        self.assertEqual(ev["picked_choices"], [1, 0])
        self.assertEqual([b for b, _ in presses], ["A", "DOWN", "A", "A"])

        # Unused choice rejected in strict mode.
        err, _, _ = self._drive_scripted_talk(prompts=[2], configured=[1, 0], strict_choices=True)
        self.assertIsNotNone(err)
        self.assertIn("unused dialogue choice", err["reason"])

        # Existing request_talk scenario (strict_choices=False) preserved.
        err, ev, _ = self._drive_scripted_talk(
            prompts=[2], configured=[1, 0], strict_choices=False, req_id=81
        )
        self.assertIsNone(err)
        self.assertEqual(ev["picked_choices"], [1])

        # Server pick mismatch rejected.
        err, _, _ = self._drive_scripted_talk(
            prompts=[2], configured=[1], server_override={1: 0}, strict_choices=True
        )
        self.assertIsNotNone(err)
        self.assertIn("mismatch", err["reason"])

        # Client-only pick without server answer rejected for clean server proof.
        err, _, _ = self._drive_scripted_talk(
            prompts=[2], configured=[0], omit_server_answer=True, strict_choices=True
        )
        self.assertIsNotNone(err)
        self.assertIn("unconfirmed or invalid server pick", err["reason"])

        # Out-of-range choice rejected before pressing.
        err, _, presses = self._drive_scripted_talk(prompts=[2], configured=[2], strict_choices=True)
        self.assertIsNotNone(err)
        self.assertIn("out of range", err["reason"])
        self.assertEqual([b for b, _ in presses], ["A"])

        # Default answers rejected.
        err, _, _ = self._drive_scripted_talk(prompts=[], configured=[], defaulted=True)
        self.assertIsNotNone(err)
        self.assertIn("default", err["reason"])

    def test_player_commands_choice_talk_accept_and_hand_in(self) -> None:
        run = types.SimpleNamespace(
            server=mock.Mock(alive=lambda: True, read_log=lambda: ""),
            players=[mock.Mock(running=lambda: True)],
        )
        cmds = qcommands.PlayerCommands(run, sleep=lambda _: None)
        run.server.call.return_value = {"npcs": [{"chara": 42, "actor_id": 7}]}
        run.players[0].call.return_value = {"target_actor_id": 8}
        self.assertEqual(cmds.choice(1), {"choice": 1, "queued": [1]})
        self.assertEqual(cmds.pending_choices(), [1])

        # talk consumes queued choices via request_talk.drive_talk(..., strict_choices=True).
        def fake_drive(_server, _port, *, choices, ev, strict_choices, **_kw):
            self.assertEqual(choices, [1])
            self.assertTrue(strict_choices)
            ev.update({
                "talk_id": 7, "event": 100, "scene": 200,
                "talk_end": "done", "answers": 2, "by_default": 0,
                "picked_choices": [1],
            })
            return None

        with mock.patch.object(cmds, "_slot", return_value=1), \
                mock.patch.object(cmds.port, "bring") as bring, \
                mock.patch.object(request_talk, "wait_for_target"), \
                mock.patch.object(request_talk, "drive_talk", side_effect=fake_drive), \
                mock.patch.object(request_talk, "_settle_until_idle", return_value=None):
            res = cmds.talk(42)
        bring.assert_called_once_with(42)
        self.assertEqual(res["choices"], [1])
        self.assertEqual(cmds.pending_choices(), [])

        # accept passes queued choices and strict_choices=True to _run_request.
        cmds.choice(2)
        ok_accept = {
            "status": "observed",
            "reason": "ok",
            "evidence": {
                "slot": 1, "resident": 42, "actor": "0x1", "talk_id": 8,
                "event": 101, "scene": 201, "talk_end": "done", "answers": 2,
                "by_default": 0, "picked_choices": [2, 0],
                "request_before": {"state": 2}, "request_after": {"state": 3},
                "port_alarms": [],
            },
        }
        with mock.patch.object(request_talk, "_run_request", return_value=ok_accept) as run_req:
            acc = cmds.accept(81)
        run_req.assert_called_once_with(
            run, case={"kind": "request", "request": 81, "choices": [2]},
            strict_choices=True, sleep=cmds._sleep,
        )
        self.assertEqual(acc["choices"], [2, 0])
        self.assertEqual(cmds.pending_choices(), [])

        # Unused choice failure raises ActError and leaves queue empty.
        cmds.choice(1)
        fail_accept = {"status": "failed", "reason": "unused dialogue choice(s)", "evidence": {}}
        with mock.patch.object(request_talk, "_run_request", return_value=fail_accept):
            with self.assertRaisesRegex(ActError, "unused dialogue choice"):
                cmds.accept(81)
        self.assertEqual(cmds.pending_choices(), [])

        # hand_in preserves choices returned by talk.
        run.server.read_log = mock.Mock(side_effect=[
            "",
            "talks: talk 9 started: slot 1 with creature 42, event 102, scene 202\n"
            "requests: unique request 81 changed: state 4 -> 5\n",
        ])
        with mock.patch.object(cmds, "_slot", return_value=1), \
                mock.patch.object(
                    qcommands.bot_request, "_query_requests",
                    side_effect=[({"state": 4, "resident": 42, "actor": "0x1"}, []), (None, [])],
                ), \
                mock.patch.object(request_talk, "_find_live_actor", return_value={"chara": 42}), \
                mock.patch.object(qcommands.common, "bag_count", side_effect=[3, 1]), \
                mock.patch.object(
                    cmds, "talk",
                    return_value={
                        "talk_id": 9, "event": 102, "scene": 202,
                        "end": "done", "answers": 2, "by_default": 0, "choices": [1],
                    },
                ):
            hi = cmds.hand_in(81, 42, 10, 2)
        self.assertEqual(hi["choices"], [1])

    def test_recorded_lines_and_replay_roundtrip(self) -> None:
        observations = [
            {"cmd": "position", "args": [], "obs": {"cell": [1, 2, 3]}},
            {"cmd": "talk", "args": [42], "obs": {"chara": 42, "choices": [0, 0]}},
            {"cmd": "choice", "args": [1], "obs": {"choice": 1, "queued": [1]}},
            {"cmd": "accept", "args": [81], "obs": {"request": 81, "choices": [1, 0]}},
            {"cmd": "talk", "args": [43], "obs": {"chara": 43, "choices": []}},
            {"cmd": "hand-in", "args": [81, 42, 10, 2], "obs": {"request": 81, "choices": [1]}},
            {"cmd": "show-item", "args": [82, 42, 11], "obs": {"request": 82, "choices": [0, 1]}},
        ]
        lines = play_commands.recorded_lines(observations)
        self.assertEqual(lines, [
            "position",
            "choice 0",
            "choice 0",
            "talk 42",
            "choice 1",
            "choice 0",
            "accept 81",
            "talk 43",
            "choice 1",
            "hand-in 81 42 10 2",
            "choice 0",
            "choice 1",
            "show-item 82 42 11",
        ])

        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()):
            path = os.path.join(d, "recorded.txt")
            result = dict(ok=True, alarms=[], problems=[], bad_exit={}, error=None, observations=observations)
            with mock.patch.object(play_commands, "preflight"), \
                    mock.patch.object(play_commands, "run_once", return_value=result):
                rc = play_commands.main(["--interactive", "--record", path, "--game", d, "--seed", d])
            self.assertEqual(rc, 0)
            replayed = play_commands.load_commands([("file", path)])
        self.assertEqual(replayed, [
            ("position", []),
            ("choice", [0]), ("choice", [0]), ("talk", [42]),
            ("choice", [1]), ("choice", [0]), ("accept", [81]),
            ("talk", [43]),
            ("choice", [1]), ("hand-in", [81, 42, 10, 2]),
            ("choice", [0]), ("choice", [1]), ("show-item", [82, 42, 11]),
        ])

    def test_run_once_rejects_unused_trailing_choice_and_does_not_record(self) -> None:
        class _FakeRun:
            def __init__(self, *_a, **_kw) -> None:
                self.server = mock.Mock(alive=lambda: True)
                self.players = [mock.Mock(running=lambda: True)]
                self.problems: list[str] = []
                self.exit_codes: dict[str, int] = {}

            def __enter__(self) -> "_FakeRun":
                return self

            def __exit__(self, *_a: Any) -> None:
                return None

            def alarms(self) -> list[str]:
                return []

        with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()):
            rec = os.path.join(d, "unused.txt")
            stream = io.StringIO("/choice 1\n/quit\n")
            with mock.patch.object(play_commands, "preflight"), \
                    mock.patch.object(play_commands, "CoopRun", _FakeRun), \
                    mock.patch.object(sys, "stdin", stream):
                rc = play_commands.main(["--interactive", "--record", rec, "--game", d, "--seed", d])
            self.assertEqual(rc, 1)
            self.assertFalse(os.path.exists(rec))

    def test_repeat_comparison_detects_choice_mismatch(self) -> None:
        obs1 = play_commands.stable_observation(
            "talk", {"chara": 42, "event": 1, "scene": 2, "end": "done", "answers": 2, "by_default": 0, "choices": [1]}
        )
        obs2 = play_commands.stable_observation(
            "talk", {"chara": 42, "event": 1, "scene": 2, "end": "done", "answers": 2, "by_default": 0, "choices": [0]}
        )
        diff = play_commands.compare_observations(
            [{"step": 1, "cmd": "talk", "args": [42], "obs": obs1}],
            [{"step": 1, "cmd": "talk", "args": [42], "obs": obs2}],
            1,
        )
        self.assertIsNotNone(diff)
        self.assertEqual(diff["expected"]["choices"], [1])
        self.assertEqual(diff["observed"]["choices"], [0])


class SetupItemAndShowItemTests(unittest.TestCase):
    def test_parse_setup_item_and_show_item_bounds(self) -> None:
        self.assertEqual(play_commands.parse_line("/setup-item 10 2", 1)[1], ("setup-item", [10, 2]))
        self.assertEqual(play_commands.parse_line("setup-item 65535 99", 2)[1], ("setup-item", [65535, 99]))
        self.assertEqual(play_commands.parse_line("/show-item 81 42 10", 3)[1], ("show-item", [81, 42, 10]))
        for bad in (
            "setup-item 0 1",
            "setup-item 1 0",
            "setup-item 1 100",
            "setup-item 1",
            "setup-item 1 2 3",
            "show-item 0 42 10",
            "show-item 81 0 10",
            "show-item 81 42 0",
            "show-item 81 42",
            "show-item 81 42 10 1",
        ):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                play_commands.parse_line(bad, 1)

    def test_setup_item_uses_port_give_checks_exact_delta_and_marks_setup_only(self) -> None:
        run = types.SimpleNamespace(
            server=mock.Mock(alive=lambda: True),
            players=[mock.Mock(running=lambda: True)],
        )
        cmds = qcommands.PlayerCommands(run, sleep=lambda _: None)

        with mock.patch.object(cmds, "_slot", return_value=1), \
                mock.patch.object(cmds.port, "give") as give, \
                mock.patch.object(qcommands.common, "bag_count", side_effect=[3, 5]):
            res = cmds.setup_item(10, 2)
        give.assert_called_once_with(10, 2)
        self.assertEqual(
            res,
            {"slot": 1, "item": 10, "count": 2, "before": 3, "after": 5, "delta": 2, "setup_only": True},
        )
        self.assertEqual(
            play_commands.stable_observation("setup-item", res),
            {"item": 10, "count": 2, "before": 3, "after": 5, "delta": 2, "setup_only": True},
        )

        # Under-grant and over-grant both fail with SetupError.
        for pair in ([3, 4], [3, 6], [3, 3]):
            with self.subTest(pair=pair), \
                    mock.patch.object(cmds, "_slot", return_value=1), \
                    mock.patch.object(cmds.port, "give"), \
                    mock.patch.object(qcommands.common, "bag_count", side_effect=pair):
                with self.assertRaisesRegex(SetupError, "expected exact 2"):
                    cmds.setup_item(10, 2)

    def test_setup_item_does_not_count_toward_active_marks(self) -> None:
        counts = {10: 5, 20: 1}
        run = types.SimpleNamespace(players=[object()])
        common = types.SimpleNamespace(
            slot_of=lambda _p: 1,
            bag_count=lambda _run, _slot, item: counts[item],
        )

        def fake_setup_item(item: int, count: int) -> dict[str, Any]:
            before = counts[item]
            counts[item] = before + count
            return {
                "slot": 1, "item": item, "count": count,
                "before": before, "after": counts[item], "delta": count,
                "setup_only": True,
            }

        cmds = mock.Mock()
        cmds.setup_item.side_effect = fake_setup_item
        marks: dict[int, int] = {}

        # setup-item before mark does not create a mark.
        play_commands.run_step(run, cmds, common, marks, "setup-item", [10, 1])
        self.assertNotIn(10, marks)
        self.assertEqual(counts[10], 6)

        # Active mark on 10 does not count subsequent setup-item gains on 10.
        play_commands.run_step(run, cmds, common, marks, "mark", [10])
        self.assertEqual(marks[10], 6)
        play_commands.run_step(run, cmds, common, marks, "setup-item", [10, 2])
        self.assertEqual(counts[10], 8)
        with self.assertRaises(Failure):
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 2])
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 0])["delta"],
            0,
        )

        # Unrelated setup-item leaves mark on 10 intact; real gameplay gain is still counted.
        play_commands.run_step(run, cmds, common, marks, "setup-item", [20, 3])
        counts[10] += 1
        self.assertEqual(
            play_commands.run_step(run, cmds, common, marks, "gained", [10, 1])["delta"],
            1,
        )

    def test_summary_and_plan_note_setup_only_item_grants(self) -> None:
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            play_commands.print_summary(
                [{"run": 1, "ok": True, "observations": [{"cmd": "position", "args": [], "obs": {}}]}],
                1,
                None,
            )
        self.assertEqual(buf.getvalue().strip(), "SUMMARY: 1/1 run(s) passed without a picture")

        buf2 = io.StringIO()
        with contextlib.redirect_stdout(buf2):
            play_commands.print_summary(
                [{
                    "run": 1,
                    "ok": True,
                    "observations": [
                        {"cmd": "setup-item", "args": [10, 2], "obs": {"setup_only": True}},
                    ],
                }],
                1,
                None,
            )
        self.assertIn("setup-only item grants used; not acquisition proof", buf2.getvalue())

        plan_out = io.StringIO()
        with contextlib.redirect_stdout(plan_out):
            rc = play_commands.main(["--plan", "--do", "setup-item 10 2"])
        self.assertEqual(rc, 0)
        self.assertIn("setup-only item grants", plan_out.getvalue())

    def test_show_item_reuses_hand_in_without_consuming_and_preserves_proofs(self) -> None:
        run = types.SimpleNamespace(
            server=mock.Mock(alive=lambda: True),
            players=[mock.Mock(running=lambda: True)],
        )
        cmds = qcommands.PlayerCommands(run, sleep=lambda _: None)

        # Success: >=1 before, unchanged after, 4 -> 5 observed, unlisted after, choices preserved.
        run.server.read_log = mock.Mock(side_effect=[
            "",
            "talks: talk 11 started: slot 1 with creature 42, event 105, scene 205\n"
            "requests: unique request 81 changed: state 4 -> 5\n",
        ])
        with mock.patch.object(cmds, "_slot", return_value=1), \
                mock.patch.object(
                    qcommands.bot_request, "_query_requests",
                    side_effect=[({"state": 4, "resident": 42, "actor": "0x1"}, []), (None, [])],
                ), \
                mock.patch.object(request_talk, "_find_live_actor", return_value={"chara": 42}), \
                mock.patch.object(qcommands.common, "bag_count", side_effect=[3, 3]), \
                mock.patch.object(
                    cmds, "talk",
                    return_value={
                        "talk_id": 11, "event": 105, "scene": 205,
                        "end": "done", "answers": 2, "by_default": 0, "choices": [1],
                    },
                ):
            res = cmds.show_item(81, 42, 10)
        self.assertEqual(res["bag_before"], 3)
        self.assertEqual(res["bag_after"], 3)
        self.assertEqual(res["lost"], 0)
        self.assertEqual(res["count"], 0)
        self.assertFalse(res["consume"])
        self.assertEqual(res["before"], 4)
        self.assertEqual(res["after"], 5)
        self.assertEqual(res["choices"], [1])
        obs = play_commands.stable_observation("show-item", res)
        self.assertFalse(obs["consume"])
        self.assertEqual(obs["lost"], 0)
        self.assertEqual(obs["choices"], [1])

        # Fails with SetupError if bag_before == 0 (never talks).
        with mock.patch.object(cmds, "_slot", return_value=1), \
                mock.patch.object(
                    qcommands.bot_request, "_query_requests",
                    return_value=({"state": 4, "resident": 42, "actor": "0x1"}, []),
                ), \
                mock.patch.object(request_talk, "_find_live_actor", return_value={"chara": 42}), \
                mock.patch.object(qcommands.common, "bag_count", return_value=0), \
                mock.patch.object(cmds, "talk") as talk_mock:
            with self.assertRaisesRegex(SetupError, "need at least 1"):
                cmds.show_item(81, 42, 10)
            talk_mock.assert_not_called()

        # Fails with ActError if item count changes (consumed or increased) during show-item.
        for after_count in (2, 4):
            clock = _FakeTalkClock()
            run.server.read_log = mock.Mock(
                side_effect=lambda: (
                    ""
                    if clock.now == 100.0
                    else (
                        "talks: talk 12 started: slot 1 with creature 42, event 106, scene 206\n"
                        "requests: unique request 81 changed: state 4 -> 5\n"
                    )
                )
            )
            with self.subTest(after_count=after_count), \
                    mock.patch.object(qcommands.time, "monotonic", clock.monotonic), \
                    mock.patch.object(cmds, "_sleep", clock.sleep), \
                    mock.patch.object(cmds, "_slot", return_value=1), \
                    mock.patch.object(
                        qcommands.bot_request, "_query_requests",
                        side_effect=lambda _s, _r: (
                            ({"state": 4, "resident": 42, "actor": "0x1"}, [])
                            if clock.now == 100.0
                            else (None, [])
                        ),
                    ), \
                    mock.patch.object(request_talk, "_find_live_actor", return_value={"chara": 42}), \
                    mock.patch.object(
                        qcommands.common, "bag_count",
                        side_effect=lambda _r, _s, _i: 3 if clock.now == 100.0 else after_count,
                    ), \
                    mock.patch.object(
                        cmds, "talk",
                        side_effect=lambda _c, *, expected_actor: (
                            setattr(clock, "now", 101.0)
                            or {
                                "talk_id": 12, "event": 106, "scene": 206,
                                "end": "done", "answers": 1, "by_default": 0, "choices": [],
                            }
                        ),
                    ):
                with self.assertRaisesRegex(ActError, "count changed during show-item"):
                    cmds.show_item(81, 42, 10)


class AskChoicesTests(unittest.TestCase):
    def _drive_with_picker(
        self,
        *,
        prompts: list[int],
        configured: list[int],
        stdin_text: str,
        server_override: dict[int, int] | None = None,
        req_id: int | None = None,
    ) -> tuple[dict[str, Any] | None, dict[str, Any], list[tuple[str, int]], list[dict[str, Any]]]:
        clock = _FakeTalkClock()
        srv_log: list[str] = []
        cli_log: list[str] = []
        state = {"started": False, "prompt_idx": 0, "cursor": 0, "done": False}
        server_override = server_override or {}

        def _show_next_prompt_or_finish() -> None:
            idx = state["prompt_idx"]
            if idx < len(prompts):
                seq = idx + 1
                n = prompts[idx]
                entries = ", ".join(f'0x{i + 1:x} "opt{seq}_{i}"' for i in range(n))
                srv_log.append(
                    f"talks: talk 7 choices {seq}: {n} entries [{entries}], cancel index {n - 1}"
                )
                cli_log.append(
                    f"talk: talk 7 choices {seq} shown ({n} entries, cancel index {n - 1})"
                )
                state["cursor"] = 0
                return
            state["done"] = True
            player.screen_kind = "none"
            if req_id is not None:
                srv_log.append(f"requests: unique request {req_id} changed: state 2 -> 3")
            answers = max(1, len(prompts))
            srv_log.append(
                f"talks: talk 7 of slot 1 with creature 42 over after 1.00 s: done; {answers} answers, 0 by default"
            )

        def on_press(button: str, _frames: int) -> None:
            if not state["started"] and button == "A":
                state["started"] = True
                srv_log.append("talks: talk 7 started: slot 1 with creature 42, event 100, scene 200")
                _show_next_prompt_or_finish()
                return
            if state["done"]:
                return
            if button == "DOWN":
                state["cursor"] += 1
            elif button == "A":
                seq = state["prompt_idx"] + 1
                picked = state["cursor"]
                cli_log.append(f"talk: talk 7 choices {seq}: picked text 0x1 index {picked}")
                srv_pick = server_override.get(seq, picked)
                srv_log.append(f"talks: talk 7 {seq} answered after 0.50 s: entry {srv_pick}")
                state["prompt_idx"] += 1
                _show_next_prompt_or_finish()

        server = _FakeTalkServer(srv_log, cli_log)
        player = _FakeTalkPlayer(cli_log, on_press)
        port = _FakeTalkPort(player)
        ev: dict[str, Any] = {}
        out = io.StringIO()
        with mock.patch.object(request_talk.time, "monotonic", clock.monotonic), \
                mock.patch.object(sys, "stdin", io.StringIO(stdin_text)), \
                contextlib.redirect_stdout(out):
            err = request_talk.drive_talk(
                server,
                port,
                slot=1,
                resident=42,
                expected_actor=7,
                choices=configured,
                talk_s=30.0,
                ev=ev,
                req_id=req_id,
                strict_choices=True,
                choice_picker=play_commands.ask_dialogue_choice,
                sleep=clock.sleep,
            )
        emitted = [json.loads(line) for line in out.getvalue().splitlines() if line.strip()]
        return err, ev, player.presses, emitted

    def test_cli_flag_validation(self) -> None:
        args = play_commands.parse_args(
            ["--do", "talk 42", "--ask-choices", "--game", "g", "--seed", "s"]
        )
        self.assertTrue(args.ask_choices)
        for bad_argv in (
            ["--plan", "--do", "talk 42", "--ask-choices"],
            ["--do", "talk 42", "--ask-choices", "--repeat", "2", "--game", "g", "--seed", "s"],
        ):
            with self.subTest(argv=bad_argv):
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
                    play_commands.parse_args(bad_argv)
                self.assertEqual(cm.exception.code, 2)

    def test_parse_choice_reply_formats_and_bounds(self) -> None:
        self.assertEqual(play_commands.parse_choice_reply("0\n", 3), 0)
        self.assertEqual(play_commands.parse_choice_reply(" 2 # comment\n", 3), 2)
        self.assertEqual(play_commands.parse_choice_reply("/choice 1\n", 3), 1)
        self.assertEqual(play_commands.parse_choice_reply("CHOICE 0\n", 3), 0)
        for bad in ("", "   # only comment", "-1", "3", "abc", "/choice 3", "/choice -1", "/talk 1", "1 2"):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                play_commands.parse_choice_reply(bad, 3)

    def test_drive_talk_prompts_validates_preserves_queued_and_checks_server(self) -> None:
        # First prompt uses queued choice 1 without prompting; second prompts stdin, rejects bad lines,
        # accepts /choice 2, sends DOWN+DOWN+A, and confirms on server.
        err, ev, presses, emitted = self._drive_with_picker(
            prompts=[2, 3],
            configured=[1],
            stdin_text="bad\n9\n/choice 2\n",
        )
        self.assertIsNone(err)
        self.assertEqual(ev["picked_choices"], [1, 2])
        self.assertEqual([b for b, _ in presses], ["A", "DOWN", "A", "DOWN", "DOWN", "A"])
        self.assertEqual(len(emitted), 3)
        prompt = emitted[0]
        self.assertTrue(prompt["choice_prompt"])
        self.assertEqual(prompt["talk_id"], 7)
        self.assertEqual(prompt["seq"], 2)
        self.assertEqual(prompt["count"], 3)
        self.assertEqual(
            prompt["options"],
            [
                {"index": 0, "label": "opt2_0", "id": 1},
                {"index": 1, "label": "opt2_1", "id": 2},
                {"index": 2, "label": "opt2_2", "id": 3},
            ],
        )
        self.assertIn("rejected", emitted[1])
        self.assertIn("rejected", emitted[2])

        # Server mismatch on interactively picked choice fails validation.
        err, _, _, _ = self._drive_with_picker(
            prompts=[3],
            configured=[],
            stdin_text="2\n",
            server_override={1: 0},
        )
        self.assertIsNotNone(err)
        self.assertIn("mismatch", err["reason"])

    def test_drive_talk_fails_on_eof_without_silent_first_option(self) -> None:
        err, ev, presses, emitted = self._drive_with_picker(
            prompts=[2],
            configured=[],
            stdin_text="",
        )
        self.assertIsNotNone(err)
        self.assertIn("EOF", err["reason"])
        # Only the initial A to start talk; never pressed A for the choice prompt.
        self.assertEqual([b for b, _ in presses], ["A"])
        self.assertEqual(len(emitted), 1)
        self.assertTrue(emitted[0]["choice_prompt"])
        self.assertEqual(ev["picked_choices"], [])

    def test_player_commands_wires_choice_picker_and_record_preserves_picks(self) -> None:
        run = types.SimpleNamespace(
            server=mock.Mock(alive=lambda: True, read_log=lambda: ""),
            players=[mock.Mock(running=lambda: True)],
        )
        picker = mock.Mock(return_value=1)
        run.server.call.return_value = {"npcs": [{"chara": 42, "actor_id": 7}]}
        run.players[0].call.return_value = {"target_actor_id": 7, **run.server.call.return_value}
        cmds = qcommands.PlayerCommands(run, sleep=lambda _: None, choice_picker=picker)

        def fake_drive(_server, _port, *, choice_picker=None, ev, **_kw):
            self.assertIs(choice_picker, picker)
            ev.update({
                "talk_id": 7, "event": 100, "scene": 200,
                "talk_end": "done", "answers": 1, "by_default": 0,
                "picked_choices": [1],
            })
            return None

        with mock.patch.object(cmds, "_slot", return_value=1), \
                mock.patch.object(cmds.port, "bring") as bring, \
                mock.patch.object(qcommands.request_talk, "wait_for_target"), \
                mock.patch.object(request_talk, "drive_talk", side_effect=fake_drive), \
                mock.patch.object(request_talk, "_settle_until_idle", return_value=None):
            res = cmds.talk(42)
        bring.assert_not_called()
        self.assertEqual(res["choices"], [1])

        ok_accept = {
            "status": "observed",
            "reason": "ok",
            "evidence": {
                "slot": 1, "resident": 42, "actor": "0x1", "talk_id": 8,
                "event": 101, "scene": 201, "talk_end": "done", "answers": 1,
                "by_default": 0, "picked_choices": [2],
                "request_before": {"state": 2}, "request_after": {"state": 3},
                "port_alarms": [],
            },
        }
        with mock.patch.object(request_talk, "_run_request", return_value=ok_accept) as run_req:
            acc = cmds.accept(81)
        run_req.assert_called_once_with(
            run,
            case={"kind": "request", "request": 81},
            strict_choices=True,
            choice_picker=picker,
            sleep=cmds._sleep,
        )
        self.assertEqual(acc["choices"], [2])

        # Recorded lines from an --ask-choices run replay with explicit choice commands.
        obs = [
            {"cmd": "talk", "args": [42], "obs": play_commands.stable_observation("talk", res)},
            {"cmd": "accept", "args": [81], "obs": play_commands.stable_observation("accept", acc)},
        ]
        self.assertEqual(
            play_commands.recorded_lines(obs),
            ["choice 1", "talk 42", "choice 2", "accept 81"],
        )


if __name__ == "__main__":
    unittest.main()
