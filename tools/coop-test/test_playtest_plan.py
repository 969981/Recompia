#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest.py --plan mode:
python -B -m unittest tools/coop-test/test_playtest_plan.py
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import playtest  # noqa: E402


def _run_cli(argv: list[str], *, env_clear: bool = True) -> tuple[int, str, str]:
    out = io.StringIO()
    err = io.StringIO()
    env_patch = (
        mock.patch.dict(os.environ, {}, clear=False)
        if not env_clear
        else mock.patch.dict(
            os.environ,
            {k: v for k, v in os.environ.items() if k not in ("COOP_TEST_GAME", "COOP_TEST_SEED", "COOP_TEST_BOT")},
            clear=True,
        )
    )
    with env_patch, contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        rc = playtest.main(argv)
    return rc, out.getvalue(), err.getvalue()


class PlaytestPlanTests(unittest.TestCase):
    def test_plan_no_game_seed_no_launch_no_preflight_no_temp_or_out_writes(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-plan-parent-") as parent:
            unused_out = os.path.join(parent, "should-not-exist")
            with (
                mock.patch.object(playtest, "run_suite", side_effect=AssertionError("run_suite must not run")),
                mock.patch.object(playtest, "preflight", side_effect=AssertionError("preflight must not run")),
                mock.patch.object(playtest, "find_bot", side_effect=AssertionError("find_bot must not run")),
                mock.patch.object(playtest, "CoopRun", side_effect=AssertionError("CoopRun must not run")),
                mock.patch.object(playtest, "BotProcess", side_effect=AssertionError("BotProcess must not run")),
                mock.patch.object(playtest.bot_probe, "run_case", side_effect=AssertionError("run_case must not run")),
                mock.patch.object(playtest, "_reserve_out_dir", side_effect=AssertionError("_reserve_out_dir must not run")),
                mock.patch.object(playtest.tempfile, "TemporaryDirectory", side_effect=AssertionError("TemporaryDirectory must not run")),
                mock.patch.object(playtest.tempfile, "mkdtemp", side_effect=AssertionError("mkdtemp must not run")),
            ):
                rc_txt, stdout_txt, stderr_txt = _run_cli(["--plan", "--players", "2", "--out", unused_out])
                rc_json, stdout_json, stderr_json = _run_cli(["--plan", "--players", "2", "--out", unused_out, "--json"])

            self.assertEqual(rc_txt, 0)
            self.assertEqual(stderr_txt, "")
            self.assertEqual(rc_json, 0)
            self.assertEqual(stderr_json, "")
            self.assertFalse(os.path.exists(unused_out))

        lines = stdout_txt.splitlines()
        self.assertIn("plan only", lines[0].lower())
        self.assertIn("no tests run", lines[0].lower())
        self.assertIn("retries excluded", lines[0].lower())
        self.assertIn("2 initial server starts", lines[1])
        self.assertIn("area 0 | bots 2 | waves: [world, movement]", stdout_txt)
        self.assertIn("area 2 | bots 1 | waves: [quest-214]", stdout_txt)

        plan = json.loads(stdout_json)
        self.assertEqual(plan["mode"], "plan")
        self.assertTrue(plan["plan_only"])
        self.assertFalse(plan["tests_run"])
        self.assertFalse(plan["retries_included"])
        self.assertEqual(plan["players"], 2)
        self.assertEqual(plan["cases"], 3)
        self.assertEqual(plan["initial_server_starts"], 2)
        self.assertEqual(
            plan["servers"],
            [
                {"server": 1, "label": "group-1", "area": 0, "bots": 2, "waves": [["world", "movement"]]},
                {"server": 2, "label": "group-2", "area": 2, "bots": 1, "waves": [["quest-214"]]},
            ],
        )

    def test_plan_mixed_request_trip_and_compatible_waves(self) -> None:
        cases = [
            {"name": "w1", "kind": "world", "area": 0, "resources": ["r1"]},
            {"name": "req1", "kind": "request", "area": 0, "request": 1, "resources": []},
            {"name": "m1", "kind": "movement", "area": 0, "resources": ["r2"]},
            {"name": "trip1", "kind": "trip", "area": 0, "resources": []},
            {"name": "w2", "kind": "world", "area": 0, "resources": ["r1"]},
            {"name": "m2", "kind": "movement", "area": 0, "resources": [], "read_only": False},
            {"name": "q214", "kind": "quest", "area": 0, "quest": 214, "resources": ["quest"]},
            {"name": "w3", "kind": "world", "area": 2, "resources": []},
        ]
        cases_json = json.dumps(cases)

        rc_json, stdout_json, _ = _run_cli(["--plan", "--players", "3", "--cases", cases_json, "--json"])
        self.assertEqual(rc_json, 0)
        plan = json.loads(stdout_json)
        self.assertEqual(plan["initial_server_starts"], 4)
        self.assertEqual(plan["cases"], 8)
        self.assertEqual(plan["players"], 3)
        self.assertEqual(
            plan["servers"],
            [
                {
                    "server": 1,
                    "label": "group-1",
                    "area": 0,
                    "bots": 2,
                    "waves": [["w1", "m1"], ["w2"], ["m2"], ["q214"]],
                },
                {
                    "server": 2,
                    "label": "group-2",
                    "area": 0,
                    "bots": 1,
                    "waves": [["req1"]],
                    "isolation": "request",
                },
                {
                    "server": 3,
                    "label": "group-3",
                    "area": 0,
                    "bots": 3,
                    "waves": [["trip1"]],
                    "isolation": "trip",
                },
                {
                    "server": 4,
                    "label": "group-4",
                    "area": 2,
                    "bots": 1,
                    "waves": [["w3"]],
                },
            ],
        )

        rc_txt, stdout_txt, _ = _run_cli(["--plan", "--players", "3", "--cases", cases_json])
        self.assertEqual(rc_txt, 0)
        self.assertIn("4 initial server starts, 8 cases, players=3", stdout_txt)
        self.assertIn("group-1 | area 0 | bots 2 | waves: [w1, m1] -> [w2] -> [m2] -> [q214]", stdout_txt)
        self.assertIn("group-2 | area 0 | bots 1 (request) | waves: [req1]", stdout_txt)
        self.assertIn("group-3 | area 0 | bots 3 (trip) | waves: [trip1]", stdout_txt)
        self.assertIn("group-4 | area 2 | bots 1 | waves: [w3]", stdout_txt)

    def test_plan_existing_selectors_and_experimental_four_players(self) -> None:
        # --quest + --area
        rc, out, _ = _run_cli(["--plan", "--quest", "214", "--area", "2", "--json"])
        self.assertEqual(rc, 0)
        q_plan = json.loads(out)
        self.assertEqual(q_plan["initial_server_starts"], 1)
        self.assertEqual(q_plan["servers"][0]["area"], 2)
        self.assertEqual(q_plan["servers"][0]["bots"], 1)
        self.assertEqual(q_plan["servers"][0]["waves"], [["quest-214"]])

        # --area only
        rc, out, _ = _run_cli(["--plan", "--area", "1", "--players", "2", "--json"])
        self.assertEqual(rc, 0)
        a_plan = json.loads(out)
        self.assertEqual(a_plan["servers"][0]["area"], 1)
        self.assertEqual(a_plan["servers"][0]["bots"], 2)
        self.assertEqual(a_plan["servers"][0]["waves"], [["world", "movement"]])

        # --trip with --players 4 --experimental-four-players
        rc, out, _ = _run_cli(["--plan", "--trip", "--area", "3", "--players", "4", "--experimental-four-players", "--json"])
        self.assertEqual(rc, 0)
        t_plan = json.loads(out)
        self.assertEqual(t_plan["servers"][0]["area"], 3)
        self.assertEqual(t_plan["servers"][0]["bots"], 4)
        self.assertEqual(t_plan["servers"][0]["isolation"], "trip")
        self.assertTrue(t_plan["servers"][0]["experimental_four_players"])

        # --crossings offline selection
        fake_census = SimpleNamespace(
            gates={10: {"close": (5,)}, 11: {"close": (5,)}, 20: {"close": (5,)}},
            areas={10: 1, 11: 1, 20: 2},
            of=lambda _qid: [SimpleNamespace(condition=("and", []))],
        )
        with mock.patch.object(playtest.quest_census, "load", return_value=fake_census):
            rc, out, _ = _run_cli(["--plan", "--crossings", "--census", "c.py", "--rows", "r.csv", "--players", "3", "--json"])
        self.assertEqual(rc, 0)
        c_plan = json.loads(out)
        self.assertEqual(c_plan["initial_server_starts"], 2)
        self.assertEqual(c_plan["servers"][0]["area"], 1)
        self.assertEqual(c_plan["servers"][0]["bots"], 1)
        self.assertEqual(c_plan["servers"][0]["waves"], [["quest-10"], ["quest-11"]])
        self.assertEqual(c_plan["servers"][1]["area"], 2)
        self.assertEqual(c_plan["servers"][1]["waves"], [["quest-20"]])

    def test_plan_rejects_invalid_input(self) -> None:
        bad_argvs = [
            ["--plan", "--players", "0"],
            ["--plan", "--players", "4"],
            ["--plan", "--cases", "not-json"],
            ["--plan", "--cases", "[]"],
            ["--plan", "--cases", json.dumps([{"name": "bad", "kind": "trip", "area": 0, "bogus": 1}])],
            ["--plan", "--cases", json.dumps([{"name": "forged", "kind": "world", "area": 0, "status": "observed"}])],
            ["--plan", "--cases", json.dumps([{"name": "badreq", "kind": "request", "area": 0}])],
            ["--plan", "--cases", json.dumps([{"name": "w", "kind": "world", "area": 0}]), "--quest", "214"],
            ["--plan", "--crossings"],
        ]
        for argv in bad_argvs:
            with self.subTest(argv=argv):
                err = io.StringIO()
                env = {k: v for k, v in os.environ.items() if k not in ("COOP_TEST_GAME", "COOP_TEST_SEED", "COOP_TEST_BOT")}
                with (
                    mock.patch.dict(os.environ, env, clear=True),
                    contextlib.redirect_stderr(err),
                    self.assertRaises(SystemExit) as ctx,
                ):
                    playtest.main(argv)
                self.assertEqual(ctx.exception.code, 2)
                self.assertTrue(err.getvalue().strip())

        with self.assertRaises(ValueError):
            playtest.plan_suite([{"name": "w", "kind": "world", "area": 0}], players=4)
        with self.assertRaises(ValueError):
            playtest.plan_suite([{"name": "bad", "kind": "trip", "area": 0, "unknown_key": True}], players=2)


if __name__ == "__main__":
    unittest.main()
