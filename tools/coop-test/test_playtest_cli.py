#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest.py CLI output, artifact saving, and experimental 4-player opt-in:
python -B -m unittest tools/coop-test/test_playtest_cli.py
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
import coop_run  # noqa: E402
import playtest  # noqa: E402
from test_playtest import _FakeHarness  # noqa: E402


class PlaytestCliAndFourPlayerTests(unittest.TestCase):
    def test_out_saves_logs_report_json_without_overwriting_and_no_stale_log_paths(self) -> None:
        # Without --out: no saved key and no stale temp paths anywhere in JSON.
        h_unsaved = _FakeHarness()
        p_unsaved, _, c_unsaved = playtest.run_suite(
            "fake-game",
            "fake-seed",
            [{"name": "world", "kind": "world", "area": 0, "resources": []}],
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h_unsaved.make_run_cls(),
            bot_cls=h_unsaved.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {"tick": 1}},
        )
        self.assertEqual(c_unsaved, 0)
        self.assertNotIn("saved", p_unsaved)
        self.assertNotIn("log_dir", p_unsaved["runs"][0])
        serialized_unsaved = json.dumps(p_unsaved)
        for dead in h_unsaved.seen_temp_dirs:
            self.assertFalse(os.path.exists(dead))
            self.assertNotIn(dead, serialized_unsaved)

        # With --out: fresh folder per run, real saved path only, no dead temp paths in payload or result.json.
        with tempfile.TemporaryDirectory(prefix="test-playtest-out-") as out_root:
            dest = os.path.join(out_root, "saved")
            for _ in range(2):
                harness = _FakeHarness()
                payload, _, code = playtest.run_suite(
                    "fake-game",
                    "fake-seed",
                    [{"name": "world", "kind": "world", "area": 0, "resources": []}],
                    out=dest,
                    preflight_fn=lambda _: 16.0,
                    find_bot_fn=lambda *_: "fake-bot.exe",
                    run_cls=harness.make_run_cls(),
                    bot_cls=harness.make_bot_cls(),
                    run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {"tick": 1}},
                )
                self.assertEqual(code, 0)
                saved = payload["saved"]
                self.assertTrue(os.path.isdir(saved))
                self.assertTrue(os.path.isfile(os.path.join(saved, "report.txt")))
                result_json_path = os.path.join(saved, "result.json")
                self.assertTrue(os.path.isfile(result_json_path))
                self.assertTrue(os.path.isfile(os.path.join(saved, "01-group-1", "server.log")))
                self.assertTrue(os.path.isfile(os.path.join(saved, "01-group-1", "bot-1.log")))
                with open(result_json_path, encoding="utf-8") as f:
                    disk_text = f.read()
                for dead in harness.seen_temp_dirs:
                    self.assertFalse(os.path.exists(dead))
                    self.assertNotIn(dead, disk_text)

    def test_main_prints_table_only_plus_saved_path_and_json_flag(self) -> None:
        fake_payload = {"scope": playtest.SCOPE, "ok": True, "exit_code": 0, "rows": []}
        fake_payload_saved = {**fake_payload, "saved": r"C:\saved\playtest-run"}
        fake_table = "FAKE TABLE OUTPUT"

        # Default without saved: table only, no JSON dump.
        with mock.patch.object(playtest, "run_suite", return_value=(fake_payload, fake_table, 0)):
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = playtest.main(["--game", "g", "--seed", "s", "--players", "2"])
            self.assertEqual(rc, 0)
            self.assertEqual(buf.getvalue().splitlines(), [fake_table])

        # Default with saved: table + Saved: <path>, still no JSON dump.
        with mock.patch.object(playtest, "run_suite", return_value=(fake_payload_saved, fake_table, 0)):
            buf_saved = io.StringIO()
            with contextlib.redirect_stdout(buf_saved):
                rc_saved = playtest.main(["--game", "g", "--seed", "s", "--out", "out"])
            self.assertEqual(rc_saved, 0)
            self.assertEqual(buf_saved.getvalue().splitlines(), [fake_table, f"Saved: {fake_payload_saved['saved']}"])

            # --json prints only machine JSON.
            buf_json = io.StringIO()
            with contextlib.redirect_stdout(buf_json):
                rc2 = playtest.main(["--game", "g", "--seed", "s", "--json"])
            self.assertEqual(rc2, 0)
            self.assertEqual(json.loads(buf_json.getvalue()), fake_payload_saved)

        with mock.patch.object(playtest, "run_suite", return_value=(fake_payload, fake_table, 0)) as run_mock:
            with contextlib.redirect_stdout(io.StringIO()):
                rc4 = playtest.main(["--game", "g", "--seed", "s", "--players", "4", "--experimental-four-players"])
            self.assertEqual(rc4, 0)
            self.assertEqual(run_mock.call_args.kwargs["players"], 4)
            self.assertTrue(run_mock.call_args.kwargs["experimental_four_players"])

    def test_experimental_four_players_opt_in_only_when_using_four_bots(self) -> None:
        harness = _FakeHarness()
        four_cases = [
            {"name": "w1", "kind": "world", "area": 0, "resources": []},
            {"name": "m1", "kind": "movement", "area": 0, "resources": []},
            {"name": "w2", "kind": "world", "area": 0, "resources": []},
            {"name": "m2", "kind": "movement", "area": 0, "resources": []},
            {"name": "q214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]},
        ]

        # Default rejects 4 players before preflight or starting any server.
        with self.assertRaises(ValueError):
            playtest.run_suite(
                "fake-game", "fake-seed", four_cases, players=4,
                preflight_fn=lambda _: self.fail("preflight should not run"),
                find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=harness.make_run_cls(), bot_cls=harness.make_bot_cls(),
                run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
            )
        self.assertEqual(len(harness.runs), 0)

        # With opt-in: 4-bot area group enables experimental_four_players (with CoopRun players=0),
        # while solo retry and <4-bot area group keep experimental_four_players=False.
        attempts = {"m2": 0}

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            if case["name"] == "m2":
                attempts["m2"] += 1
                if attempts["m2"] == 1:
                    return {"status": "failed", "reason": "shared fail", "evidence": {}}
            return {"status": "observed", "reason": "", "evidence": {"slot": slot}}

        payload, _, code = playtest.run_suite(
            "fake-game", "fake-seed", four_cases, players=4, experimental_four_players=True,
            preflight_fn=lambda _: 16.0, find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(), bot_cls=harness.make_bot_cls(),
            run_case_fn=fake_run_case,
        )
        self.assertEqual(code, 1)
        self.assertEqual([r["area"] for r in harness.runs], [0, 0, 2])
        self.assertEqual([r["players"] for r in harness.runs], [0, 0, 0])
        self.assertEqual([r["experimental_four_players"] for r in harness.runs], [True, False, False])
        self.assertEqual([r["player"] for r in payload["rows"]], [1, 2, 3, 4, 1])

        # With opt-in + players=4 but only 3 parallel cases: only 3 bots start, so experimental stays False.
        h3 = _FakeHarness()
        p3, _, c3 = playtest.run_suite(
            "fake-game", "fake-seed", four_cases[:3], players=4, experimental_four_players=True,
            preflight_fn=lambda _: 16.0, find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=h3.make_run_cls(), bot_cls=h3.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "observed", "reason": "", "evidence": {}},
        )
        self.assertEqual(c3, 0)
        self.assertEqual(len(h3.bots), 3)
        self.assertFalse(h3.runs[0]["experimental_four_players"])
        self.assertEqual([r["player"] for r in p3["rows"]], [1, 2, 3])

    def test_coop_run_disposable_server_toml_experimental_four_players_offline(self) -> None:
        with tempfile.TemporaryDirectory(prefix="test-coop-toml-") as tmp:
            game, seed = os.path.join(tmp, "game"), os.path.join(tmp, "seed")
            os.makedirs(game)
            os.makedirs(seed)
            for name in ("recompia-server.exe", "recompia-world.exe", *coop_run.RUNTIMES):
                with open(os.path.join(game, name), "wb") as f:
                    f.write(b"stub")
            seed_toml = os.path.join(seed, "server.toml")
            seed_text = 'world_name = "Seed"\nExperimental_Four_Players = true\nmax_players = 4\nlog_level = "debug"\n'
            with open(seed_toml, "w", encoding="utf-8", newline="\n") as f:
                f.write(seed_text)

            seen_tomls: list[str] = []

            class StubServer:
                def __init__(self, g: str, world: str, port: int, bridge_port: int, max_seconds: int) -> None:
                    with open(os.path.join(world, "server.toml"), encoding="utf-8") as f:
                        seen_tomls.append(f.read())
                    self.log = os.path.join(world, "world-server", "server.log")
                    os.makedirs(os.path.dirname(self.log), exist_ok=True)
                    with open(self.log, "w", encoding="utf-8") as f:
                        f.write("ok\n")
                    self.port, self.bridge_port, self.b = port, bridge_port, None
                    self.p = mock.Mock(pid=0, returncode=0)

                def alive(self) -> bool:
                    return False

                def wait_up(self, _: float) -> None:
                    pass

                def stop(self, _: float = 40) -> int:
                    return 0

            with (
                mock.patch.object(coop_run, "free_commit", return_value=64.0),
                mock.patch.object(coop_run.Job, "shared", return_value=object()),
                mock.patch.object(coop_run, "Server", StubServer),
            ):
                # Default never inherits experimental_four_players=true or max_players=4 from seed.
                with coop_run.CoopRun(game, seed, players=0, out=os.path.join(tmp, "out-def"), join=False) as run_def:
                    self.assertEqual(run_def.wanted, 0)
                # Explicit opt-in sets both experimental_four_players=true and max_players=4, keeping players=0.
                with coop_run.CoopRun(
                    game, seed, players=0, out=os.path.join(tmp, "out-4p"), join=False, experimental_four_players=True
                ) as run_4p:
                    self.assertEqual(run_4p.wanted, 0)

            self.assertEqual(len(seen_tomls), 2)
            def_lines = seen_tomls[0].splitlines()
            self.assertIn("experimental_four_players = false", def_lines)
            self.assertNotIn("experimental_four_players = true", def_lines)
            self.assertNotIn("Experimental_Four_Players = true", def_lines)
            self.assertIn("max_players = 3", def_lines)
            self.assertIn('log_level = "debug"', def_lines)

            opt_lines = seen_tomls[1].splitlines()
            self.assertIn("experimental_four_players = true", opt_lines)
            self.assertIn("max_players = 4", opt_lines)
            self.assertIn('log_level = "debug"', opt_lines)

            with open(seed_toml, encoding="utf-8") as f:
                self.assertEqual(f.read(), seed_text)
            with self.assertRaises(ValueError):
                coop_run.CoopRun(game, seed, players=0, join=False, experimental_four_players="yes")  # type: ignore[arg-type]

    def test_cases_accepts_known_per_kind_settings_and_preserves_documented_input(self) -> None:
        known_cases = [
            {
                "name": "world-custom",
                "kind": "world",
                "area": 0,
                "resources": ["clock"],
                "read_only": False,
                "settle": 0,
                "observe": 15.5,
            },
            {
                "name": "move-custom",
                "kind": "movement",
                "area": 1,
                "resources": ["npc"],
                "read_only": True,
                "seconds": 30,
            },
            {
                "name": "quest-214",
                "kind": "quest",
                "area": 2,
                "quest": 214,
                "resources": ["quest"],
                "read_only": False,
                "settle": 5,
                "why_timeout": 20,
                "tp_timeout": 12,
                "walk_timeout": 25,
            },
        ]
        loaded = playtest.load_cases(cases_arg=json.dumps(known_cases))
        self.assertEqual(loaded, known_cases)

        # Documented minimal README input still loads cleanly with normalized resources.
        documented = [
            {"name": "world", "kind": "world", "area": 0},
            {"name": "movement", "kind": "movement", "area": 0},
            {"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]},
        ]
        loaded_doc = playtest.load_cases(cases_arg=json.dumps(documented))
        self.assertEqual(
            loaded_doc,
            [
                {"name": "world", "kind": "world", "area": 0, "resources": []},
                {"name": "movement", "kind": "movement", "area": 0, "resources": []},
                {"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]},
            ],
        )

        with tempfile.TemporaryDirectory(prefix="test-playtest-known-") as tmp:
            path = os.path.join(tmp, "cases.json")
            with open(path, "w", encoding="utf-8") as f:
                json.dump(known_cases, f)
            fake_payload = {"scope": playtest.SCOPE, "ok": True, "exit_code": 0, "rows": []}
            with mock.patch.object(playtest, "run_suite", return_value=(fake_payload, "OK", 0)) as run_mock:
                with contextlib.redirect_stdout(io.StringIO()):
                    rc = playtest.main(["--game", "g", "--seed", "s", "--cases", path])
            self.assertEqual(rc, 0)
            self.assertEqual(run_mock.call_args.args[2], known_cases)

    def test_cases_rejects_misspelled_unknown_and_invalid_options_before_launch(self) -> None:
        typo_cases = [
            ({"name": "w", "kind": "world", "area": 0, "observe_s": 5}, "observe_s", "did you mean 'observe'?"),
            ({"name": "m", "kind": "movement", "area": 0, "movement_seconds": 30}, "movement_seconds", "did you mean 'seconds'?"),
            ({"name": "q", "kind": "quest", "area": 2, "quest": 214, "walk_timeout_s": 15}, "walk_timeout_s", "did you mean 'walk_timeout'?"),
            ({"name": "w", "kind": "world", "area": 0, "seconds": 10}, "seconds", "allowed keys:"),
            ({"name": "m", "kind": "movement", "area": 0, "observe": 10}, "observe", "allowed keys:"),
            ({"name": "m", "kind": "movement", "area": 0, "settle": 5}, "settle", "allowed keys:"),
            ({"name": "q", "kind": "quest", "area": 2, "quest": 214, "observe": 10}, "observe", "allowed keys:"),
            ({"name": "w", "kind": "world", "area": 0, "fast": True}, "fast", "allowed keys:"),
        ]
        for bad_case, bad_key, expected_hint in typo_cases:
            with self.assertRaises(ValueError, msg=f"should reject {bad_case!r}") as cm:
                playtest.load_cases(cases_arg=json.dumps([bad_case]))
            msg = str(cm.exception)
            self.assertIn(bad_key, msg)
            self.assertIn(expected_hint, msg)
            self.assertIn("allowed keys:", msg)

        # Invalid values for known per-kind settings are also rejected before launch.
        for bad_val_case in (
            {"name": "w", "kind": "world", "area": 0, "observe": 0},
            {"name": "w", "kind": "world", "area": 0, "settle": -1},
            {"name": "m", "kind": "movement", "area": 0, "seconds": 0},
            {"name": "q", "kind": "quest", "area": 2, "quest": 0},
            {"name": "q", "kind": "quest", "area": 2, "quest": 214, "walk_timeout": "fast"},
        ):
            with self.assertRaises(ValueError, msg=f"should reject {bad_val_case!r}"):
                playtest.load_cases(cases_arg=json.dumps([bad_val_case]))
        with self.assertRaises(ValueError):
            playtest.load_cases(quest=0)

        # CLI fails before calling run_suite and prints the helpful error to stderr.
        bad_json = json.dumps([{"name": "w", "kind": "world", "area": 0, "observe_s": 5}])
        err = io.StringIO()
        with mock.patch.object(playtest, "run_suite") as run_mock:
            with contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as cm:
                playtest.main(["--game", "g", "--seed", "s", "--cases", bad_json])
        self.assertEqual(cm.exception.code, 2)
        run_mock.assert_not_called()
        self.assertIn("observe_s", err.getvalue())
        self.assertIn("did you mean 'observe'?", err.getvalue())

        # Direct run_suite with real bot_probe runner (run_case_fn=None) rejects before find_bot/preflight.
        harness = _FakeHarness()
        with self.assertRaises(ValueError):
            playtest.run_suite(
                "fake-game", "fake-seed",
                [{"name": "w", "kind": "world", "area": 0, "observe_s": 5}],
                preflight_fn=lambda _: self.fail("preflight should not run"),
                find_bot_fn=lambda *_: self.fail("find_bot should not run"),
                run_cls=harness.make_run_cls(), bot_cls=harness.make_bot_cls(),
            )
        self.assertEqual(len(harness.runs), 0)

    def test_unknown_cli_flags_rejected_before_launch(self) -> None:
        for flag in ("--observe", "--unknown-flag"):
            err = io.StringIO()
            with mock.patch.object(playtest, "run_suite") as run_mock:
                with contextlib.redirect_stderr(err), self.assertRaises(SystemExit) as cm:
                    playtest.main(["--game", "g", "--seed", "s", flag])
            self.assertEqual(cm.exception.code, 2)
            run_mock.assert_not_called()
            self.assertIn("unrecognized arguments", err.getvalue())
            self.assertIn(flag, err.getvalue())

    def test_internal_test_doubles_with_custom_run_case_fn_unchanged(self) -> None:
        harness = _FakeHarness()
        seen: list[dict[str, Any]] = []

        def custom_runner(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            seen.append(case)
            return {"status": "observed", "reason": "", "evidence": {"custom": case.get("custom_double_key")}}

        payload, _, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            [{"name": "w", "kind": "world", "area": 0, "custom_double_key": "ok"}],
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=custom_runner,
        )
        self.assertEqual(code, 0)
        self.assertEqual(len(seen), 1)
        self.assertEqual(seen[0]["custom_double_key"], "ok")
        self.assertEqual(payload["rows"][0]["evidence"], {"custom": "ok"})


if __name__ == "__main__":
    unittest.main()
