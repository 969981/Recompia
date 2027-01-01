#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for regression_coverage.py: python -B -m unittest tools/coop-test/test_regression_coverage.py"""
from __future__ import annotations

import contextlib
import io
import json
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import regression_coverage as rc  # noqa: E402

HEADER = (
    "| ID | Symptom | Issues | Setup, action, and expected observable "
    "| Existing scenario | Gap & required layer |"
)
SEP = "|---|---|---|---|---|---|"


def _make_catalog(body: str) -> str:
    return f"# Test Catalog\n\n## Group A\n\n{body}\n"


def _run_cli(argv: list[str]) -> tuple[int, str, str]:
    stdout = io.StringIO()
    stderr = io.StringIO()
    with contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr):
        code = rc.main(argv)
    return code, stdout.getvalue(), stderr.getvalue()


class RealCatalogTests(unittest.TestCase):
    def test_real_catalog_parses_and_renders_plain_and_json(self):
        tools_dir = Path(__file__).resolve().parent
        catalog_path = tools_dir / "regressions.md"

        code_plain, out_plain, err_plain = _run_cli(["--catalog", str(catalog_path)])
        self.assertEqual(code_plain, 0, err_plain)
        self.assertEqual(err_plain, "")
        self.assertIn("offline catalog inventory", out_plain.lower())
        self.assertNotIn("passed", out_plain.lower())
        self.assertIsNone(re.search(r"\bpass\b", out_plain, re.IGNORECASE))
        self.assertIsNone(re.search(r"\brun\b", out_plain, re.IGNORECASE))

        code_json, out_json, err_json = _run_cli(
            ["--catalog", str(catalog_path), "--json"]
        )
        self.assertEqual(code_json, 0, err_json)
        self.assertEqual(err_json, "")
        data = json.loads(out_json)

        self.assertEqual(data["scope"], "offline_catalog_inventory")
        self.assertEqual(data["catalog"], "regressions.md")
        self.assertIsNone(data["fixes_check"])

        summary = data["summary"]
        cov = summary["coverage"]
        total = summary["total_rows"]
        self.assertGreater(total, 0)
        self.assertEqual(total, len(data["rows"]))
        self.assertEqual(
            total,
            cov["scripted"] + cov["partial"] + cov["no_script"],
        )
        self.assertEqual(len(summary["ids"]["all"]), total)
        self.assertEqual(len(set(summary["ids"]["all"])), total)

        # Every referenced script exists under tools/coop-test.
        for script_ref in summary["referenced_scripts"]:
            self.assertTrue(
                (tools_dir / script_ref).is_file(),
                f"expected referenced script to exist: {script_ref}",
            )

        # Coverage values are strictly offline labels, never run/passed.
        valid_cov = {"scripted", "partial", "no_script"}
        for row in data["rows"]:
            self.assertIn(row["coverage"], valid_cov)


class SyntheticCatalogTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_dir = Path(self._tmp.name)
        (self.tmp_dir / "scenarios").mkdir()
        (self.tmp_dir / "scenarios" / "alpha.py").write_text("# stub\n", encoding="utf-8")
        (self.tmp_dir / "scenarios" / "beta.py").write_text("# stub\n", encoding="utf-8")
        (self.tmp_dir / "probe.py").write_text("# stub\n", encoding="utf-8")

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def _write_catalog(self, content: str) -> Path:
        path = self.tmp_dir / "regressions.md"
        path.write_text(content, encoding="utf-8")
        return path

    def test_coverage_classification_visual_needs_and_json_shape(self):
        catalog = self._write_catalog(
            _make_catalog(
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | First symptom | #1001, #1002 (note) | Setup A | `scenarios/alpha.py` (`one`) | **Real client** (covered). Animation requires **Visual (rendered)**. |",
                        "| A2 | Second symptom | — | Setup B | `scenarios/beta.py`, `probe.py` *(partial)* | **Server-side** (gap: partial only). |",
                        "| A3 | Third symptom | #1003 | Setup C \\| extra | None | **Visual (rendered)** (gap: rendered only). |",
                        "",
                        "```markdown",
                        "| BAD | should be ignored inside code fence |",
                        "```",
                    ]
                )
            )
        )

        code, out_json, err = _run_cli(["--catalog", str(catalog), "--json"])
        self.assertEqual(code, 0, err)
        data = json.loads(out_json)
        summary = data["summary"]

        self.assertEqual(summary["total_rows"], 3)
        self.assertEqual(summary["coverage"], {"scripted": 1, "partial": 1, "no_script": 1})
        self.assertEqual(summary["ids"]["scripted"], ["A1"])
        self.assertEqual(summary["ids"]["partial"], ["A2"])
        self.assertEqual(summary["ids"]["no_script"], ["A3"])
        self.assertEqual(summary["ids"]["visual_needed"], ["A1", "A3"])
        self.assertEqual(summary["ids"]["visual_only"], ["A3"])
        self.assertEqual(summary["ids"]["explicit_gap"], ["A2", "A3"])
        self.assertEqual(summary["issues"], ["#1001", "#1002", "#1003"])
        self.assertEqual(summary["issue_count"], 3)
        self.assertEqual(summary["rows_without_issue_count"], 1)
        self.assertEqual(
            summary["referenced_scripts"],
            ["probe.py", "scenarios/alpha.py", "scenarios/beta.py"],
        )

        code_plain, out_plain, err_plain = _run_cli(["--catalog", str(catalog)])
        self.assertEqual(code_plain, 0, err_plain)
        self.assertIn("Total rows: 3 | Scripted: 1 | Partial: 1 | No script: 1", out_plain)
        self.assertIn("Visual needed: 2 (visual-only: 1)", out_plain)
        self.assertIn("#1001, #1002", out_plain)
        self.assertIn("yes (only)", out_plain)
        self.assertNotIn("passed", out_plain.lower())

    def test_duplicate_ids_fail_clearly(self):
        catalog = self._write_catalog(
            _make_catalog(
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | First | #1001 | Setup | None | **Real client** (gap). |",
                        "| a1 | Duplicate case | #1002 | Setup | None | **Real client** (gap). |",
                    ]
                )
            )
        )
        code, out, err = _run_cli(["--catalog", str(catalog)])
        self.assertEqual(code, 1)
        self.assertEqual(out, "")
        self.assertIn("duplicate regression ID", err)
        self.assertIn("a1", err)

    def test_stale_script_reference_fails_clearly(self):
        catalog = self._write_catalog(
            _make_catalog(
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | Stale script | #1001 | Setup | `scenarios/missing.py` | **Real client** (gap). |",
                    ]
                )
            )
        )
        code, out, err = _run_cli(["--catalog", str(catalog)])
        self.assertEqual(code, 1)
        self.assertEqual(out, "")
        self.assertIn("stale script reference", err)
        self.assertIn("scenarios/missing.py", err)

    def test_path_traversal_script_reference_fails_clearly(self):
        catalog = self._write_catalog(
            _make_catalog(
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | Bad path | #1001 | Setup | `../escape.py` | **Real client** (gap). |",
                    ]
                )
            )
        )
        code, _out, err = _run_cli(["--catalog", str(catalog)])
        self.assertEqual(code, 1)
        self.assertIn("relative to tools dir", err)

    def test_non_none_scenario_without_script_fails_clearly(self):
        catalog = self._write_catalog(
            _make_catalog(
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | Missing script path | #1001 | Setup | planned soon | **Real client** (gap). |",
                    ]
                )
            )
        )
        code, _out, err = _run_cli(["--catalog", str(catalog)])
        self.assertEqual(code, 1)
        self.assertIn("references no .py script", err)

    def test_malformed_tables_fail_clearly(self):
        cases = [
            (
                "wrong column count in row",
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | Only three | #1001 |",
                    ]
                ),
                "expected 6 columns, got 3",
            ),
            (
                "missing separator row",
                "\n".join(
                    [
                        HEADER,
                        "| A1 | S | #1001 | Setup | None | **Real client** |",
                    ]
                ),
                "invalid table separator row",
            ),
            (
                "wrong header names",
                "\n".join(
                    [
                        "| ID | Wrong | Issues | Setup | Existing scenario | Gap |",
                        SEP,
                        "| A1 | S | #1001 | Setup | None | **Real client** |",
                    ]
                ),
                "unexpected table headers",
            ),
            (
                "row missing trailing pipe",
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | S | #1001 | Setup | None | **Real client**",
                    ]
                ),
                "malformed table row",
            ),
            (
                "empty table",
                "\n".join([HEADER, SEP]),
                "no data rows",
            ),
            (
                "no tables at all",
                "Just prose without any markdown table.",
                "no regression tables",
            ),
        ]
        for name, body, expected_err in cases:
            with self.subTest(case=name):
                catalog = self._write_catalog(body)
                code, out, err = _run_cli(["--catalog", str(catalog)])
                self.assertEqual(code, 1)
                self.assertEqual(out, "")
                self.assertIn(expected_err, err)


