#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for compare_playtests.py (fixtures + actual playtest.py producer schema):
python -B -m unittest tools/coop-test/test_compare_playtests.py
"""
from __future__ import annotations

import contextlib
import copy
import io
import json
import os
import sys
import tempfile
import unittest
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare_playtests as cmp_mod  # noqa: E402
import playtest  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402


def _make_row(
    name: str,
    *,
    kind: str = "world",
    area: int = 0,
    player: int = 1,
    status: str = "observed",
    reason: str = "",
    resources: list[str] | None = None,
    quest: int | None = None,
    read_only: bool | None = None,
    retry: dict[str, Any] | None = None,
    evidence: dict[str, Any] | None = None,
    **extra: Any,
) -> dict[str, Any]:
    row: dict[str, Any] = {
        "name": name,
        "kind": kind,
        "area": area,
        "resources": [] if resources is None else list(resources),
        "status": status,
        "reason": reason,
        "evidence": {} if evidence is None else dict(evidence),
        "player": player,
    }
    if kind == "quest":
        row["quest"] = 214 if quest is None else quest
    elif quest is not None:
        row["quest"] = quest
    if read_only is not None:
        row["read_only"] = read_only
    if retry is not None:
        row["retry"] = retry
    row.update(extra)
    return row


def _make_report(
    rows: list[dict[str, Any]] | None = None,
    *,
    players: int = 1,
    elapsed_s: float = 12.0,
    groups_elapsed_s: float | None = None,
    retries_elapsed_s: float = 0.0,
    cases_per_hour: float | None = 900.0,
    server_peak_gib: float | None = 3.2,
    avail_phys_gib: float | None = 16.0,
    executed_cases: int | None = None,
    ok: bool | None = None,
    exit_code: int | None = None,
    alarms: list[str] | None = None,
    problems: list[str] | None = None,
    error: str | None = None,
    runs: list[dict[str, Any]] | None = None,
) -> dict[str, Any]:
    if rows is None:
        rows = [
            _make_row("world", kind="world", area=0, player=1),
            _make_row("movement", kind="movement", area=0, player=min(2, players)),
            _make_row("quest-214", kind="quest", area=2, player=1, resources=["quest"], quest=214),
        ]
    g_el = elapsed_s if groups_elapsed_s is None else groups_elapsed_s
    exec_cnt = len(rows) if executed_cases is None else executed_cases
    al = [] if alarms is None else list(alarms)
    pr = [] if problems is None else list(problems)
    all_obs = bool(rows) and all(r.get("status") == "observed" and "retry" not in r for r in rows)
    clean = all_obs and not al and not pr and error is None
    rep_ok = clean if ok is None else ok
    rep_code = (0 if rep_ok else 1) if exit_code is None else exit_code
    if runs is None:
        runs = [
            {
                "label": "group-1",
                "area": 0,
                "shared": len(rows) > 1,
                "retry": False,
                "cases": [r["name"] for r in rows if isinstance(r, dict) and isinstance(r.get("name"), str)],
                "elapsed_s": g_el,
                "cases_per_hour": cases_per_hour,
                "server_peak_gib": server_peak_gib,
                "avail_phys_gib": avail_phys_gib,
                "exit_codes": {"server": 0, "bots": {"bot1": 0}},
                "alarms": [],
                "problems": [],
                "error": None,
            }
        ]
    retry_runs = [r for r in runs if isinstance(r, dict) and r.get("retry")]
    payload: dict[str, Any] = {
        "scope": playtest.SCOPE,
        "ok": rep_ok,
        "exit_code": rep_code,
        "avail_phys_gib": avail_phys_gib,
        "players": players,
        "metrics": {
            "total_elapsed_s": elapsed_s,
            "groups": {
                "count": len([r for r in runs if isinstance(r, dict) and not r.get("retry")]),
                "cases": exec_cnt,
                "elapsed_s": g_el,
                "cases_per_hour": cases_per_hour,
                "server_peak_gib": server_peak_gib,
            },
            "retries": {
                "count": len(retry_runs),
                "cases": len(retry_runs),
                "elapsed_s": retries_elapsed_s,
                "cases_per_hour": None,
                "server_peak_gib": None,
            },
            "server_peak_gib": server_peak_gib,
        },
        "rows": rows,
        "runs": runs,
        "alarms": al,
        "problems": pr,
        "exit_codes": [r["exit_codes"] for r in runs if isinstance(r, dict) and "exit_codes" in r],
    }
    if error is not None:
        payload["error"] = error
    return payload


class ComparePlaytestsFixtureTests(unittest.TestCase):
    def _assert_max_width(self, text: str, limit: int = 120) -> None:
        for line in text.splitlines():
            self.assertLessEqual(len(line), limit, f"line exceeds {limit} cols ({len(line)}): {line!r}")

    def _assert_deltas_withheld(self, result: dict[str, Any], text: str) -> None:
        self.assertFalse(result["ok"])
        self.assertFalse(result["conclusive"])
        self.assertEqual(result["exit_code"], 1)
        self.assertFalse(result["setup_equivalence_claimed"])
        self.assertFalse(result["speed_gain_claimed"])
        comp = result["comparison"]
        for key in (
            "elapsed_delta_s",
            "elapsed_ratio",
            "throughput_delta_cph",
            "throughput_ratio",
            "server_peak_gib_delta",
        ):
            self.assertIsNone(comp[key], f"expected {key} to be None on inconclusive run")
        self.assertIn("inconclusive", text.lower())
        self.assertIn("no claim of setup equivalence or speed gain", text.lower())
        self.assertIn("deltas: withheld", text.lower())

    def test_conclusive_matched_reports_metrics_and_no_setup_equivalence_claim(self) -> None:
        solo = _make_report(players=1, elapsed_s=12.0, cases_per_hour=900.0, server_peak_gib=3.0)
        batched = _make_report(
            rows=[
                _make_row("quest-214", kind="quest", area=2, player=1, resources=["quest"], quest=214),
                _make_row("world", kind="world", area=0, player=1),
                _make_row("movement", kind="movement", area=0, player=2),
            ],
            players=2,
            elapsed_s=8.0,
            cases_per_hour=1350.0,
            server_peak_gib=3.4,
        )
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)

        self.assertTrue(res["ok"])
        self.assertTrue(res["conclusive"])
        self.assertEqual(res["exit_code"], 0)
        self.assertFalse(res["setup_equivalence_claimed"])
        self.assertEqual(res["comparison"]["matched_cases"], 3)
        self.assertEqual(res["comparison"]["outcome_changes"], 0)
        self.assertEqual(res["comparison"]["elapsed_delta_s"], -4.0)
        self.assertEqual(res["comparison"]["elapsed_ratio"], 1.5)
        self.assertEqual(res["comparison"]["throughput_delta_cph"], 450.0)
        self.assertEqual(res["comparison"]["throughput_ratio"], 1.5)
        self.assertEqual(res["comparison"]["server_peak_gib_delta"], 0.4)

        self.assertIn("server side only", text.lower())
        self.assertIn("not a pass", text.lower())
        self.assertNotIn("passed", text.lower())
        self.assertIn("setup equivalence is not proven", text.lower())
        self.assertIn("12.00s", text)
        self.assertIn("8.00s", text)
        self.assertIn("900.0 cases/h", text)
        self.assertIn("1350.0 cases/h", text)
        self.assertIn("3.00 GiB", text)
        self.assertIn("3.40 GiB", text)
        self.assertIn("+0.40 GiB", text)

    def test_unmeasured_memory_and_throughput_reported_cleanly(self) -> None:
        solo = _make_report(players=1, elapsed_s=0.0, cases_per_hour=None, server_peak_gib=None)
        batched = _make_report(players=2, elapsed_s=0.0, cases_per_hour=None, server_peak_gib=3.1)
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)

        self.assertTrue(res["conclusive"])
        self.assertEqual(res["exit_code"], 0)
        self.assertIsNone(res["comparison"]["elapsed_ratio"])
        self.assertIsNone(res["comparison"]["throughput_delta_cph"])
        self.assertIsNone(res["comparison"]["throughput_ratio"])
        self.assertIsNone(res["comparison"]["server_peak_gib_delta"])
        self.assertIn("not measured", text)

    def test_outcome_change_with_retry_fails_closed_and_withholds_deltas(self) -> None:
        solo = _make_report(players=1, elapsed_s=20.0, cases_per_hour=540.0, server_peak_gib=3.0)
        batched_rows = [
            _make_row("world", kind="world", area=0, player=1),
            _make_row(
                "movement",
                kind="movement",
                area=0,
                player=2,
                status="failed",
                reason="stalled under contention",
                retry={"status": "observed", "reason": "ok alone", "elapsed_s": 5.0, "server_peak_gib": 3.1},
            ),
            _make_row("quest-214", kind="quest", area=2, player=1, resources=["quest"], quest=214),
        ]
        batched = _make_report(
            rows=batched_rows,
            players=2,
            elapsed_s=15.0,
            groups_elapsed_s=10.0,
            retries_elapsed_s=5.0,
            cases_per_hour=1080.0,
            server_peak_gib=3.3,
        )
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)
        self._assert_deltas_withheld(res, text)
        self.assertEqual(res["comparison"]["outcome_changes"], 1)
        self.assertEqual(res["batched"]["retry_count"], 1)
        self.assertIn("failed (retry: observed)", text)
        self.assertIn("changed", text)
        self.assertIn("retries 5.00s", text)

    def test_missing_cases_in_either_direction_fail_closed(self) -> None:
        solo = _make_report(
            rows=[
                _make_row("world", kind="world", area=0),
                _make_row("movement", kind="movement", area=0),
            ],
            players=1,
        )
        batched = _make_report(
            rows=[
                _make_row("world", kind="world", area=0),
                _make_row("quest-214", kind="quest", area=2, resources=["quest"], quest=214),
            ],
            players=2,
        )
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)
        self._assert_deltas_withheld(res, text)
        self.assertEqual(res["comparison"]["missing_in_batched"], ["movement"])
        self.assertEqual(res["comparison"]["missing_in_solo"], ["quest-214"])
        self.assertIn("missing in batched", text)
        self.assertIn("missing in solo", text)

    def test_case_definition_mismatch_fails_closed(self) -> None:
        solo = _make_report(rows=[_make_row("world", kind="world", area=0)], players=1)
        batched = _make_report(rows=[_make_row("world", kind="world", area=2)], players=2)
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)
        self._assert_deltas_withheld(res, text)
        self.assertEqual(res["comparison"]["mismatched_cases"], ["world"])
        self.assertIn("mismatch", text)
        self.assertIn("area 0!=2", text)

    def test_timing_option_mismatch_fails_closed(self) -> None:
        cases = [
            ("world", "world", {"observe": 20}, "observe 10!=20"),
            ("world", "world", {"settle": 0}, "settle 10!=0"),
            ("movement", "movement", {"seconds": 30}, "seconds 45!=30"),
            ("quest-214", "quest", {"settle": 5}, "settle 12!=5"),
            ("quest-214", "quest", {"why_timeout": 25}, "why_timeout 15!=25"),
            ("quest-214", "quest", {"tp_timeout": 15}, "tp_timeout 10!=15"),
            ("quest-214", "quest", {"walk_timeout": 30.5}, "walk_timeout 20!=30.5"),
        ]
        for name, kind, override, expected_diff in cases:
            with self.subTest(kind=kind, override=override):
                base_kw: dict[str, Any] = {"kind": kind, "area": 2 if kind == "quest" else 0}
                if kind == "quest":
                    base_kw["resources"] = ["quest"]
                    base_kw["quest"] = 214
                solo = _make_report(rows=[_make_row(name, **base_kw)], players=1)
                batched = _make_report(rows=[_make_row(name, **base_kw, **override)], players=2)
                res = cmp_mod.compare_reports(solo, batched)
                text = cmp_mod.render(res)
                self._assert_max_width(text)
                self._assert_deltas_withheld(res, text)
                self.assertEqual(res["comparison"]["mismatched_cases"], [name])
                self.assertIn(expected_diff, text)

    def test_default_timing_equals_explicit_and_ignores_report_metadata(self) -> None:
        solo = _make_report(
            rows=[
                _make_row("world", kind="world", area=0, player=1, evidence={"ticks": 10}),
                _make_row("movement", kind="movement", area=0, player=1, evidence={"steps": 5}),
                _make_row("quest-214", kind="quest", area=2, player=1, resources=["quest"], quest=214, evidence={"a": 1}),
            ],
            players=1,
            elapsed_s=12.0,
        )
        batched = _make_report(
            rows=[
                _make_row("world", kind="world", area=0, player=1, settle=10, observe=10.0, evidence={"ticks": 12}),
                _make_row("movement", kind="movement", area=0, player=2, seconds=45.0, evidence={"steps": 9}),
                _make_row(
                    "quest-214",
                    kind="quest",
                    area=2,
                    player=1,
                    resources=["quest"],
                    quest=214,
                    settle=12.0,
                    why_timeout=15,
                    tp_timeout=10.0,
                    walk_timeout=20,
                    evidence={"b": 2},
                ),
            ],
            players=2,
            elapsed_s=8.0,
        )
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)
        self.assertTrue(res["ok"])
        self.assertTrue(res["conclusive"])
        self.assertEqual(res["exit_code"], 0)
        self.assertEqual(res["comparison"]["matched_cases"], 3)
        self.assertEqual(res["comparison"]["mismatched_cases"], [])

    def test_unknown_case_options_and_wrong_kind_flags_fail_closed(self) -> None:
        variants = [
            ("unknown-flag-world", "world", {"extra_flag": True}),
            ("unknown-flag-movement", "movement", {"bogus": 1}),
            ("unknown-flag-quest", "quest", {"extra": "x"}),
            ("wrong-kind-seconds-on-world", "world", {"seconds": 45}),
            ("wrong-kind-observe-on-movement", "movement", {"observe": 10}),
            ("wrong-kind-observe-on-quest", "quest", {"observe": 10}),
            ("wrong-kind-quest-on-world", "world", {"quest": 214}),
        ]
        for label, kind, extra in variants:
            with self.subTest(variant=label):
                base_kw: dict[str, Any] = {"kind": kind, "area": 2 if kind == "quest" else 0}
                if kind == "quest":
                    base_kw["resources"] = ["quest"]
                    base_kw["quest"] = 214
                solo = _make_report(rows=[_make_row("c1", **base_kw)], players=1)
                batched = _make_report(rows=[_make_row("c1", **base_kw, **extra)], players=2)
                res = cmp_mod.compare_reports(solo, batched)
                text = cmp_mod.render(res)
                self._assert_max_width(text)
                self._assert_deltas_withheld(res, text)
                self.assertFalse(res["batched"]["valid"])
                self.assertIn("unknown option", "; ".join(res["reasons"]))

    def test_invalid_timing_numbers_fail_closed(self) -> None:
        variants: list[tuple[str, str, dict[str, Any]]] = [
            ("negative-settle", "world", {"settle": -1}),
            ("zero-observe", "world", {"observe": 0}),
            ("over-max-observe", "world", {"observe": 601}),
            ("string-observe", "world", {"observe": "10"}),
            ("bool-settle", "world", {"settle": True}),
            ("none-settle", "world", {"settle": None}),
            ("zero-seconds", "movement", {"seconds": 0}),
            ("negative-seconds", "movement", {"seconds": -5}),
            ("nan-seconds", "movement", {"seconds": float("nan")}),
            ("inf-why", "quest", {"why_timeout": float("inf")}),
            ("zero-tp", "quest", {"tp_timeout": 0}),
            ("over-max-walk", "quest", {"walk_timeout": 600.5}),
            ("zero-quest-id", "quest", {"quest": 0}),
        ]
        for label, kind, bad_opt in variants:
            with self.subTest(variant=label):
                base_kw: dict[str, Any] = {"kind": kind, "area": 2 if kind == "quest" else 0}
                if kind == "quest":
                    base_kw["resources"] = ["quest"]
                    base_kw["quest"] = 214
                solo = _make_report(rows=[_make_row("c1", **base_kw)], players=1)
                batched_kw = {**base_kw, **bad_opt}
                batched = _make_report(rows=[_make_row("c1", **batched_kw)], players=2)
                res = cmp_mod.compare_reports(solo, batched)
                text = cmp_mod.render(res)
                self._assert_max_width(text)
                self._assert_deltas_withheld(res, text)
                self.assertFalse(res["batched"]["valid"])

    def test_duplicate_cases_fail_closed(self) -> None:
        solo = _make_report(
            rows=[_make_row("world", kind="world", area=0), _make_row("world", kind="world", area=0)],
            players=1,
        )
        batched = _make_report(rows=[_make_row("world", kind="world", area=0)], players=2)
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text)
        self._assert_deltas_withheld(res, text)
        self.assertEqual(res["solo"]["duplicate_cases"], ["world"])
        self.assertIn("duplicate", text)

    def test_unreachable_tool_fault_and_same_failure_fail_closed(self) -> None:
        for bad_status in ("failed", "not reachable", "tool fault"):
            with self.subTest(bad_status=bad_status):
                solo = _make_report(rows=[_make_row("world", status=bad_status, reason="sym")], players=1)
                batched = _make_report(rows=[_make_row("world", status=bad_status, reason="sym")], players=2)
                res = cmp_mod.compare_reports(solo, batched)
                text = cmp_mod.render(res)
                self._assert_max_width(text)
                self._assert_deltas_withheld(res, text)
                self.assertEqual(res["comparison"]["outcome_changes"], 0)
                self.assertIn(bad_status, text)

    def test_unexecuted_cases_fail_closed(self) -> None:
        solo = _make_report(players=1)
        # Case 1: metrics.groups.cases < len(rows)
        batched_short = _make_report(players=2, executed_cases=2)
        res1 = cmp_mod.compare_reports(solo, batched_short)
        self._assert_deltas_withheld(res1, cmp_mod.render(res1))

        # Case 2: case omitted from primary runs
        batched_omitted = _make_report(players=2)
        batched_omitted["runs"][0]["cases"] = ["world", "movement"]
        res2 = cmp_mod.compare_reports(solo, batched_omitted)
        self._assert_deltas_withheld(res2, cmp_mod.render(res2))
        self.assertIn("quest-214", res2["batched"]["unexecuted_cases"])

        # Case 3: runs empty
        batched_empty_runs = _make_report(players=2, runs=[], executed_cases=0)
        res3 = cmp_mod.compare_reports(solo, batched_empty_runs)
        self._assert_deltas_withheld(res3, cmp_mod.render(res3))

    def test_malformed_reports_and_run_faults_fail_closed(self) -> None:
        good = _make_report(players=1)
        bad_variants: list[tuple[str, Any]] = [
            ("non-dict", ["not", "an", "object"]),
            ("empty-rows", {**copy.deepcopy(good), "rows": []}),
            ("bad-scope", {**copy.deepcopy(good), "scope": "fake scope"}),
            ("bad-status-passed", _make_report(rows=[_make_row("world", status="passed")])),
            ("bad-metrics", {**copy.deepcopy(good), "metrics": "bad"}),
            ("alarms", _make_report(players=2, alarms=["server crash line"])),
            ("problems", _make_report(players=2, problems=["leftover temp dir"])),
            ("error", _make_report(players=2, error="preflight failed")),
            ("ok-false", _make_report(players=2, ok=False, exit_code=1)),
            (
                "unexpected-retry-on-observed",
                _make_report(
                    rows=[_make_row("world", status="observed", retry={"status": "observed"})],
                    players=2,
                    ok=True,
                    exit_code=0,
                ),
            ),
        ]
        for label, codes in (("quick", {"server": None, "bots": {"bot1": 0}}),
                             ("missing bot", {"server": 0, "bots": {}}),
                             ("unknown bot exit", {"server": 0, "bots": {"bot1": None}})):
            incomplete = copy.deepcopy(good)
            incomplete["runs"][0]["exit_codes"] = codes
            bad_variants.append((label, incomplete))
        for name, bad in bad_variants:
            with self.subTest(name=name):
                res = cmp_mod.compare_reports(good, bad)
                text = cmp_mod.render(res)
                self._assert_max_width(text)
                self._assert_deltas_withheld(res, text)

    def test_file_errors_and_nan_json_fail_closed_cleanly_in_cli(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-cmp-bad-") as tmp:
            valid_path = os.path.join(tmp, "solo.json")
            nan_path = os.path.join(tmp, "nan.json")
            missing_path = os.path.join(tmp, "does-not-exist.json")
            with open(valid_path, "w", encoding="utf-8") as f:
                json.dump(_make_report(players=1), f)
            with open(nan_path, "w", encoding="utf-8") as f:
                f.write('{"scope": "server side only, uncalibrated evidence", "elapsed_s": NaN}')

            for bad_path in (nan_path, missing_path):
                with self.subTest(bad_path=os.path.basename(bad_path)):
                    buf = io.StringIO()
                    with contextlib.redirect_stdout(buf):
                        rc = cmp_mod.main([valid_path, bad_path, "--json"])
                    self.assertEqual(rc, 1)
                    parsed = json.loads(buf.getvalue())
                    self.assertFalse(parsed["ok"])
                    self.assertFalse(parsed["conclusive"])
                    self.assertIsNone(parsed["comparison"]["elapsed_ratio"])

    def test_long_case_names_and_reasons_stay_within_120_columns(self) -> None:
        long_name = "very-long-case-name-exceeding-twenty-eight-characters"
        solo = _make_report(rows=[_make_row(long_name, status="observed")], players=1)
        batched = _make_report(
            rows=[
                _make_row(
                    long_name,
                    status="failed",
                    reason="extremely verbose failure detail " * 6,
                    retry={"status": "observed", "reason": "verbose isolated retry note " * 4},
                )
            ],
            players=3,
        )
        res = cmp_mod.compare_reports(solo, batched)
        text = cmp_mod.render(res)
        self._assert_max_width(text, 120)
        self._assert_deltas_withheld(res, text)


class ComparePlaytestsProducerIntegrationTests(unittest.TestCase):
    """Verify compare_playtests.py directly against real playtest.py result.json output."""

    def _run_producer(
        self,
        out_dir: str,
        cases: list[dict[str, Any]],
        *,
        players: int,
        harness: _FakeHarness,
        run_case_fn: Any,
    ) -> str:
        payload, _, _ = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases,
            players=players,
            out=out_dir,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=run_case_fn,
        )
        result_path = os.path.join(payload["saved"], "result.json")
        self.assertTrue(os.path.isfile(result_path))
        return result_path

    def test_actual_producer_solo_vs_batched_clean_and_cli_modes(self) -> None:
        cases = playtest.default_cases()
        with tempfile.TemporaryDirectory(prefix="test-cmp-prod-ok-") as tmp:
            solo_json = self._run_producer(
                os.path.join(tmp, "solo"),
                cases,
                players=1,
                harness=_FakeHarness(memory_by_run={0: {"server": 3.1}, 1: {"server": 3.2}}),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {"ok": 1}},
            )
            batched_json = self._run_producer(
                os.path.join(tmp, "batched"),
                cases,
                players=2,
                harness=_FakeHarness(memory_by_run={0: {"server": 3.4}, 1: {"server": 3.2}}),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {"ok": 1}},
            )

            plain_buf = io.StringIO()
            with contextlib.redirect_stdout(plain_buf):
                rc_plain = cmp_mod.main([solo_json, batched_json, "--solo-label", "p1", "--batched-label", "p2"])
            self.assertEqual(rc_plain, 0)
            plain_text = plain_buf.getvalue()
            for line in plain_text.splitlines():
                self.assertLessEqual(len(line), 120)
            self.assertIn("p1 (1p)", plain_text)
            self.assertIn("p2 (2p)", plain_text)
            self.assertIn("3.20 GiB", plain_text)
            self.assertIn("3.40 GiB", plain_text)
            self.assertIn("+0.20 GiB", plain_text)
            self.assertIn("setup equivalence is not proven", plain_text.lower())

            json_buf = io.StringIO()
            with contextlib.redirect_stdout(json_buf):
                rc_json = cmp_mod.main([solo_json, batched_json, "--json"])
            self.assertEqual(rc_json, 0)
            data = json.loads(json_buf.getvalue())
            self.assertTrue(data["ok"])
            self.assertTrue(data["conclusive"])
            self.assertEqual(data["comparison"]["matched_cases"], 3)
            self.assertEqual(data["comparison"]["server_peak_gib_delta"], 0.2)
            self.assertFalse(data["setup_equivalence_claimed"])

    def test_actual_producer_batched_retry_fails_closed(self) -> None:
        cases = playtest.default_cases()
        attempts = {"movement": 0}

        def batched_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            if case["name"] == "movement":
                attempts["movement"] += 1
                if attempts["movement"] == 1:
                    return {"status": "failed", "reason": "shared contention", "evidence": {}}
            return {"status": "observed", "reason": "", "evidence": {"slot": slot}}

        with tempfile.TemporaryDirectory(prefix="test-cmp-prod-retry-") as tmp:
            solo_json = self._run_producer(
                os.path.join(tmp, "solo"),
                cases,
                players=1,
                harness=_FakeHarness(),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
            )
            batched_json = self._run_producer(
                os.path.join(tmp, "batched"),
                cases,
                players=2,
                harness=_FakeHarness(),
                run_case_fn=batched_case,
            )

            res, text, rc = cmp_mod.compare_files(solo_json, batched_json)
            self.assertEqual(rc, 1)
            self.assertFalse(res["ok"])
            self.assertFalse(res["conclusive"])
            self.assertEqual(res["batched"]["retry_count"], 1)
            self.assertEqual(res["comparison"]["outcome_changes"], 1)
            self.assertIsNone(res["comparison"]["elapsed_ratio"])
            self.assertIn("failed (retry: observed)", text)
            self.assertIn("deltas: withheld", text.lower())

    def test_actual_producer_unexecuted_on_server_start_failure_fails_closed(self) -> None:
        cases = playtest.default_cases()
        with tempfile.TemporaryDirectory(prefix="test-cmp-prod-unexec-") as tmp:
            solo_json = self._run_producer(
                os.path.join(tmp, "solo"),
                cases,
                players=1,
                harness=_FakeHarness(),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
            )
            batched_json = self._run_producer(
                os.path.join(tmp, "batched"),
                cases,
                players=2,
                harness=_FakeHarness(fail_server_start_on_run=0),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
            )

            res, text, rc = cmp_mod.compare_files(solo_json, batched_json)
            self.assertEqual(rc, 1)
            self.assertFalse(res["ok"])
            self.assertFalse(res["conclusive"])
            self.assertIsNone(res["comparison"]["elapsed_ratio"])
            self.assertEqual(res["batched"]["executed_cases"], 1)
            self.assertIn("deltas: withheld", text.lower())


if __name__ == "__main__":
    unittest.main()
