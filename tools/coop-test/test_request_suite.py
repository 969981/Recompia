#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest.py request case integration and trip/request compare checks:
python -B -m unittest tools/coop-test/test_request_suite.py
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import unittest
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_cases  # noqa: E402
from companion import Failure  # noqa: E402
import compare_playtests as cmp_mod  # noqa: E402
import playtest  # noqa: E402
import playtest_report  # noqa: E402
import playtest_schedule  # noqa: E402
from test_compare_playtests import _make_report, _make_row  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402


class RequestSuiteTests(unittest.TestCase):
    def test_cli_cases_loads_request_case(self) -> None:
        raw = json.dumps([
            {
                "name": "req-81",
                "kind": "request",
                "area": 1,
                "request": 81,
                "open_quests": [71, 72],
                "choices": [0],
                "settle": 0,
            }
        ])
        fake_payload = {"scope": playtest.SCOPE, "ok": True, "exit_code": 0, "rows": []}
        with mock.patch.object(playtest, "run_suite", return_value=(fake_payload, "OK", 0)) as run_mock:
            with contextlib.redirect_stdout(io.StringIO()):
                rc = playtest.main(["--game", "g", "--seed", "s", "--cases", raw, "--players", "3"])
        self.assertEqual(rc, 0)
        cases = run_mock.call_args.args[2]
        self.assertEqual(len(cases), 1)
        self.assertEqual(cases[0]["kind"], "request")
        self.assertEqual(cases[0]["request"], 81)
        self.assertEqual(cases[0]["open_quests"], [71, 72])
        self.assertEqual(cases[0]["choices"], [0])

    def test_invalid_request_options_rejected_before_launch(self) -> None:
        bad_cases = [
            {"name": "r1", "kind": "request", "area": 1, "request": 81, "bad_opt": 1},
            {"name": "r2", "kind": "request", "area": 1},
            {"name": "r3", "kind": "request", "area": 6, "request": 81},
            {"name": "r4", "kind": "request", "area": 1, "request": 81, "open_quests": [0]},
            {"name": "r5", "kind": "request", "area": 1, "request": 81, "choices": [256]},
            {"name": "r6", "kind": "request", "area": 1, "request": 81, "talk_timeout": 601},
        ]
        for bad in bad_cases:
            harness = _FakeHarness()
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                playtest.run_suite(
                    "fake-game",
                    "fake-seed",
                    [bad],
                    players=3,
                    preflight_fn=lambda _: self.fail("preflight should not run"),
                    find_bot_fn=lambda *_: self.fail("find_bot should not run"),
                    run_cls=harness.make_run_cls(),
                    bot_cls=harness.make_bot_cls(),
                )
            self.assertEqual(len(harness.runs), 0)
            self.assertEqual(len(harness.bots), 0)

    def test_request_isolated_in_group_by_area_waves_and_report(self) -> None:
        req = {"name": "req-81", "kind": "request", "area": 1, "request": 81, "resources": []}
        cases = [
            {"name": "w", "kind": "world", "area": 1, "resources": []},
            req,
            {"name": "m", "kind": "movement", "area": 1, "resources": []},
        ]
        groups = playtest.group_by_area(cases)
        req_groups = [(a, items) for a, items in groups if any(c["kind"] == "request" for _, c in items)]
        self.assertEqual(len(req_groups), 1)
        self.assertEqual(req_groups[0][0], 1)
        self.assertEqual([c["name"] for _, c in req_groups[0][1]], ["req-81"])
        other_names = [c["name"] for _, items in groups for _, c in items if c["kind"] != "request"]
        self.assertEqual(other_names, ["w", "m"])

        waves = playtest_schedule.waves(cases, 3)
        self.assertEqual([[c["name"] for c in w] for w in waves], [["w"], ["req-81"], ["m"]])

        row = {"name": "req-81", "kind": "request", "area": 1, "player": 1, "status": "observed", "reason": "ok"}
        self.assertEqual(playtest_report.exit_code([row]), 0)
        self.assertIn("request", playtest_report.render([row]))

    def test_run_suite_dispatches_one_bot_to_bot_request_even_with_three_players(self) -> None:
        harness = _FakeHarness()
        seen: list[tuple[Any, Any, int, dict[str, Any]]] = []

        def fake_case_request(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            seen.append((server, bot, slot, dict(case)))
            return {"status": "observed", "reason": "activated", "evidence": {"request": case["request"]}}

        case = {"name": "req-81", "kind": "request", "area": 1, "request": 81, "open_quests": [71], "choices": [0]}
        with mock.patch("playtest.bot_request.case_request", side_effect=fake_case_request):
            payload, _, code = playtest.run_suite(
                "fake-game",
                "fake-seed",
                [case],
                players=3,
                preflight_fn=lambda _: 16.0,
                find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=harness.make_run_cls(),
                bot_cls=harness.make_bot_cls(),
            )

        self.assertEqual(code, 0)
        self.assertTrue(payload["ok"])
        self.assertEqual(len(harness.runs), 1)
        self.assertEqual(harness.runs[0]["area"], 1)
        self.assertEqual(len(harness.bots), 1)
        self.assertTrue(harness.bots[0]["stopped"])
        self.assertEqual(len(seen), 1)
        self.assertEqual(seen[0][2], 1)
        self.assertEqual(seen[0][3]["kind"], "request")
        self.assertEqual(seen[0][3]["request"], 81)
        self.assertEqual(payload["rows"][0]["status"], "observed")

    def test_trip_leg_timeout_validation(self) -> None:
        bot_cases.validate_case_args({"kind": "trip", "area": 1, "leg_timeout_s": 600})
        bot_cases.validate_case_args({"kind": "trip", "area": 1, "leg_timeout_s": 180.0})
        for bad in (0, -1, 600.1, True, float("nan"), "180", None):
            with self.subTest(bad=bad), self.assertRaises(Failure):
                bot_cases.validate_case_args({"kind": "trip", "area": 1, "leg_timeout_s": bad})

    def test_compare_request_defaults_and_bidirectional_mismatches(self) -> None:
        base = _make_row("req-81", kind="request", area=1, request=81)
        explicit = _make_row(
            "req-81",
            kind="request",
            area=1,
            request=81,
            open_quests=[],
            choices=[],
            settle=10,
            story_timeout=90,
            offer_timeout=15,
            talk_timeout=60,
        )
        ok_res = cmp_mod.compare_reports(_make_report([base]), _make_report([explicit]))
        self.assertTrue(ok_res["conclusive"], ok_res["reasons"])
        self.assertEqual(ok_res["exit_code"], 0)

        variants = [
            {"request": 86},
            {"open_quests": [71, 72]},
            {"choices": [0]},
            {"settle": 2},
            {"story_timeout": 45},
            {"offer_timeout": 20},
            {"talk_timeout": 30},
        ]
        for override in variants:
            other = _make_row("req-81", kind="request", area=1, **{**{"request": 81}, **override})
            for a, b in ((base, other), (other, base)):
                with self.subTest(override=override, reverse=a is other):
                    res = cmp_mod.compare_reports(_make_report([a]), _make_report([b]))
                    self.assertFalse(res["conclusive"])
                    self.assertEqual(res["exit_code"], 1)
                    self.assertEqual(res["comparison"]["mismatched_cases"], ["req-81"])

    def test_compare_trip_normalized_defaults_and_bidirectional_mismatches(self) -> None:
        base = _make_row("trip-a1", kind="trip", area=1)
        explicit = _make_row("trip-a1", kind="trip", area=1, settle_s=10, leg_timeout_s=180)
        ok_res = cmp_mod.compare_reports(_make_report([base]), _make_report([explicit]))
        self.assertTrue(ok_res["conclusive"], ok_res["reasons"])
        self.assertEqual(ok_res["exit_code"], 0)

        variants = [
            {"settle_s": 5},
            {"leg_timeout_s": 120},
            {"target": 2},
            {"doll": 100},
        ]
        for override in variants:
            other = _make_row("trip-a1", kind="trip", area=1, **override)
            for a, b in ((base, other), (other, base)):
                with self.subTest(override=override, reverse=a is other):
                    res = cmp_mod.compare_reports(_make_report([a]), _make_report([b]))
                    self.assertFalse(res["conclusive"])
                    self.assertEqual(res["exit_code"], 1)
                    self.assertEqual(res["comparison"]["mismatched_cases"], ["trip-a1"])

    def test_definition_diffs_symmetric_and_list_safe(self) -> None:
        r_a = {"kind": "request", "area": 1, "quest": None, "resources": [], "read_only": True, "timing": {"choices": [0]}}
        r_b = {"kind": "request", "area": 1, "quest": None, "resources": [], "read_only": True, "timing": {"choices": [1], "extra": [2]}}
        self.assertTrue(any("extra None!=[2]" in d for d in cmp_mod._definition_diffs(r_a, r_b)))
        self.assertTrue(any("extra [2]!=None" in d for d in cmp_mod._definition_diffs(r_b, r_a)))


if __name__ == "__main__":
    unittest.main()
