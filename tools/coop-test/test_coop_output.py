#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for coop_run output reservation and log isolation: python -B -m unittest tools/coop-test/test_coop_output.py"""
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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import coop_run  # noqa: E402
from companion import Failure  # noqa: E402


def _make_fake_env(root: str) -> tuple[str, str]:
    """Create minimal fake game and seed folders that pass CoopRun._check()."""
    game = os.path.join(root, "game")
    seed = os.path.join(root, "seed")
    os.makedirs(game, exist_ok=True)
    os.makedirs(seed, exist_ok=True)
    for name in ("recompia-server.exe", "recompia-world.exe", *coop_run.RUNTIMES):
        with open(os.path.join(game, name), "wb") as f:
            f.write(b"stub")
    with open(os.path.join(seed, "server.toml"), "w", encoding="utf-8") as f:
        f.write('world_name = "Seed"\n')
    return game, seed


def _write_text(path: str, text: str) -> None:
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def _read_text(path: str) -> str:
    with open(path, encoding="utf-8") as f:
        return f.read()


def _attach_fake_logs(run: coop_run.CoopRun, server_text: str, player_text: str | None = None) -> None:
    """Populate run.folder with fake server/player logs and stub server/player handles."""
    srv_log = os.path.join(run.folder, "world", "world-server", "server.log")
    _write_text(srv_log, server_text)
    run.server = types.SimpleNamespace(log=srv_log)  # type: ignore[assignment]
    if player_text is not None:
        p1_log = os.path.join(run.folder, "player1", "player1.log")
        _write_text(p1_log, player_text)
        run.players = [types.SimpleNamespace(log=p1_log)]  # type: ignore[list-item]


def _run_main(argv: list[str]) -> tuple[int, dict]:
    buf = io.StringIO()
    with mock.patch.object(sys, "argv", ["coop_run.py", *argv]), contextlib.redirect_stdout(buf):
        try:
            coop_run.main()
        except SystemExit as exc:
            code = exc.code if isinstance(exc.code, int) else 1
        else:
            code = 0
    return code, json.loads(buf.getvalue())


