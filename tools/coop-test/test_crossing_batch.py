#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Focused offline unit tests for --crossings candidate discovery and batching:
python -B -m unittest tools/coop-test/test_crossing_batch.py
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import unittest
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_cases  # noqa: E402
import playtest  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402

_SYNTHETIC_CENSUS_TEXT = """\
conditions native id:argument_count
1:1 2:2
quest,content,file,records
101,1001,10,0
102,1002,11,1
103,1003,12,2
104,1004,13,1
105,1005,14,1
106,1006,15,0
107,1007,16,0
108,1008,17,0
109,1009,18,0
110,1010,19,1
11 0 condition tree [] commands []
12 0 condition tree [] commands []
12 1 condition tree [99998, 0, 0, 0] commands []
13 0 condition tree [1, 0, 7] commands []
14 0 condition tree [99999, 0, 0, 0] commands []
19 0 condition tree [99998, 0, 1, 3, 1, 0, 5] commands []
"""

_SYNTHETIC_ROWS_CSV = """\
quest,ready,r0,r1,r2,r3,r4,r5,r6,close,c0,c1,c2,c3,c4,c5,c6,area
101,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,1
102,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,2
103,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,2
104,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,2
105,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,3
106,0,0,0,0,0,0,0,0,4,1,2,3,4,5,6,0,3
107,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,0
108,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,6
109,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,5
110,0,0,0,0,0,0,0,0,5,1,2,3,4,5,6,0,4
"""


