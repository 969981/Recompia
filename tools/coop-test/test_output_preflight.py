#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for --out reservation ahead of game launch and save-error handling in playtest.py and bot_probe.py:
python -B -m unittest tools/coop-test/test_output_preflight.py
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_probe  # noqa: E402
from companion import Failure  # noqa: E402
import coop_run  # noqa: E402
import playtest  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402


def _write_text(path: str, text: str) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def _read_text(path: str) -> str:
    with open(path, encoding="utf-8") as f:
        return f.read()


def _run_playtest_main(argv: list[str]) -> tuple[int, str]:
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        rc = playtest.main(argv)
    return rc, buf.getvalue()


def _run_bot_probe_main(argv: list[str]) -> tuple[int, str]:
    buf = io.StringIO()
    with mock.patch.object(sys, "argv", ["bot_probe.py", *argv]), contextlib.redirect_stdout(buf):
        try:
            bot_probe.main()
        except SystemExit as exc:
            code = exc.code if isinstance(exc.code, int) else 1
        else:
            code = 0
    return code, buf.getvalue()


def _make_probe_stubs(
    events: list[str] | None = None,
    *,
    case_result: dict[str, Any] | None = None,
) -> tuple[type, type, Any]:
    """Build lightweight CoopRun, BotProcess, and run_case stubs for offline bot_probe tests."""

    class StubRun:
        def __init__(self, game: str, seed: str, players: int = 0, out: str | None = None, **_: Any) -> None:
            self.out = os.path.abspath(out or "")
            self.server: Any = None
            self.problems: list[str] = []
            self.exit_codes: dict[str, int | None] = {}

        def __enter__(self) -> "StubRun":
            if events is not None:
                events.append("run_enter")
            os.makedirs(self.out, exist_ok=True)
            log_path = os.path.join(self.out, "server.log")
            _write_text(log_path, "clean server log\n")
            self.server = mock.Mock(port=41234, log=log_path)
            return self

        def __exit__(self, *_: Any) -> bool:
            self.exit_codes["server"] = 0
            return False

        def alarms(self) -> list[str]:
            return []

    class StubBot:
        def __init__(self, bot_exe: str, addr: str, srv_log: str, work_dir: str, *_: Any, **__: Any) -> None:
            if events is not None:
                events.append("bot_start")
            os.makedirs(work_dir, exist_ok=True)
            _write_text(os.path.join(work_dir, "bot.log"), "clean bot log\n")

        def wait_ready(self, server: Any, timeout_s: float = 45.0) -> tuple[int, dict[str, Any]]:
            return 1, {"x": 0.0, "y": 0.0, "z": 0.0}

        def stop(self) -> int:
            return 0

    res = case_result or {"status": bot_probe.OBSERVED, "reason": "ok", "evidence": {"ticks": 3}}

    def stub_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
        if events is not None:
            events.append("run_case")
        return dict(res)

    return StubRun, StubBot, stub_run_case


