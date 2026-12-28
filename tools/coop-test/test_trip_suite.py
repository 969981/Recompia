#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest.py --trip suite wiring:
python -B -m unittest tools/coop-test/test_trip_suite.py
"""
from __future__ import annotations

import contextlib
import io
import os
import sys
import unittest
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import playtest  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402


class TripSuiteTests(unittest.TestCase):
    def test_cli_trip_passes_single_trip_case_and_players(self) -> None:
        fake_payload = {"scope": playtest.SCOPE, "ok": True, "exit_code": 0, "rows": []}
        with mock.patch.object(playtest, "run_suite", return_value=(fake_payload, "OK", 0)) as run_mock:
            with contextlib.redirect_stdout(io.StringIO()):
                rc = playtest.main(["--game", "g", "--seed", "s", "--trip", "--area", "2", "--players", "3"])
        self.assertEqual(rc, 0)
        run_mock.assert_called_once()
        cases = run_mock.call_args.args[2]
        self.assertEqual(len(cases), 1)
        self.assertEqual(cases[0]["kind"], "trip")
        self.assertEqual(cases[0]["area"], 2)
        self.assertEqual(run_mock.call_args.kwargs["players"], 3)

    def test_cli_trip_incompatible_with_quest_cases_crossings(self) -> None:
        for extra in (
            ["--quest", "214"],
            ["--cases", '[{"name":"w","kind":"world","area":0}]'],
            ["--crossings"],
        ):
            with mock.patch.object(playtest, "run_suite") as run_mock:
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
                    playtest.main(["--game", "g", "--seed", "s", "--trip", *extra])
            self.assertEqual(cm.exception.code, 2)
            run_mock.assert_not_called()

    def test_invalid_trip_options_rejected_before_launch(self) -> None:
        harness = _FakeHarness()
        bad_case = {"name": "trip-a2", "kind": "trip", "area": 2, "unknown_trip_opt": 1}
        with self.assertRaises(ValueError):
            playtest.run_suite(
                "fake-game",
                "fake-seed",
                [bad_case],
                players=3,
                preflight_fn=lambda _: self.fail("preflight should not run"),
                find_bot_fn=lambda *_: self.fail("find_bot should not run"),
                run_cls=harness.make_run_cls(),
                bot_cls=harness.make_bot_cls(),
            )
        self.assertEqual(len(harness.runs), 0)
        self.assertEqual(len(harness.bots), 0)

    def test_trip_cases_isolated_in_group_by_area(self) -> None:
        cases = [
            {"name": "w", "kind": "world", "area": 2, "resources": []},
            {"name": "t", "kind": "trip", "area": 2, "resources": []},
            {"name": "m", "kind": "movement", "area": 2, "resources": []},
        ]
        groups = playtest.group_by_area(cases)
        trip_groups = [(area, items) for area, items in groups if any(c["kind"] == "trip" for _, c in items)]
        self.assertEqual(len(trip_groups), 1)
        self.assertEqual(trip_groups[0][0], 2)
        self.assertEqual([c["name"] for _, c in trip_groups[0][1]], ["t"])
        other_names = [c["name"] for _, items in groups for _, c in items if c["kind"] != "trip"]
        self.assertEqual(other_names, ["w", "m"])

    def test_run_suite_dispatches_three_bots_to_bot_trip(self) -> None:
        harness = _FakeHarness()
        seen: list[tuple[Any, list[Any], dict[str, Any]]] = []

        def fake_run_trip(server: Any, bots: list[Any], case: dict[str, Any]) -> dict[str, Any]:
            seen.append((server, list(bots), dict(case)))
            return {"status": "observed", "reason": "", "evidence": {"bots": len(bots)}}

        with mock.patch("playtest.bot_trip.run_trip", side_effect=fake_run_trip):
            payload, _, code = playtest.run_suite(
                "fake-game",
                "fake-seed",
                [{"name": "trip-a2", "kind": "trip", "area": 2, "resources": []}],
                players=3,
                preflight_fn=lambda _: 16.0,
                find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=harness.make_run_cls(),
                bot_cls=harness.make_bot_cls(),
            )

        self.assertEqual(code, 0)
        self.assertTrue(payload["ok"])
        self.assertEqual(len(harness.runs), 1)
        self.assertEqual(harness.runs[0]["area"], 2)
        self.assertEqual(len(harness.bots), 3)
        self.assertTrue(all(b["stopped"] for b in harness.bots))
        self.assertEqual(len(seen), 1)
        self.assertEqual(len(seen[0][1]), 3)
        self.assertEqual(seen[0][2]["kind"], "trip")
        self.assertEqual(seen[0][2]["area"], 2)
        self.assertEqual(payload["rows"][0]["status"], "observed")


if __name__ == "__main__":
    unittest.main()
