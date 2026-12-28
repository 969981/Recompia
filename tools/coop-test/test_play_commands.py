#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for play_commands.py and quests/commands.py:
python -B -m unittest tools/coop-test/test_play_commands.py
"""
from __future__ import annotations

import contextlib
import io
import json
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
from quests.errors import SetupError  # noqa: E402


class PlayCommandsParserTests(unittest.TestCase):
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


if __name__ == "__main__":
    unittest.main()