class FixesCheckPrivacyTests(unittest.TestCase):
    def setUp(self) -> None:
        self._tmp = tempfile.TemporaryDirectory()
        self.tmp_dir = Path(self._tmp.name)
        self.catalog = self.tmp_dir / "regressions.md"
        self.catalog.write_text(
            _make_catalog(
                "\n".join(
                    [
                        HEADER,
                        SEP,
                        "| A1 | Symptom one | #2001 | Setup | None | **Real client** (gap). |",
                        "| A2 | Symptom two | #2002 | Setup | None | **Real client** (gap). |",
                    ]
                )
            ),
            encoding="utf-8",
        )

    def tearDown(self) -> None:
        self._tmp.cleanup()

    def test_fixes_flags_unlisted_issues_without_leaking_text_or_path(self):
        secret_dir = self.tmp_dir / "secret-vault-999"
        secret_dir.mkdir()
        fixes_file = secret_dir / "private-tracker-xyz.md"
        secret_marker = "CONFIDENTIAL_NOTE_TOKEN_777"
        fixes_file.write_text(
            "\n".join(
                [
                    "# Private Tracker",
                    "",
                    "Merged in PR #9999 outside tables (must not be flagged).",
                    "",
                    "| Group | Notes | Tracked |",
                    "|---|---|---|",
                    f"| G1 | {secret_marker} (PR #8888) | #2001, #2003 |",
                    "| G2 | Another secret line | #2002, #2004 |",
                ]
            ),
            encoding="utf-8",
        )

        for extra_args in ([], ["--json"]):
            with self.subTest(extra_args=extra_args):
                code, out, err = _run_cli(
                    ["--catalog", str(self.catalog), "--fixes", str(fixes_file), *extra_args]
                )
                self.assertEqual(code, 0, err)
                self.assertEqual(err, "")
                # Never leak private path, filename, or private text.
                self.assertNotIn("secret-vault-999", out)
                self.assertNotIn("private-tracker-xyz.md", out)
                self.assertNotIn(secret_marker, out)
                self.assertNotIn("Another secret line", out)
                self.assertNotIn("#9999", out)
                self.assertNotIn("#8888", out)

                if "--json" in extra_args:
                    data = json.loads(out)
                    self.assertEqual(
                        data["fixes_check"],
                        {
                            "checked": True,
                            "tracked_issue_count": 4,
                            "unlisted_issue_count": 2,
                            "unlisted_issues": ["#2003", "#2004"],
                        },
                    )
                else:
                    self.assertIn("Unlisted issue refs (2 of 4 tracked): #2003, #2004", out)

    def test_fixes_errors_do_not_leak_path_or_contents(self):
        missing = self.tmp_dir / "secret-missing-path" / "private.md"
        code, out, err = _run_cli(
            ["--catalog", str(self.catalog), "--fixes", str(missing)]
        )
        self.assertEqual(code, 1)
        self.assertEqual(out, "")
        self.assertIn("--fixes: unable to read file", err)
        self.assertNotIn("secret-missing-path", err)
        self.assertNotIn("private.md", err)

        bad_fixes = self.tmp_dir / "secret-bad-file.md"
        bad_fixes.write_text(
            "| Col1 | Col2 |\n|---|---|\n| SECRET_CONTENT_ABC |\n",
            encoding="utf-8",
        )
        code2, out2, err2 = _run_cli(
            ["--catalog", str(self.catalog), "--fixes", str(bad_fixes)]
        )
        self.assertEqual(code2, 1)
        self.assertEqual(out2, "")
        self.assertIn("--fixes", err2)
        self.assertNotIn("secret-bad-file.md", err2)
        self.assertNotIn("SECRET_CONTENT_ABC", err2)


if __name__ == "__main__":
    unittest.main()