class PlaytestOutputPreflightTests(unittest.TestCase):
    def test_reserves_out_before_bot_preflight_or_launch_and_preserves_fresh_outputs(self) -> None:
        with tempfile.TemporaryDirectory(prefix="pt-out-preflight-") as tmp:
            out_dir = os.path.join(tmp, "out")
            os.makedirs(out_dir)
            prior_files = {
                "report.txt": "prior report\n",
                "result.json": '{"ok": true, "prior": 1}\n',
                "keep.txt": "untouched\n",
            }
            for name, content in prior_files.items():
                _write_text(os.path.join(out_dir, name), content)

            events: list[str] = []
            orig_reserve = coop_run._reserve_out_dir

            def tracked_reserve(path: str) -> str:
                events.append("reserve")
                return orig_reserve(path)

            def tracked_find_bot(*_: Any) -> str:
                events.append("find_bot")
                return "fake-bot.exe"

            def tracked_preflight(_: float) -> float:
                events.append("preflight")
                return 16.0

            saved_dirs: list[str] = []
            for run_idx in range(2):
                harness = _FakeHarness()
                with mock.patch.object(playtest, "_reserve_out_dir", side_effect=tracked_reserve):
                    payload, _, code = playtest.run_suite(
                        "fake-game",
                        "fake-seed",
                        [{"name": "world", "kind": "world", "area": 0, "resources": []}],
                        out=out_dir,
                        preflight_fn=tracked_preflight,
                        find_bot_fn=tracked_find_bot,
                        run_cls=harness.make_run_cls(),
                        bot_cls=harness.make_bot_cls(),
                        run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {"run": run_idx}},
                    )
                self.assertEqual(code, 0)
                saved = payload["saved"]
                self.assertEqual(os.path.dirname(saved), os.path.abspath(out_dir))
                self.assertTrue(os.path.basename(saved).startswith("run-"))
                self.assertTrue(os.path.isfile(os.path.join(saved, "report.txt")))
                self.assertTrue(os.path.isfile(os.path.join(saved, "result.json")))
                self.assertTrue(os.path.isfile(os.path.join(saved, "01-group-1", "server.log")))
                self.assertTrue(os.path.isfile(os.path.join(saved, "01-group-1", "bot-1.log")))
                saved_dirs.append(saved)

            self.assertNotEqual(saved_dirs[0], saved_dirs[1])
            self.assertEqual(events[:3], ["reserve", "find_bot", "preflight"])
            for name, content in prior_files.items():
                self.assertEqual(_read_text(os.path.join(out_dir, name)), content)

    def test_rejects_file_junction_symlink_and_mkdir_error_before_starting_games(self) -> None:
        with tempfile.TemporaryDirectory(prefix="pt-out-reject-") as tmp:
            file_out = os.path.join(tmp, "existing-file")
            _write_text(file_out, "do not touch")

            bad_targets: list[tuple[str, str]] = [
                (file_out, "not a folder"),
                (os.path.join(file_out, "nested"), "non-folder ancestor"),
            ]

            junction: str | None = None
            real_target = os.path.join(tmp, "real-target")
            os.makedirs(real_target)
            _write_text(os.path.join(real_target, "keep.txt"), "safe")
            if sys.platform == "win32":
                import _winapi

                junction = os.path.join(tmp, "out-junction")
                _winapi.CreateJunction(real_target, junction)
                bad_targets.append((junction, "symlink or junction"))
                bad_targets.append((os.path.join(junction, "child"), "symlink or junction"))

            try:
                for target, expected_err in bad_targets:
                    harness = _FakeHarness()
                    payload, table, code = playtest.run_suite(
                        "fake-game",
                        "fake-seed",
                        [{"name": "world", "kind": "world", "area": 0, "resources": []}],
                        out=target,
                        preflight_fn=lambda _: self.fail("preflight must not run on bad --out"),
                        find_bot_fn=lambda *_: self.fail("find_bot must not run on bad --out"),
                        run_cls=harness.make_run_cls(),
                        bot_cls=harness.make_bot_cls(),
                        run_case_fn=lambda *_: self.fail("run_case must not run on bad --out"),
                    )
                    self.assertEqual(code, 1, target)
                    self.assertFalse(payload["ok"], target)
                    self.assertNotIn("saved", payload, target)
                    self.assertEqual(len(harness.runs), 0, target)
                    self.assertEqual(len(harness.bots), 0, target)
                    self.assertEqual(payload["rows"][0]["status"], "tool fault", target)
                    self.assertIn(expected_err, payload["error"], target)
                    self.assertIn("tool fault 1/1", table, target)

                # Simulated symlink check (covers non-admin / cross-platform symlink rejection too).
                sym_out = os.path.join(tmp, "sym-out")
                os.makedirs(sym_out)
                with mock.patch.object(coop_run, "_is_link", side_effect=lambda p: os.path.abspath(p) == os.path.abspath(sym_out)):
                    harness = _FakeHarness()
                    payload, _, code = playtest.run_suite(
                        "fake-game",
                        "fake-seed",
                        [{"name": "world", "kind": "world", "area": 0, "resources": []}],
                        out=sym_out,
                        preflight_fn=lambda _: self.fail("preflight must not run on symlink --out"),
                        find_bot_fn=lambda *_: self.fail("find_bot must not run on symlink --out"),
                        run_cls=harness.make_run_cls(),
                        bot_cls=harness.make_bot_cls(),
                        run_case_fn=lambda *_: self.fail("run_case must not run on symlink --out"),
                    )
                self.assertEqual(code, 1)
                self.assertEqual(payload["rows"][0]["status"], "tool fault")
                self.assertIn("symlink or junction", payload["error"])
                self.assertEqual(len(harness.runs), 0)

                # Directory creation error (PermissionError on os.makedirs) rejects before starting games.
                blocked_out = os.path.join(tmp, "blocked-out")
                with mock.patch.object(os, "makedirs", side_effect=PermissionError("denied")):
                    harness = _FakeHarness()
                    payload_b, _, code_b = playtest.run_suite(
                        "fake-game",
                        "fake-seed",
                        [{"name": "world", "kind": "world", "area": 0, "resources": []}],
                        out=blocked_out,
                        preflight_fn=lambda _: self.fail("preflight must not run on mkdir error"),
                        find_bot_fn=lambda *_: self.fail("find_bot must not run on mkdir error"),
                        run_cls=harness.make_run_cls(),
                        bot_cls=harness.make_bot_cls(),
                        run_case_fn=lambda *_: self.fail("run_case must not run on mkdir error"),
                    )
                self.assertEqual(code_b, 1)
                self.assertEqual(payload_b["rows"][0]["status"], "tool fault")
                self.assertIn("cannot create output folder", payload_b["error"])
                self.assertEqual(len(harness.runs), 0)

                # CLI main() preserves stdout and exits nonzero on bad --out without starting games.
                with mock.patch.object(playtest, "find_bot", side_effect=AssertionError("find_bot must not run")):
                    rc_json, out_json = _run_playtest_main([
                        "--game", "fake-game", "--seed", "fake-seed", "--out", file_out, "--json",
                    ])
                self.assertEqual(rc_json, 1)
                parsed = json.loads(out_json)
                self.assertFalse(parsed["ok"])
                self.assertIn("not a folder", parsed["error"])
                # Directory creation error (PermissionError on os.makedirs) rejects before starting games.
                blocked_out = os.path.join(tmp, "blocked-out")
                with (
                    mock.patch.object(os, "makedirs", side_effect=PermissionError("denied")),
                    mock.patch.object(bot_probe, "preflight", side_effect=AssertionError("preflight must not run")),
                    mock.patch.object(bot_probe, "CoopRun", side_effect=AssertionError("CoopRun must not run")),
                ):
                    code_b, stdout_b = _run_bot_probe_main([
                        "--game", "fake-game", "--seed", "fake-seed", "--out", blocked_out, "--json",
                    ])
                self.assertEqual(code_b, 1)
                parsed_b = json.loads(stdout_b)
                self.assertEqual(parsed_b["status"], bot_probe.TOOL_FAULT)
                self.assertIn("cannot create output folder", parsed_b["reason"])

                self.assertEqual(_read_text(file_out), "do not touch")
                self.assertEqual(os.listdir(real_target), ["keep.txt"])
            finally:
                if junction and os.path.lexists(junction):
                    os.rmdir(junction)

    def test_save_error_preserves_stdout_and_returns_nonzero_tool_fault(self) -> None:
        with tempfile.TemporaryDirectory(prefix="pt-save-err-") as tmp:
            out_dir = os.path.join(tmp, "out")
            harness = _FakeHarness()
            cases = [
                {"name": "world", "kind": "world", "area": 0, "resources": []},
                {"name": "movement", "kind": "movement", "area": 0, "resources": []},
            ]

            def fake_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
                if case["name"] == "movement":
                    return {"status": "failed", "reason": "stalled", "evidence": {"moved": 0.0}}
                return {"status": "observed", "reason": "", "evidence": {"ticks": 5}}

            # Simulate reserved folder becoming unwritable/unusable after games finish.
            with mock.patch.object(playtest, "_save_outputs", side_effect=PermissionError("disk full")):
                payload, table, code = playtest.run_suite(
                    "fake-game",
                    "fake-seed",
                    cases,
                    players=1,
                    out=out_dir,
                    preflight_fn=lambda _: 16.0,
                    find_bot_fn=lambda *_: "fake-bot.exe",
                    run_cls=harness.make_run_cls(),
                    bot_cls=harness.make_bot_cls(),
                    run_case_fn=fake_case,
                )

            self.assertEqual(code, 1)
            self.assertFalse(payload["ok"])
            self.assertEqual(payload["exit_code"], 1)
            self.assertNotIn("saved", payload)
            self.assertIn("disk full", payload["error"])
            self.assertTrue(any("disk full" in p for p in payload["problems"]))
            # Observed case downgraded to tool fault with evidence preserved; failed case kept as failed.
            self.assertEqual(payload["rows"][0]["status"], "tool fault")
            self.assertEqual(payload["rows"][0]["evidence"], {"ticks": 5})
            self.assertIn("disk full", payload["rows"][0]["reason"])
            self.assertEqual(payload["rows"][1]["status"], "failed")
            self.assertIn("stalled", payload["rows"][1]["reason"])
            self.assertIn("disk full", payload["rows"][1]["reason"])
            self.assertIn("tool fault 1/2", table)
            self.assertIn("failed 1/2", table)

            # Verify CLI main() does not lose stdout in either table or --json mode when save fails.
            orig_run_suite = playtest.run_suite
            for idx, (extra_args, is_json) in enumerate((([], False), (["--json"], True))):
                out_dir2 = os.path.join(tmp, f"out-cli-{idx}")
                h_cli = _FakeHarness()

                def delete_reserved_mid_run(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
                    # Remove the reserved folder so _save_outputs fails with Failure("not a usable folder").
                    if os.path.isdir(out_dir2):
                        shutil.rmtree(out_dir2)
                    return {"status": "observed", "reason": "", "evidence": {"ok": True}}

                def run_suite_with_fakes(*a: Any, **kw: Any) -> tuple[dict[str, Any], str, int]:
                    kw.update(
                        preflight_fn=lambda _: 16.0,
                        find_bot_fn=lambda *_: "fake-bot.exe",
                        run_cls=h_cli.make_run_cls(),
                        bot_cls=h_cli.make_bot_cls(),
                        run_case_fn=delete_reserved_mid_run,
                    )
                    return orig_run_suite(*a, **kw)

                with mock.patch.object(playtest, "run_suite", side_effect=run_suite_with_fakes):
                    rc, stdout = _run_playtest_main([
                        "--game", "fake-game", "--seed", "fake-seed",
                        "--cases", json.dumps([{"name": "world", "kind": "world", "area": 0}]),
                        "--out", out_dir2, *extra_args,
                    ])
                self.assertEqual(rc, 1)
                self.assertTrue(stdout.strip())
                if is_json:
                    data = json.loads(stdout)
                    self.assertFalse(data["ok"])
                    self.assertNotIn("saved", data)
                    self.assertEqual(data["rows"][0]["status"], "tool fault")
                    self.assertIn("not a usable folder", data["error"])
                else:
                    self.assertIn("tool fault 1/1", stdout)
                    self.assertIn("saving outputs failed:", stdout)
                    self.assertNotIn("Saved:", stdout)


class BotProbeOutputPreflightTests(unittest.TestCase):
    def test_reserves_out_before_preflight_or_launch_and_preserves_fresh_outputs(self) -> None:
        with tempfile.TemporaryDirectory(prefix="bp-out-preflight-") as tmp:
            out_dir = os.path.join(tmp, "out")
            os.makedirs(out_dir)
            prior_files = {
                "result.json": '{"status": "observed", "prior": 1}\n',
                "server.log": "prior server log\n",
                "keep.txt": "untouched\n",
            }
            for name, content in prior_files.items():
                _write_text(os.path.join(out_dir, name), content)

            events: list[str] = []
            orig_reserve = coop_run._reserve_out_dir

            def tracked_reserve(path: str) -> str:
                events.append("reserve")
                return orig_reserve(path)

            def tracked_preflight(_: float) -> float:
                events.append("preflight")
                return 16.0

            def tracked_find_bot(*_: Any) -> str:
                events.append("find_bot")
                return "fake-bot.exe"

            stub_run, stub_bot, stub_case = _make_probe_stubs(events)
            saved_dirs: list[str] = []
            for _ in range(2):
                with (
                    mock.patch.object(bot_probe, "_reserve_out_dir", side_effect=tracked_reserve),
                    mock.patch.object(bot_probe, "preflight", side_effect=tracked_preflight),
                    mock.patch.object(bot_probe, "find_bot", side_effect=tracked_find_bot),
                    mock.patch.object(bot_probe, "CoopRun", stub_run),
                    mock.patch.object(bot_probe, "BotProcess", stub_bot),
                    mock.patch.object(bot_probe, "run_case", side_effect=stub_case),
                ):
                    code, stdout = _run_bot_probe_main([
                        "--game", "fake-game", "--seed", "fake-seed", "--out", out_dir, "--json",
                    ])
                self.assertEqual(code, 0)
                parsed = json.loads(stdout)
                self.assertEqual(parsed["status"], bot_probe.OBSERVED)
                saved = parsed["saved"]
                self.assertEqual(os.path.dirname(saved), os.path.abspath(out_dir))
                self.assertTrue(os.path.basename(saved).startswith("run-"))
                self.assertTrue(os.path.isfile(os.path.join(saved, "server.log")))
                self.assertTrue(os.path.isfile(os.path.join(saved, "bot.log")))
                disk_json = json.loads(_read_text(os.path.join(saved, "result.json")))
                self.assertEqual(disk_json["saved"], saved)
                saved_dirs.append(saved)

            self.assertNotEqual(saved_dirs[0], saved_dirs[1])
            self.assertEqual(events[:6], ["reserve", "preflight", "find_bot", "run_enter", "bot_start", "run_case"])
            for name, content in prior_files.items():
                self.assertEqual(_read_text(os.path.join(out_dir, name)), content)

    def test_rejects_file_junction_symlink_and_mkdir_error_before_starting_games(self) -> None:
        with tempfile.TemporaryDirectory(prefix="bp-out-reject-") as tmp:
            file_out = os.path.join(tmp, "existing-file")
            _write_text(file_out, "do not touch")

            bad_targets: list[tuple[str, str]] = [
                (file_out, "not a folder"),
                (os.path.join(file_out, "nested"), "non-folder ancestor"),
            ]

            junction: str | None = None
            real_target = os.path.join(tmp, "real-target")
            os.makedirs(real_target)
            _write_text(os.path.join(real_target, "keep.txt"), "safe")
            if sys.platform == "win32":
                import _winapi

                junction = os.path.join(tmp, "out-junction")
                _winapi.CreateJunction(real_target, junction)
                bad_targets.append((junction, "symlink or junction"))
                bad_targets.append((os.path.join(junction, "child"), "symlink or junction"))

            try:
                for target, expected_err in bad_targets:
                    with (
                        mock.patch.object(bot_probe, "preflight", side_effect=AssertionError("preflight must not run")),
                        mock.patch.object(bot_probe, "find_bot", side_effect=AssertionError("find_bot must not run")),
                        mock.patch.object(bot_probe, "CoopRun", side_effect=AssertionError("CoopRun must not run")),
                        mock.patch.object(bot_probe, "BotProcess", side_effect=AssertionError("BotProcess must not run")),
                    ):
                        code, stdout = _run_bot_probe_main([
                            "--game", "fake-game", "--seed", "fake-seed", "--out", target, "--json",
                        ])
                    self.assertEqual(code, 1, target)
                    parsed = json.loads(stdout)
                    self.assertEqual(parsed["status"], bot_probe.TOOL_FAULT, target)
                    self.assertIn(expected_err, parsed["reason"], target)
                    self.assertNotIn("saved", parsed, target)

                # Simulated symlink check.
                sym_out = os.path.join(tmp, "sym-out")
                os.makedirs(sym_out)
                with (
                    mock.patch.object(coop_run, "_is_link", side_effect=lambda p: os.path.abspath(p) == os.path.abspath(sym_out)),
                    mock.patch.object(bot_probe, "preflight", side_effect=AssertionError("preflight must not run")),
                    mock.patch.object(bot_probe, "CoopRun", side_effect=AssertionError("CoopRun must not run")),
                ):
                    code_s, stdout_s = _run_bot_probe_main([
                        "--game", "fake-game", "--seed", "fake-seed", "--out", sym_out, "--json",
                    ])
                self.assertEqual(code_s, 1)
                parsed_s = json.loads(stdout_s)
                self.assertEqual(parsed_s["status"], bot_probe.TOOL_FAULT)
                self.assertIn("symlink or junction", parsed_s["reason"])

                # Directory creation error (PermissionError on os.makedirs) rejects before starting games.
                blocked_out = os.path.join(tmp, "blocked-out")
                with (
                    mock.patch.object(os, "makedirs", side_effect=PermissionError("denied")),
                    mock.patch.object(bot_probe, "preflight", side_effect=AssertionError("preflight must not run")),
                    mock.patch.object(bot_probe, "CoopRun", side_effect=AssertionError("CoopRun must not run")),
                ):
                    code_b, stdout_b = _run_bot_probe_main([
                        "--game", "fake-game", "--seed", "fake-seed", "--out", blocked_out, "--json",
                    ])
                self.assertEqual(code_b, 1)
                parsed_b = json.loads(stdout_b)
                self.assertEqual(parsed_b["status"], bot_probe.TOOL_FAULT)
                self.assertIn("cannot create output folder", parsed_b["reason"])

                self.assertEqual(_read_text(file_out), "do not touch")
                self.assertEqual(os.listdir(real_target), ["keep.txt"])
            finally:
                if junction and os.path.lexists(junction):
                    os.rmdir(junction)

    def test_save_error_preserves_stdout_and_returns_nonzero_tool_fault(self) -> None:
        with tempfile.TemporaryDirectory(prefix="bp-save-err-") as tmp:
            # 1. Observed run whose save fails -> stdout JSON + summary preserved, status tool fault, nonzero exit.
            out_obs = os.path.join(tmp, "out-obs")
            stub_run, stub_bot, stub_case = _make_probe_stubs()
            with (
                mock.patch.object(bot_probe, "preflight", return_value=16.0),
                mock.patch.object(bot_probe, "find_bot", return_value="fake-bot.exe"),
                mock.patch.object(bot_probe, "CoopRun", stub_run),
                mock.patch.object(bot_probe, "BotProcess", stub_bot),
                mock.patch.object(bot_probe, "run_case", side_effect=stub_case),
                mock.patch.object(bot_probe, "_save_outputs", side_effect=PermissionError("access denied")),
            ):
                code, stdout = _run_bot_probe_main([
                    "--game", "fake-game", "--seed", "fake-seed", "--out", out_obs, "--json",
                ])
            self.assertEqual(code, 1)
            parsed = json.loads(stdout)
            self.assertEqual(parsed["status"], bot_probe.TOOL_FAULT)
            self.assertEqual(parsed["evidence"], {"ticks": 3})
            self.assertNotIn("saved", parsed)
            self.assertIn("access denied", parsed["reason"])
            self.assertTrue(any("access denied" in p for p in parsed["problems"]))

            # 2. Failed run whose save fails (reserved folder vanished) -> stays failed, stdout preserved, nonzero exit.
            out_fail = os.path.join(tmp, "out-fail")
            stub_run_f, stub_bot_f, _ = _make_probe_stubs()

            def fail_and_delete(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
                if os.path.isdir(out_fail):
                    shutil.rmtree(out_fail)
                return {"status": bot_probe.FAILED, "reason": "quest did not complete", "evidence": {"crossed": True}}

            with (
                mock.patch.object(bot_probe, "preflight", return_value=16.0),
                mock.patch.object(bot_probe, "find_bot", return_value="fake-bot.exe"),
                mock.patch.object(bot_probe, "CoopRun", stub_run_f),
                mock.patch.object(bot_probe, "BotProcess", stub_bot_f),
                mock.patch.object(bot_probe, "run_case", side_effect=fail_and_delete),
            ):
                code_f, stdout_f = _run_bot_probe_main([
                    "--game", "fake-game", "--seed", "fake-seed", "--out", out_fail,
                ])
            self.assertEqual(code_f, 1)
            self.assertIn("status: failed", stdout_f)
            self.assertIn("quest did not complete", stdout_f)
            self.assertIn("not a usable folder", stdout_f)
            self.assertNotIn("saved=", stdout_f)


if __name__ == "__main__":
    unittest.main()