def _write_synthetic_inputs(directory: str) -> tuple[str, str]:
    census_path = os.path.join(directory, "census.txt")
    rows_path = os.path.join(directory, "rows.csv")
    with open(census_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(_SYNTHETIC_CENSUS_TEXT)
    with open(rows_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(_SYNTHETIC_ROWS_CSV)
    return census_path, rows_path


class CrossingCandidateDiscoveryTests(unittest.TestCase):
    def test_discovers_candidates_via_real_census_loader_and_sets_settle_timing(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-crossings-") as tmp:
            census_path, rows_path = _write_synthetic_inputs(tmp)
            cases = playtest.discover_crossing_cases(census_path, rows_path)

        # Included:
        #   101 (area 1, close=5, no records)
        #   102 (area 2, close=5, 1 empty record) -> first in area 2: default settle (omitted)
        #   103 (area 2, close=5, 2 empty ('and', []) records) -> subsequent in area 2: settle=2.0
        #   109 (area 5, close=5, no records)
        # Excluded:
        #   104 (Leaf condition), 105 (('or', []) condition), 106 (close=4),
        #   107 (area 0), 108 (area 6), 110 (non-empty ('and', [Leaf]) condition)
        self.assertEqual([(c["area"], c["quest"]) for c in cases], [(1, 101), (2, 102), (2, 103), (5, 109)])
        self.assertNotIn("settle", cases[0])
        self.assertNotIn("settle", cases[1])
        self.assertEqual(cases[2]["settle"], 2.0)
        self.assertNotIn("settle", cases[3])

        # Verify bot_cases parses default settle (12.0s) for first-in-area and 2.0s for subsequent.
        self.assertEqual(bot_cases._parse_quest_case(cases[1])[2], 12.0)
        self.assertEqual(bot_cases._parse_quest_case(cases[2])[2], 2.0)
        for c in cases:
            self.assertEqual(c["kind"], "quest")
            self.assertEqual(c["resources"], ["quest"])

    def test_area_filter_and_empty_result_handling(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-crossings-area-") as tmp:
            census_path, rows_path = _write_synthetic_inputs(tmp)

            area2 = playtest.discover_crossing_cases(census_path, rows_path, area=2)
            self.assertEqual([(c["area"], c["quest"]) for c in area2], [(2, 102), (2, 103)])
            self.assertNotIn("settle", area2[0])
            self.assertEqual(area2[1]["settle"], 2.0)

            area6 = playtest.discover_crossing_cases(census_path, rows_path, area=6)
            self.assertEqual([(c["area"], c["quest"]) for c in area6], [(6, 108)])

            with self.assertRaisesRegex(ValueError, "no crossing candidates found in area 3"):
                playtest.discover_crossing_cases(census_path, rows_path, area=3)

            for bad_area in (0, -1, True):
                with self.assertRaises(ValueError):
                    playtest.discover_crossing_cases(census_path, rows_path, area=bad_area)  # type: ignore[arg-type]

    def test_env_var_fallback_cli_override_and_missing_inputs(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-crossings-env-") as tmp:
            census_path, rows_path = _write_synthetic_inputs(tmp)

            with mock.patch.dict(os.environ, {"QUEST_CENSUS": census_path, "QUEST_ROWS": rows_path}, clear=False):
                via_env = playtest.load_cases(crossings=True, area=1)
                self.assertEqual([(c["area"], c["quest"]) for c in via_env], [(1, 101)])
                # Env vars must not interfere with existing default, --quest, or --area modes.
                self.assertEqual(playtest.load_cases(), playtest.default_cases())
                self.assertEqual(playtest.load_cases(quest=55, area=2)[0]["quest"], 55)

            with mock.patch.dict(os.environ, {"QUEST_CENSUS": "", "QUEST_ROWS": ""}, clear=False):
                with self.assertRaisesRegex(ValueError, "QUEST_CENSUS"):
                    playtest.load_cases(crossings=True)
                with self.assertRaisesRegex(ValueError, "QUEST_ROWS"):
                    playtest.load_cases(crossings=True, census=census_path)
                # Explicit --census/--rows override empty env vars.
                via_cli = playtest.load_cases(crossings=True, census=census_path, rows=rows_path, area=5)
                self.assertEqual([(c["area"], c["quest"]) for c in via_cli], [(5, 109)])

            with self.assertRaisesRegex(ValueError, "--crossings"):
                playtest.load_cases(census=census_path)
            with self.assertRaisesRegex(ValueError, "--crossings"):
                playtest.load_cases(rows=rows_path)


class CrossingBatchCliAndSchedulingTests(unittest.TestCase):
    def test_cli_mutual_exclusion_and_candidate_notice(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-crossings-cli-") as tmp:
            census_path, rows_path = _write_synthetic_inputs(tmp)
            cases_json = json.dumps([{"name": "w", "kind": "world", "area": 0}])

            for bad_argv in (
                ["--game", "g", "--seed", "s", "--crossings", "--cases", cases_json],
                ["--game", "g", "--seed", "s", "--crossings", "--quest", "101"],
                ["--game", "g", "--seed", "s", "--cases", cases_json, "--quest", "101"],
                ["--game", "g", "--seed", "s", "--census", census_path],
                ["--game", "g", "--seed", "s", "--rows", rows_path],
            ):
                err = io.StringIO()
                with mock.patch.object(playtest, "run_suite") as run_mock:
                    with contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as cm:
                        playtest.main(bad_argv)
                self.assertEqual(cm.exception.code, 2, msg=f"argv={bad_argv!r}")
                run_mock.assert_not_called()

            fake_payload = {"scope": playtest.SCOPE, "ok": True, "exit_code": 0, "rows": []}
            with mock.patch.object(playtest, "run_suite", return_value=(fake_payload, "TABLE", 0)) as run_mock:
                buf = io.StringIO()
                with contextlib.redirect_stdout(buf):
                    rc = playtest.main([
                        "--game", "g", "--seed", "s", "--crossings",
                        "--census", census_path, "--rows", rows_path, "--area", "2",
                    ])
                self.assertEqual(rc, 0)
                passed_cases = run_mock.call_args.args[2]
                self.assertEqual([(c["area"], c["quest"]) for c in passed_cases], [(2, 102), (2, 103)])
                out_text = buf.getvalue()
                self.assertIn("TABLE", out_text)
                self.assertIn("crossing candidate(s)", out_text)

                buf_json = io.StringIO()
                with contextlib.redirect_stdout(buf_json):
                    rc_json = playtest.main([
                        "--game", "g", "--seed", "s", "--crossings",
                        "--census", census_path, "--rows", rows_path, "--area", "2", "--json",
                    ])
                self.assertEqual(rc_json, 0)
                self.assertEqual(json.loads(buf_json.getvalue()), fake_payload)

    def test_run_suite_one_start_per_area_serialized_and_honest_outcomes(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-crossings-suite-") as tmp:
            census_path, rows_path = _write_synthetic_inputs(tmp)
            cases = playtest.discover_crossing_cases(census_path, rows_path)

        harness = _FakeHarness()
        seen_calls: list[tuple[int, int, float | None]] = []

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            seen_calls.append((case["area"], case["quest"], case.get("settle")))
            if case["quest"] == 102:
                return {"status": "not reachable", "reason": "already complete in seed", "evidence": {"state": 4}}
            if case["quest"] == 103:
                return {"status": "failed", "reason": "did not complete after verified box entry", "evidence": {"crossed": True}}
            return {"status": "observed", "reason": "moved 3 -> 4 after verified box entry", "evidence": {"crossed": True}}

        # Even with players=3, quest cases must stay serialized (1 bot per area) and share 1 server per area.
        payload, table, code = playtest.run_suite(
            "fake-game", "fake-seed", cases, players=3,
            preflight_fn=lambda _: 16.0, find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(), bot_cls=harness.make_bot_cls(),
            run_case_fn=fake_run_case,
        )

        # Overall exit code must be non-zero because candidates had not reachable + failed.
        self.assertEqual(code, 1)
        self.assertFalse(payload["ok"])
        # Primary server starts: one per area (1, 2, 5), plus 1 isolated retry for failed quest 103 in shared area 2.
        # Quest 102 (not reachable) must NOT be retried or promoted.
        self.assertEqual([r["area"] for r in harness.runs], [1, 2, 2, 5])
        self.assertEqual(len(harness.bots), 4)
        self.assertEqual(seen_calls, [
            (1, 101, None),
            (2, 102, None),
            (2, 103, 2.0),
            (2, 103, 2.0),  # isolated retry for failed shared-area case
            (5, 109, None),
        ])
        statuses = {row["quest"]: row["status"] for row in payload["rows"]}
        self.assertEqual(statuses, {101: "observed", 102: "not reachable", 103: "failed", 109: "observed"})
        by_quest = {row["quest"]: row for row in payload["rows"]}
        self.assertNotIn("retry", by_quest[102])
        self.assertEqual(by_quest[103]["retry"]["status"], "failed")
        self.assertIn("not reachable 1/4", table)
        self.assertIn("failed 1/4", table)
        self.assertIn("observed 2/4", table)


if __name__ == "__main__":
    unittest.main()
