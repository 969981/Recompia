#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest_report.py: python -B -m unittest tools/coop-test/test_playtest_report.py"""
from __future__ import annotations

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import playtest_report as report  # noqa: E402


def _row(**overrides):
    base = {
        "name": "World tick",
        "kind": "world",
        "area": 1,
        "player": 1,
        "status": "observed",
        "reason": "",
        "evidence": "daytime +10.0s",
    }
    base.update(overrides)
    return base


class PlaytestReportTests(unittest.TestCase):
    def _assert_max_width(self, text: str, limit: int = 120) -> None:
        for line in text.splitlines():
            self.assertLessEqual(len(line), limit, f"line exceeds {limit} cols ({len(line)}): {line!r}")

    def test_all_observed_exits_zero_and_states_server_only_uncalibrated_scope(self):
        rows = [
            _row(name="World tick", kind="world", area=0, player=1, evidence="daytime +10.0s, 3 NPCs"),
            _row(name="Box quest 214", kind="quest", area=2, player=1, evidence="state 3->4"),
            _row(name="Walk east", kind="movement", area=3, player=4, evidence="moved 12.5u"),
        ]
        self.assertEqual(report.exit_code(rows), 0)
        text = report.render(rows)
        self._assert_max_width(text)
        self.assertIn("server side only", text.lower())
        self.assertIn("uncalibrated", text.lower())
        self.assertIn("not a pass", text.lower())
        self.assertIn("reached 3/3, observed 3/3, failed 0/3, not reachable 0/3, tool fault 0/3", text)
        self.assertIn("World tick", text)
        self.assertIn("Box quest 214", text)
        self.assertIn("Walk east", text)
        # No Retry column or Retries line when there are no retries.
        self.assertNotIn("| Retry", text)
        self.assertNotIn("Retries:", text)

    def test_observed_never_counted_as_passed(self):
        text = report.render([_row()])
        self._assert_max_width(text)
        self.assertNotIn("passed", text.lower())
        self.assertIn("observed 1/1", text)

    def test_empty_and_invalid_containers_exit_nonzero(self):
        for bad in ([], None, "not-a-list", b"bytes", {"name": "x"}, 42):
            with self.subTest(bad=bad):
                self.assertEqual(report.exit_code(bad), 1)
                text = report.render(bad)
                self._assert_max_width(text)
                self.assertIn("server side only", text.lower())

        empty_text = report.render([])
        self.assertIn("reached 0/0, observed 0/0", empty_text)
        self.assertIn("no rows", empty_text)
        self.assertIn("invalid input", report.render(None))

    def test_mixed_statuses_counts_and_compact_reasons(self):
        rows = [
            _row(name="World tick", kind="world", area=1, player=1, status="observed", evidence="daytime +10.0s"),
            _row(
                name="Walk east",
                kind="movement",
                area=2,
                player=1,
                status="failed",
                reason="player position unchanged",
                evidence="delta 0.0u",
            ),
            _row(
                name="Box quest 214",
                kind="quest",
                area=2,
                player=2,
                status="not reachable",
                reason="already finished in seed",
                evidence="state=4",
            ),
            _row(
                name="Area travel",
                kind="world",
                area=3,
                player=3,
                status="tool fault",
                reason="bridge timed out",
                evidence="timeout 10s",
            ),
        ]
        self.assertEqual(report.exit_code(rows), 1)
        text = report.render(rows)
        self._assert_max_width(text)
        # Reached = observed (1) + failed (1) = 2 out of 4; all counts out of total.
        self.assertIn("reached 2/4, observed 1/4, failed 1/4, not reachable 1/4, tool fault 1/4", text)
        self.assertIn("player position unchanged", text)
        self.assertIn("already finished in seed", text)
        self.assertIn("bridge timed out", text)

    def test_isolated_retry_after_failure_retains_original_failure(self):
        rows = [
            _row(
                name="Walk east",
                kind="movement",
                area=2,
                player=1,
                status="failed",
                reason="blocked on first run",
                evidence="delta 0.0u",
                retry={
                    "status": "observed",
                    "reason": "ok when isolated",
                    "evidence": "delta 14.2u",
                },
            ),
        ]
        self.assertEqual(report.exit_code(rows), 1)
        text = report.render(rows)
        self._assert_max_width(text)
        self.assertIn("reached 1/1, observed 0/1, failed 1/1", text)
        self.assertIn("Retries: 1 (1 observed; original status kept)", text)
        self.assertIn("| Retry", text)
        self.assertIn("blocked on first run; retry: ok when isolated", text)

    def test_isolated_retry_failure_on_observed_row_exits_nonzero(self):
        rows = [
            _row(
                name="World tick",
                status="observed",
                retry={"status": "failed", "reason": "stalled on retry"},
            )
        ]
        self.assertEqual(report.exit_code(rows), 1)
        text = report.render(rows)
        self._assert_max_width(text)
        self.assertIn("Retries: 1 (1 failed; original status kept)", text)
        self.assertIn("retry: stalled on retry", text)

    def test_malformed_area_player_and_fields_exit_nonzero(self):
        cases = [
            _row(area="Town"),
            _row(area="1"),
            _row(area=-1),
            _row(area=1.5),
            _row(area=True),
            _row(area=False),
            _row(area=None),
            _row(player=0),
            _row(player=-1),
            _row(player=5),
            _row(player="1"),
            _row(player=True),
            _row(player=None),
            _row(status="passed"),
            _row(status=""),
            _row(status=None),
            _row(kind="combat"),
            _row(kind=None),
            _row(name=""),
            _row(name="   "),
            _row(name=123),
            _row(retry={"status": "ok"}),
            _row(retry="bad"),
            "not-a-dict",
        ]
        for bad in cases:
            with self.subTest(bad=bad):
                self.assertEqual(report.exit_code([bad]), 1)
                text = report.render([bad])
                self._assert_max_width(text)
                self.assertIn("observed 0/1", text)
                self.assertIn("invalid 1/1", text)

    def test_valid_area_zero_and_players_one_to_four(self):
        rows = [_row(name=f"P{p}", area=0, player=p) for p in (1, 2, 3, 4)]
        self.assertEqual(report.exit_code(rows), 0)
        text = report.render(rows)
        self._assert_max_width(text)
        self.assertIn("reached 4/4, observed 4/4", text)

    def test_long_evidence_and_long_fields_stay_within_120_columns(self):
        samples = [{"t": i, "x": i * 1.25, "y": 0.0, "z": -i * 0.5} for i in range(50)]
        rows = [
            _row(
                name="Sampled movement check with a very long descriptive title",
                kind="movement",
                area=2,
                player=1,
                status="observed",
                evidence={"samples": samples, "summary": "50 samples recorded"},
            ),
            _row(
                name="Very long failure case name that should be clamped cleanly",
                kind="quest",
                area=3,
                player=2,
                status="failed",
                reason="first attempt stalled after walking across the plaza " * 4,
                evidence="raw-evidence-" + ("x" * 300),
                retry={
                    "status": "observed",
                    "reason": "succeeded after isolated retry with clean state " * 3,
                    "evidence": samples,
                },
            ),
        ]
        self.assertEqual(report.exit_code(rows), 1)
        text = report.render(rows)
        self._assert_max_width(text, 120)
        # Detailed evidence stays in caller JSON, not dumped into the table.
        self.assertNotIn("raw-evidence-", text)
        self.assertNotIn("50 samples recorded", text)

    def test_generator_input_and_dict_evidence(self):
        def gen():
            yield _row(evidence={"daytime": "+5.0s", "moved": 2})

        self.assertEqual(report.exit_code(gen()), 0)
        text = report.render(gen())
        self._assert_max_width(text)
        self.assertIn("reached 1/1, observed 1/1", text)


if __name__ == "__main__":
    unittest.main()