class CoopOutputReservationTests(unittest.TestCase):
    def test_absent_out_creates_exact_dir_and_bot_logs_trigger_current_alarms(self) -> None:
        with tempfile.TemporaryDirectory(prefix="coop-out-test-") as tmp:
            game, seed = _make_fake_env(tmp)
            exact_out = os.path.join(tmp, "run")

            run = coop_run.CoopRun(game, seed, players=0, out=exact_out, join=False)
            with mock.patch.object(coop_run, "free_commit", return_value=64.0):
                run._check()
            self.assertEqual(run.out, os.path.abspath(exact_out))
            self.assertTrue(os.path.isdir(exact_out))

            run.folder = os.path.join(tmp, "work")
            _attach_fake_logs(run, "server ok\n")
            run._collect()
            self.assertEqual(run.alarms(), [])

            # Compatible with bot_probe.py (bot.log) and playtest.py (bot-1.log) in fresh temp out.
            _write_text(os.path.join(exact_out, "bot.log"), "ok\nSTATE ALARM from bot\n")
            _write_text(os.path.join(exact_out, "bot-1.log"), "GUEST BREAK in bot-1\n")
            alarms = run.alarms()
            self.assertEqual(len(alarms), 2)
            self.assertTrue(any(a.startswith("bot.log: STATE ALARM") for a in alarms))
            self.assertTrue(any(a.startswith("bot-1.log: GUEST BREAK") for a in alarms))

    def test_repeated_runs_preserve_prior_outputs_and_avoid_stale_alarms(self) -> None:
        with tempfile.TemporaryDirectory(prefix="coop-out-test-") as tmp:
            game, seed = _make_fake_env(tmp)
            out_dir = os.path.join(tmp, "out")
            os.makedirs(out_dir)

            prior_files = {
                "result.json": '{"ok": true, "prior": 1}\n',
                "server.log": "prior server GUEST BREAK\n",
                "player1.log": "prior player HOST EXCEPTION\n",
                "bot.log": "stale bot STATE ALARM\n",
                "unrelated.txt": "keep me untouched\n",
            }
            for name, content in prior_files.items():
                _write_text(os.path.join(out_dir, name), content)

            call_idx = 0

            def fake_start(self: coop_run.CoopRun) -> None:
                nonlocal call_idx
                call_idx += 1
                _attach_fake_logs(self, f"clean server run {call_idx}\n", f"clean player run {call_idx}\n")

            def fake_end(self: coop_run.CoopRun, clean: bool) -> None:
                self._collect()
                self._delete()

            with (
                mock.patch.object(coop_run, "free_commit", return_value=64.0),
                mock.patch.object(coop_run.Job, "shared", return_value=object()),
                mock.patch.object(coop_run.CoopRun, "_start", fake_start),
                mock.patch.object(coop_run.CoopRun, "_end", fake_end),
                mock.patch.object(coop_run, "smoke", return_value={"ok": True}),
            ):
                code1, res1 = _run_main(["--game", game, "--seed", seed, "--out", out_dir])
                code2, res2 = _run_main(["--game", game, "--seed", seed, "--out", out_dir])

            self.assertEqual(code1, 0)
            self.assertEqual(code2, 0)
            self.assertTrue(res1["ok"])
            self.assertTrue(res2["ok"])
            self.assertEqual(res1["alarms"], [])
            self.assertEqual(res2["alarms"], [])

            dir1, dir2 = res1["logs"], res2["logs"]
            self.assertNotEqual(dir1, out_dir)
            self.assertNotEqual(dir2, out_dir)
            self.assertNotEqual(dir1, dir2)
            self.assertEqual(os.path.dirname(dir1), os.path.abspath(out_dir))
            self.assertEqual(os.path.dirname(dir2), os.path.abspath(out_dir))
            self.assertTrue(os.path.basename(dir1).startswith("run-"))
            self.assertTrue(os.path.basename(dir2).startswith("run-"))

            # Both runs wrote their own logs and result.json in their own fresh subfolders.
            self.assertIn("clean server run 1", _read_text(os.path.join(dir1, "server.log")))
            self.assertIn("clean player run 1", _read_text(os.path.join(dir1, "player1.log")))
            self.assertEqual(json.loads(_read_text(os.path.join(dir1, "result.json")))["logs"], dir1)
            self.assertIn("clean server run 2", _read_text(os.path.join(dir2, "server.log")))
            self.assertIn("clean player run 2", _read_text(os.path.join(dir2, "player1.log")))
            self.assertEqual(json.loads(_read_text(os.path.join(dir2, "result.json")))["logs"], dir2)

            # Every prior file in out_dir is completely untouched.
            for name, content in prior_files.items():
                self.assertEqual(_read_text(os.path.join(out_dir, name)), content)

    def test_preflight_failure_reserves_fresh_dir_and_keeps_prior_result(self) -> None:
        with tempfile.TemporaryDirectory(prefix="coop-out-test-") as tmp:
            game, _ = _make_fake_env(tmp)
            missing_seed = os.path.join(tmp, "no-such-seed")
            out_dir = os.path.join(tmp, "out")
            os.makedirs(out_dir)

            prior_result = '{"ok": true, "keep": "original"}\n'
            prior_bot = "stale STATE ALARM\n"
            _write_text(os.path.join(out_dir, "result.json"), prior_result)
            _write_text(os.path.join(out_dir, "bot.log"), prior_bot)

            code, res = _run_main(["--game", game, "--seed", missing_seed, "--out", out_dir])

            self.assertEqual(code, 1)
            self.assertFalse(res["ok"])
            self.assertIn("no world in", res["error"])
            self.assertEqual(res["alarms"], [])
            self.assertEqual(os.path.dirname(res["logs"]), os.path.abspath(out_dir))
            self.assertTrue(os.path.basename(res["logs"]).startswith("run-"))

            # Prior result.json and bot.log untouched; new failure result.json written in run- subfolder.
            self.assertEqual(_read_text(os.path.join(out_dir, "result.json")), prior_result)
            self.assertEqual(_read_text(os.path.join(out_dir, "bot.log")), prior_bot)
            written = json.loads(_read_text(os.path.join(res["logs"], "result.json")))
            self.assertFalse(written["ok"])
            self.assertEqual(written["logs"], res["logs"])

    def test_rejects_junction_symlink_and_file_output(self) -> None:
        with tempfile.TemporaryDirectory(prefix="coop-out-test-") as tmp:
            game, seed = _make_fake_env(tmp)
            real_target = os.path.join(tmp, "real-target")
            os.makedirs(real_target)
            _write_text(os.path.join(real_target, "keep.txt"), "safe")

            # Existing regular file as --out.
            file_out = os.path.join(tmp, "not-a-dir")
            _write_text(file_out, "file content")
            code, res = _run_main(["--game", game, "--seed", seed, "--out", file_out])
            self.assertEqual(code, 1)
            self.assertFalse(res["ok"])
            self.assertIn("not a folder", res["error"])
            self.assertEqual(_read_text(file_out), "file content")

            # Real Windows directory junction as --out and as parent of --out.
            if sys.platform == "win32":
                import _winapi

                junction = os.path.join(tmp, "out-junction")
                _winapi.CreateJunction(real_target, junction)
                try:
                    code_j, res_j = _run_main(["--game", game, "--seed", seed, "--out", junction])
                    self.assertEqual(code_j, 1)
                    self.assertFalse(res_j["ok"])
                    self.assertIn("symlink or junction", res_j["error"])

                    nested = os.path.join(junction, "child")
                    code_n, res_n = _run_main(["--game", game, "--seed", seed, "--out", nested])
                    self.assertEqual(code_n, 1)
                    self.assertFalse(res_n["ok"])
                    self.assertIn("symlink or junction", res_n["error"])

                    # Target folder was never modified.
                    self.assertEqual(os.listdir(real_target), ["keep.txt"])
                finally:
                    os.rmdir(junction)

    def test_exclusive_copy_and_folder_setup_error_guard(self) -> None:
        with tempfile.TemporaryDirectory(prefix="coop-out-test-") as tmp:
            src = os.path.join(tmp, "src.log")
            dst = os.path.join(tmp, "dst.log")
            _write_text(src, "new")
            _write_text(dst, "existing")

            with self.assertRaises(Failure):
                coop_run._copy_exclusive(src, dst)
            self.assertEqual(_read_text(dst), "existing")

            game, seed = _make_fake_env(tmp)
            blocked_out = os.path.join(tmp, "blocked")
            with mock.patch.object(os, "makedirs", side_effect=PermissionError("denied")):
                code, res = _run_main(["--game", game, "--seed", seed, "--out", blocked_out])
            self.assertEqual(code, 1)
            self.assertFalse(res["ok"])
            self.assertIn("cannot create output folder", res["error"])

    def test_job_shared_reuses_single_instance(self) -> None:
        sentinel = object()
        with (
            mock.patch.object(coop_run.Job, "_shared", None),
            mock.patch.object(coop_run.Job, "_create", return_value=sentinel) as create_mock,
        ):
            first = coop_run.Job()
            second = coop_run.Job.shared()
            third = coop_run.Job()
            self.assertIs(first, sentinel)
            self.assertIs(second, sentinel)
            self.assertIs(third, sentinel)
            self.assertEqual(create_mock.call_count, 1)


if __name__ == "__main__":
    unittest.main()
