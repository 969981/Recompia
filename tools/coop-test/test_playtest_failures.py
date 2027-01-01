#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest.py preflight, error handling, teardown, and interrupts:
python -B -m unittest tools/coop-test/test_playtest_failures.py
"""
from __future__ import annotations

import os
import sys
import unittest
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion import Failure  # noqa: E402
import playtest  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402


class PlaytestFailureTests(unittest.TestCase):
    def test_read_only_and_forged_fields_validated_before_preflight_or_run(self) -> None:
        harness = _FakeHarness()
        preflight_calls = 0

        def count_preflight(_: float) -> float:
            nonlocal preflight_calls
            preflight_calls += 1
            return 16.0

        for bad_case in (
            {"name": "w", "kind": "world", "area": 0, "read_only": "no"},
            {"name": "w", "kind": "world", "area": 0, "retry": {"status": "observed"}},
            {"name": "w", "kind": "world", "area": 0, "status": "observed"},
            {"name": "w", "kind": "world", "area": 0, "evidence": {"forged": True}},
        ):
            with self.assertRaises(ValueError, msg=f"should reject before run: {bad_case!r}"):
                playtest.run_suite(
                    "fake-game",
                    "fake-seed",
                    [bad_case],
                    players=2,
                    preflight_fn=count_preflight,
                    find_bot_fn=lambda *_: "fake-bot.exe",
                    run_cls=harness.make_run_cls(),
                    bot_cls=harness.make_bot_cls(),
                    run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
                )
        self.assertEqual(preflight_calls, 0)
        self.assertEqual(len(harness.runs), 0)

    def test_preflight_failure_starts_nothing_and_exits_nonzero(self) -> None:
        harness = _FakeHarness()

        def fail_preflight(_: float) -> float:
            raise Failure("game/server process already running: pkp.exe")

        payload, table, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            playtest.default_cases(),
            players=2,
            preflight_fn=fail_preflight,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(code, 1)
        self.assertFalse(payload["ok"])
        self.assertIsNone(payload["avail_phys_gib"])
        self.assertEqual(len(harness.runs), 0)
        self.assertEqual(len(harness.bots), 0)
        self.assertEqual(len(payload["rows"]), 3)
        self.assertTrue(all(r["status"] == "tool fault" and r["player"] == 1 for r in payload["rows"]))
        self.assertIn("tool fault 3/3", table)
        self.assertNotIn("invalid", table)
        self.assertIn("pkp.exe", payload["error"])

    def test_preflight_runs_before_each_group_and_retry_blocking_low_ram(self) -> None:
        harness = _FakeHarness()
        preflight_calls: list[float] = []
        # Call 1 (area 0 shared group): ok; Call 2 (retry for failed movement): low RAM; Call 3 (area 2): ok.
        responses: list[float | Exception] = [
            16.0,
            Failure("physical RAM guard: 4.50 GiB available; need >= 8.00 GiB"),
            12.5,
        ]

        def scripted_preflight(min_gib: float) -> float:
            preflight_calls.append(min_gib)
            resp = responses[len(preflight_calls) - 1]
            if isinstance(resp, Exception):
                raise resp
            return resp

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            if case["name"] == "movement":
                return {"status": "failed", "reason": "stalled", "evidence": {}}
            return {"status": "observed", "reason": "", "evidence": {}}

        payload, _, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            playtest.default_cases(),
            players=2,
            min_phys_gib=9.0,
            preflight_fn=scripted_preflight,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=fake_run_case,
        )

        self.assertEqual(code, 1)
        self.assertEqual(preflight_calls, [9.0, 9.0, 9.0])
        # Only 2 servers started: area 0 group and area 2 group. Retry did NOT start on low RAM.
        self.assertEqual([r["area"] for r in harness.runs], [0, 2])
        self.assertEqual(len(payload["runs"]), 3)
        self.assertFalse(payload["runs"][0]["retry"])
        self.assertEqual(payload["runs"][0]["avail_phys_gib"], 16.0)
        self.assertTrue(payload["runs"][1]["retry"])
        self.assertIsNone(payload["runs"][1]["avail_phys_gib"])
        self.assertIn("physical RAM guard", payload["runs"][1]["error"])
        self.assertFalse(payload["runs"][2]["retry"])
        self.assertEqual(payload["runs"][2]["avail_phys_gib"], 12.5)
        self.assertEqual(payload["avail_phys_gib"], 12.5)

        move_row = payload["rows"][1]
        self.assertEqual(move_row["status"], "failed")
        self.assertEqual(move_row["retry"]["status"], "tool fault")
        self.assertIn("physical RAM guard", move_row["retry"]["reason"])
        self.assertIn("physical RAM guard", move_row["retry"]["error"])
        self.assertEqual(payload["rows"][2]["status"], "observed")

    def test_alarms_nonzero_exits_teardown_and_retry_diagnostics_preserved(self) -> None:
        cases_one = [{"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]}]

        # 1. Server alarm downgrades observed -> failed.
        h_alarm = _FakeHarness(alarms_by_run={0: ["server.log: HOST EXCEPTION at tick 42"]})
        p1, _, c1 = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases_one,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_alarm.make_run_cls(),
            bot_cls=h_alarm.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c1, 1)
        self.assertEqual(p1["rows"][0]["status"], "failed")
        self.assertIn("HOST EXCEPTION", p1["rows"][0]["reason"])
        self.assertEqual(len(p1["alarms"]), 1)

        # 2. Real CoopRun-style non-zero server exit (sets problems AND raises Failure in __exit__) -> failed (game fault).
        h_srv = _FakeHarness(
            server_exit_by_run={0: 75},
            problems_by_run={0: ["the server ended with exit code 75 (a scene is stuck)"]},
            teardown_error_by_run={0: Failure("the server ended with exit code 75 (a scene is stuck)")},
        )
        p2, _, c2 = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases_one,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_srv.make_run_cls(),
            bot_cls=h_srv.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c2, 1)
        self.assertEqual(p2["rows"][0]["status"], "failed")
        self.assertIn("server exit code 75", p2["rows"][0]["reason"])
        self.assertEqual(p2["problems"], ["the server ended with exit code 75 (a scene is stuck)"])

        # 3. Teardown error (e.g. folder delete timeout) preserved even when cases observed and server exit 0.
        h_td = _FakeHarness(teardown_error_by_run={0: Failure("folder delete timed out")})
        p3, _, c3 = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases_one,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_td.make_run_cls(),
            bot_cls=h_td.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c3, 1)
        self.assertEqual(p3["rows"][0]["status"], "tool fault")
        self.assertIn("folder delete timed out", p3["rows"][0]["reason"])
        self.assertTrue(any("folder delete timed out" in p for p in p3["problems"]))
        self.assertIn("folder delete timed out", p3["error"])

        # 4. Non-zero bot exit downgrades observed -> tool fault.
        h_bot = _FakeHarness(bot_exit_by_index={0: 2})
        p4, _, c4 = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases_one,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_bot.make_run_cls(),
            bot_cls=h_bot.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c4, 1)
        self.assertEqual(p4["rows"][0]["status"], "tool fault")
        self.assertIn("bot exit codes", p4["rows"][0]["reason"])

        # 5. Retry alarms, teardown errors, and bot stop errors are all preserved on row["retry"] and payload.
        h_retry = _FakeHarness(
            alarms_by_run={1: ["server.log: STATE ALARM during retry"]},
            teardown_error_by_run={1: Failure("retry cleanup failed")},
            bot_stop_error_by_index={2: OSError("retry bot stop failed")},
        )
        shared_cases = [
            {"name": "world", "kind": "world", "area": 0, "resources": []},
            {"name": "movement", "kind": "movement", "area": 0, "resources": []},
        ]
        attempts = {"movement": 0}

        def retry_case_fn(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            if case["name"] == "movement":
                attempts["movement"] += 1
                if attempts["movement"] == 1:
                    return {"status": "failed", "reason": "shared fail", "evidence": {}}
            return {"status": "observed", "reason": "", "evidence": {}}

        p5, _, c5 = playtest.run_suite(
            "fake-game",
            "fake-seed",
            shared_cases,
            players=2,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_retry.make_run_cls(),
            bot_cls=h_retry.make_bot_cls(),
            run_case_fn=retry_case_fn,
        )
        self.assertEqual(c5, 1)
        retry_info = p5["rows"][1]["retry"]
        self.assertEqual(retry_info["status"], "failed")
        self.assertEqual(retry_info["alarms"], ["server.log: STATE ALARM during retry"])
        self.assertTrue(any("retry bot stop failed" in p for p in retry_info["problems"]))
        self.assertTrue(any("retry cleanup failed" in p for p in retry_info["problems"]))
        self.assertIn("retry cleanup failed", retry_info["error"])
        self.assertEqual(p5["alarms"], ["server.log: STATE ALARM during retry"])
        self.assertTrue(any("retry cleanup failed" in p for p in p5["problems"]))

    def test_cleanup_on_bot_join_failure_body_plus_teardown_error_and_invalid_result(self) -> None:
        # Bot 2 fails wait_ready AND teardown also raises -> both errors preserved, both bots stopped, temp cleaned.
        h_join = _FakeHarness(
            fail_wait_ready_on_bot=1,
            teardown_error_by_run={0: Failure("teardown also failed")},
        )
        cases = [
            {"name": "world", "kind": "world", "area": 0, "resources": []},
            {"name": "movement", "kind": "movement", "area": 0, "resources": []},
        ]
        p_join, _, c_join = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases,
            players=2,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_join.make_run_cls(),
            bot_cls=h_join.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c_join, 1)
        self.assertEqual(len(h_join.bots), 2)
        self.assertTrue(all(b["stopped"] for b in h_join.bots))
        self.assertTrue(h_join.runs[0]["exited"])
        self.assertTrue(all(r["status"] == "tool fault" for r in p_join["rows"]))
        self.assertIn("timed out joining", p_join["rows"][0]["reason"])
        self.assertIn("teardown also failed", p_join["rows"][0]["reason"])
        for path in h_join.seen_temp_dirs:
            self.assertFalse(os.path.exists(path))

        # Invalid status returned by run_case becomes tool fault (no fabricated pass).
        h_bad = _FakeHarness()
        p_bad, _, c_bad = playtest.run_suite(
            "fake-game",
            "fake-seed",
            [{"name": "world", "kind": "world", "area": 0, "resources": []}],
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_bad.make_run_cls(),
            bot_cls=h_bad.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "passed", "reason": "bogus", "evidence": {}},
        )
        self.assertEqual(c_bad, 1)
        self.assertEqual(p_bad["rows"][0]["status"], "tool fault")

    def test_keyboard_interrupt_in_waves_always_exits_run_stops_bots_and_cleans_temp(self) -> None:
        cases = [
            {"name": "world", "kind": "world", "area": 0, "resources": []},
            {"name": "movement", "kind": "movement", "area": 0, "resources": []},
        ]

        # 1. KeyboardInterrupt during case execution still exits CoopRun and stops all bots.
        h_case = _FakeHarness()

        def interrupt_case(*_: Any) -> dict[str, Any]:
            raise KeyboardInterrupt("user interrupt")

        with self.assertRaises(KeyboardInterrupt):
            playtest.run_suite(
                "fake-game", "fake-seed", cases[:1], players=1,
                preflight_fn=lambda _: 16.0, find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=h_case.make_run_cls(), bot_cls=h_case.make_bot_cls(),
                run_case_fn=interrupt_case,
            )
        self.assertEqual(len(h_case.runs), 1)
        self.assertTrue(h_case.runs[0]["exited"])
        self.assertIs(h_case.runs[0]["exit_exc_type"], KeyboardInterrupt)
        self.assertEqual(len(h_case.bots), 1)
        self.assertTrue(h_case.bots[0]["stopped"])
        for path in h_case.seen_temp_dirs:
            self.assertFalse(os.path.exists(path), f"temp dir leaked: {path}")

        # 2. KeyboardInterrupt during bot.wait_ready still exits CoopRun and stops every started bot.
        h_join = _FakeHarness(wait_ready_exc_by_bot={1: KeyboardInterrupt("ctrl-c during join")})
        with self.assertRaises(KeyboardInterrupt):
            playtest.run_suite(
                "fake-game", "fake-seed", cases, players=2,
                preflight_fn=lambda _: 16.0, find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=h_join.make_run_cls(), bot_cls=h_join.make_bot_cls(),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
            )
        self.assertEqual(len(h_join.runs), 1)
        self.assertTrue(h_join.runs[0]["exited"])
        self.assertIs(h_join.runs[0]["exit_exc_type"], KeyboardInterrupt)
        self.assertEqual(len(h_join.bots), 2)
        self.assertTrue(all(b["stopped"] for b in h_join.bots))
        for path in h_join.seen_temp_dirs:
            self.assertFalse(os.path.exists(path), f"temp dir leaked: {path}")

        # 3. Failed __enter__ never calls __exit__.
        h_start = _FakeHarness(fail_server_start_on_run=0)
        p_start, _, c_start = playtest.run_suite(
            "fake-game", "fake-seed", cases[:1], players=1,
            preflight_fn=lambda _: 16.0, find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_start.make_run_cls(), bot_cls=h_start.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c_start, 1)
        self.assertFalse(h_start.runs[0]["exited"])
        self.assertIn("fake server start failed", p_start["error"])


if __name__ == "__main__":
    unittest.main()
