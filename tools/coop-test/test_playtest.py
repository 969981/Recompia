#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for playtest.py (fakes, case loading, scheduling, metrics):
python -B -m unittest tools/coop-test/test_playtest.py
"""
from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import threading
import time
import unittest
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion import Failure  # noqa: E402
import playtest  # noqa: E402


class _FakeServer:
    def __init__(self, port: int, log_path: str, call_delay: float = 0.0) -> None:
        self.port = port
        self.log = log_path
        self._call_delay = call_delay
        self._active_calls = 0
        self.max_concurrent_calls = 0
        self.calls: list[tuple[str, dict[str, Any]]] = []
        self._probe_lock = threading.Lock()

    def alive(self) -> bool:
        return True

    def call(self, method: str, **params: Any) -> dict[str, Any]:
        with self._probe_lock:
            self._active_calls += 1
            if self._active_calls > self.max_concurrent_calls:
                self.max_concurrent_calls = self._active_calls
        try:
            if self._call_delay:
                time.sleep(self._call_delay)
            self.calls.append((method, dict(params)))
            return {"ok": True, "method": method}
        finally:
            with self._probe_lock:
                self._active_calls -= 1


class _FakeHarness:
    """In-memory CoopRun + BotProcess factory for completely offline suite tests."""

    def __init__(
        self,
        *,
        call_delay: float = 0.0,
        alarms_by_run: dict[int, list[str]] | None = None,
        server_exit_by_run: dict[int, int | None] | None = None,
        memory_by_run: dict[int, dict[str, float]] | None = None,
        problems_by_run: dict[int, list[str]] | None = None,
        teardown_error_by_run: dict[int, Exception] | None = None,
        bot_exit_by_index: dict[int, int] | None = None,
        bot_stop_error_by_index: dict[int, Exception] | None = None,
        fail_wait_ready_on_bot: int | None = None,
        wait_ready_exc_by_bot: dict[int, BaseException] | None = None,
        fail_server_start_on_run: int | None = None,
    ) -> None:
        self.call_delay = call_delay
        self.alarms_by_run = alarms_by_run or {}
        self.server_exit_by_run = server_exit_by_run or {}
        self.memory_by_run = memory_by_run or {}
        self.problems_by_run = problems_by_run or {}
        self.teardown_error_by_run = teardown_error_by_run or {}
        self.bot_exit_by_index = bot_exit_by_index or {}
        self.bot_stop_error_by_index = bot_stop_error_by_index or {}
        self.fail_wait_ready_on_bot = fail_wait_ready_on_bot
        self.wait_ready_exc_by_bot = wait_ready_exc_by_bot or {}
        self.fail_server_start_on_run = fail_server_start_on_run

        self.runs: list[dict[str, Any]] = []
        self.bots: list[dict[str, Any]] = []
        self.servers: list[_FakeServer] = []
        self.seen_temp_dirs: list[str] = []
        self._port = 41000

    def make_run_cls(self) -> type:
        harness = self

        class FakeCoopRun:
            def __init__(
                self,
                game: str,
                seed: str,
                players: int = 1,
                out: str | None = None,
                runtimes: str | None = None,
                max_seconds: int = 1800,
                join: bool = True,
                keep: bool = False,
                quick: bool = False,
                area: int = 0,
                experimental_four_players: bool = False,
            ) -> None:
                self.run_index = len(harness.runs)
                self.game = game
                self.seed = seed
                self.wanted = players
                self.out = os.path.abspath(out or "")
                self.runtimes = runtimes
                self.max_seconds = max_seconds
                self.join_now = join
                self.keep = keep
                self.quick = quick
                self.area = area
                self.experimental_four_players = experimental_four_players
                self.server: _FakeServer | None = None
                self.memory: dict[str, float] = {}
                self.problems: list[str] = []
                self.exit_codes: dict[str, int | None] = {}
                self.entered = False
                self.exited = False
                self._rec = {
                    "index": self.run_index,
                    "game": game,
                    "seed": seed,
                    "players": players,
                    "out": self.out,
                    "runtimes": runtimes,
                    "join": join,
                    "keep": keep,
                    "quick": quick,
                    "area": area,
                    "experimental_four_players": experimental_four_players,
                    "exited": False,
                    "exit_exc_type": None,
                }
                harness.runs.append(self._rec)
                harness.seen_temp_dirs.append(self.out)

            def __enter__(self) -> "FakeCoopRun":
                self.entered = True
                if harness.fail_server_start_on_run == self.run_index:
                    raise Failure("fake server start failed")
                os.makedirs(self.out, exist_ok=True)
                log_path = os.path.join(self.out, "server.log")
                with open(log_path, "w", encoding="utf-8") as f:
                    f.write(f"server area={self.area}\n")
                harness._port += 1
                self.server = _FakeServer(harness._port, log_path, call_delay=harness.call_delay)
                harness.servers.append(self.server)
                return self

            def __exit__(self, exc_type: Any = None, exc_val: Any = None, exc_tb: Any = None) -> bool:
                self.exited = True
                self._rec["exited"] = True
                self._rec["exit_exc_type"] = exc_type
                default_exit = None if self.quick else 0
                self.exit_codes["server"] = harness.server_exit_by_run.get(self.run_index, default_exit)
                self.memory = dict(harness.memory_by_run.get(self.run_index, {"server": 3.2}))
                self.problems.extend(harness.problems_by_run.get(self.run_index, []))
                if self.run_index in harness.teardown_error_by_run:
                    raise harness.teardown_error_by_run[self.run_index]
                return False

            def alarms(self) -> list[str]:
                return list(harness.alarms_by_run.get(self.run_index, []))

        return FakeCoopRun

    def make_bot_cls(self) -> type:
        harness = self

        class FakeBotProcess:
            def __init__(
                self,
                bot_exe: str,
                server_addr: str,
                builds_log: str,
                work_dir: str,
                name: str = "ProbeBot",
                path: str = "circle",
                radius: float = 200.0,
                speed: float = 300.0,
                init_cmds: tuple[str, ...] = (),
            ) -> None:
                self.bot_index = len(harness.bots)
                self.work_dir = os.path.abspath(work_dir)
                os.makedirs(self.work_dir, exist_ok=True)
                self.log_path = os.path.join(self.work_dir, "bot.log")
                with open(self.log_path, "w", encoding="utf-8") as f:
                    f.write(f"bot {name}\n")
                self.name = name
                self.stopped = False
                self._rec = {
                    "index": self.bot_index,
                    "bot_exe": bot_exe,
                    "server_addr": server_addr,
                    "builds_log": builds_log,
                    "work_dir": self.work_dir,
                    "name": name,
                    "path": path,
                    "radius": radius,
                    "speed": speed,
                    "init_cmds": tuple(init_cmds),
                    "stopped": False,
                }
                harness.bots.append(self._rec)
                harness.seen_temp_dirs.append(self.work_dir)

            def wait_ready(self, server: Any, timeout_s: float = 45.0) -> tuple[int, dict[str, Any]]:
                if self.bot_index in harness.wait_ready_exc_by_bot:
                    raise harness.wait_ready_exc_by_bot[self.bot_index]
                if harness.fail_wait_ready_on_bot == self.bot_index:
                    raise Failure(f"bot {self.bot_index} timed out joining")
                server.call("pos")
                slot = self.bot_index + 1
                return slot, {"x": 0.0, "y": 0.0, "z": 0.0}

            def stop(self, timeout_s: float = 15.0) -> int:
                self.stopped = True
                self._rec["stopped"] = True
                if self.bot_index in harness.bot_stop_error_by_index:
                    raise harness.bot_stop_error_by_index[self.bot_index]
                return harness.bot_exit_by_index.get(self.bot_index, 0)

        return FakeBotProcess


class CaseLoadingTests(unittest.TestCase):
    def test_default_cases(self) -> None:
        cases = playtest.load_cases()
        self.assertEqual(
            cases,
            [
                {"name": "world", "kind": "world", "area": 0, "resources": []},
                {"name": "movement", "kind": "movement", "area": 0, "resources": []},
                {"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]},
            ],
        )

    def test_quest_and_area_options(self) -> None:
        q = playtest.load_cases(quest=214, area=2)
        self.assertEqual(q, [{"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]}])
        q_default_area = playtest.load_cases(quest=99)
        self.assertEqual(q_default_area[0]["area"], 0)
        area_only = playtest.load_cases(area=3)
        self.assertEqual([(c["kind"], c["area"]) for c in area_only], [("world", 3), ("movement", 3)])

    def test_cases_from_json_string_and_file(self) -> None:
        raw = [
            {"name": "w", "kind": "world", "area": 1, "resources": ["clock"], "read_only": False},
            {"name": "q", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest:214"]},
        ]
        parsed_str = playtest.load_cases(cases_arg=json.dumps(raw))
        self.assertEqual(parsed_str, raw)

        with tempfile.TemporaryDirectory(prefix="test-playtest-cases-") as tmp:
            path = os.path.join(tmp, "cases.json")
            with open(path, "w", encoding="utf-8") as f:
                json.dump(raw, f)
            parsed_file = playtest.load_cases(cases_arg=path)
            self.assertEqual(parsed_file, raw)

    def test_invalid_cases_read_only_forged_fields_and_cli_args_rejected(self) -> None:
        for bad in (
            "not json",
            "[]",
            "{}",
            json.dumps([{"name": "", "kind": "world", "area": 0}]),
            json.dumps([{"name": "x", "kind": "other", "area": 0}]),
            json.dumps([{"name": "x", "kind": "world", "area": -1}]),
            json.dumps([{"name": "x", "kind": "world", "area": True}]),
            json.dumps([{"name": "q", "kind": "quest", "area": 2}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "quest": 214}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "resources": "bad"}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "resources": [""]}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "read_only": 0}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "read_only": "false"}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "read_only": None}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "status": "observed"}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "reason": "forged"}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "evidence": {"ok": True}}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "player": 1}]),
            json.dumps([{"name": "w", "kind": "world", "area": 0, "retry": {"status": "observed"}}]),
        ):
            with self.assertRaises(ValueError, msg=f"should reject {bad}"):
                playtest.load_cases(cases_arg=bad)

        with self.assertRaises(ValueError):
            playtest.load_cases(cases_arg='[{"name":"w","kind":"world","area":0}]', quest=214)
        with self.assertRaises(ValueError):
            playtest.load_cases(quest=-1)
        with self.assertRaises(ValueError):
            playtest.load_cases(area=-1)

        ap = playtest.build_parser()
        for bad_players in ("0", "4", "abc"):
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                ap.parse_args(["--game", "g", "--seed", "s", "--players", bad_players])
        with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
            ap.parse_args(["--game", "g", "--seed", "s", "--players", "5", "--experimental-four-players"])

        for argv in (
            ["--game", "g", "--seed", "s", "--players", "4", "--experimental-four-players"],
            ["--game", "g", "--seed", "s", "--experimental-four-players", "--players", "4"],
        ):
            parsed = ap.parse_args(argv)
            self.assertEqual(parsed.players, 4)
            self.assertTrue(parsed.experimental_four_players)


class PlaytestSuiteTests(unittest.TestCase):
    def test_default_suite_one_server_per_area_bot_args_and_cleanup(self) -> None:
        harness = _FakeHarness()
        calls: list[tuple[str, str, int]] = []

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            server.call("status")
            calls.append((case["name"], bot.name, slot))
            return {"status": "observed", "reason": "", "evidence": {"slot": slot, "kind": case["kind"]}}

        payload, table, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            playtest.default_cases(),
            players=2,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=fake_run_case,
        )

        self.assertEqual(code, 0)
        self.assertTrue(payload["ok"])
        self.assertEqual(len(harness.runs), 2)
        self.assertEqual([r["area"] for r in harness.runs], [0, 2])
        for rec in harness.runs:
            self.assertEqual(rec["players"], 0)
            self.assertFalse(rec["join"])
            self.assertIsNone(rec["runtimes"])
            self.assertFalse(rec["keep"])
            self.assertTrue(rec["exited"])
        self.assertNotEqual(harness.runs[0]["out"], harness.runs[1]["out"])

        self.assertEqual(len(harness.bots), 3)
        work_dirs = [b["work_dir"] for b in harness.bots]
        self.assertEqual(len(set(work_dirs)), 3)
        for b in harness.bots:
            self.assertEqual(b["path"], "line")
            self.assertEqual(b["radius"], 300.0)
            self.assertEqual(b["speed"], 150.0)
            self.assertEqual(b["init_cmds"], ("still",))
            self.assertTrue(b["stopped"])

        self.assertEqual([r["name"] for r in payload["rows"]], ["world", "movement", "quest-214"])
        self.assertEqual([r["player"] for r in payload["rows"]], [1, 2, 1])
        self.assertTrue(all(r["status"] == "observed" for r in payload["rows"]))
        self.assertIn("observed 3/3", table)

        for path in harness.seen_temp_dirs:
            self.assertFalse(os.path.exists(path), f"temp dir leaked: {path}")

    def test_interleaved_areas_share_one_server_and_preserve_row_order(self) -> None:
        harness = _FakeHarness()
        cases = [
            {"name": "a0-world", "kind": "world", "area": 0, "resources": []},
            {"name": "a2-quest", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]},
            {"name": "a0-move", "kind": "movement", "area": 0, "resources": []},
        ]
        payload, _, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases,
            players=2,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=lambda srv, bot, slot, c: {"status": "observed", "reason": "", "evidence": {"bot": bot.name}},
        )
        self.assertEqual(code, 0)
        self.assertEqual([r["area"] for r in harness.runs], [0, 2])
        self.assertEqual([r["name"] for r in payload["rows"]], ["a0-world", "a2-quest", "a0-move"])
        self.assertEqual([r["player"] for r in payload["rows"]], [1, 1, 2])

    def test_concurrent_wave_serializes_bridge_calls_via_lock(self) -> None:
        harness = _FakeHarness(call_delay=0.03)
        barrier = threading.Barrier(2, timeout=5.0)
        both_in_wave = threading.Event()

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            barrier.wait()
            both_in_wave.set()
            for _ in range(3):
                server.call("pos", slot=slot)
            return {"status": "observed", "reason": "", "evidence": {"slot": slot}}

        cases = [
            {"name": "world", "kind": "world", "area": 0, "resources": []},
            {"name": "movement", "kind": "movement", "area": 0, "resources": []},
        ]
        payload, _, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases,
            players=2,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=fake_run_case,
        )
        self.assertEqual(code, 0)
        self.assertTrue(both_in_wave.is_set(), "expected wave cases to run concurrently")
        self.assertEqual(len(harness.servers), 1)
        self.assertEqual(harness.servers[0].max_concurrent_calls, 1)
        self.assertEqual([r["player"] for r in payload["rows"]], [1, 2])

    def test_quests_and_mutating_cases_run_alone_and_bad_scheduler_is_rejected(self) -> None:
        harness = _FakeHarness()
        active_solo = 0
        max_active_solo = 0
        lock = threading.Lock()

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            nonlocal active_solo, max_active_solo
            if case["kind"] == "quest" or case.get("read_only") is False:
                with lock:
                    active_solo += 1
                    max_active_solo = max(max_active_solo, active_solo)
                try:
                    time.sleep(0.03)
                finally:
                    with lock:
                        active_solo -= 1
            return {"status": "observed", "reason": "", "evidence": {"case": case["name"]}}

        cases = [
            {"name": "world", "kind": "world", "area": 2, "resources": []},
            {"name": "mutate", "kind": "world", "area": 2, "resources": [], "read_only": False},
            {"name": "q214", "kind": "quest", "area": 2, "quest": 214, "resources": []},
            {"name": "q215", "kind": "quest", "area": 2, "quest": 215, "resources": []},
        ]
        payload, _, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases,
            players=3,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=fake_run_case,
        )
        self.assertEqual(code, 0)
        self.assertEqual(max_active_solo, 1)
        self.assertEqual(len(harness.runs), 1)
        self.assertEqual(len(harness.bots), 1)
        self.assertEqual([r["player"] for r in payload["rows"]], [1, 1, 1, 1])

        # A broken custom scheduler (combining quests, copying dicts, or reordering) is rejected before server start.
        for bad_scheduler in (
            lambda c, p: [list(c)],  # places quests in concurrent wave
            lambda c, p: [[dict(x)] for x in c],  # breaks case dict identity
            lambda c, p: [[x] for x in reversed(c)],  # reorders cases
        ):
            bad_harness = _FakeHarness()
            p_bad, _, c_bad = playtest.run_suite(
                "fake-game",
                "fake-seed",
                cases,
                players=3,
                preflight_fn=lambda _: 16.0,
                find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=bad_harness.make_run_cls(),
                bot_cls=bad_harness.make_bot_cls(),
                run_case_fn=fake_run_case,
                waves_fn=bad_scheduler,
            )
            self.assertEqual(c_bad, 1)
            self.assertEqual(len(bad_harness.runs), 0)
            self.assertTrue(all(r["status"] == "tool fault" for r in p_bad["rows"]))

    def test_per_group_timing_cases_per_hour_and_server_peak_gib_separating_retries(self) -> None:
        harness = _FakeHarness(
            memory_by_run={
                0: {"server": 3.4},
                1: {"server": 2.9},
                2: {"server": 4.1},
            }
        )
        attempts: dict[str, int] = {}

        def fake_run_case(server: Any, bot: Any, slot: int, case: dict[str, Any]) -> dict[str, Any]:
            name = case["name"]
            attempts[name] = attempts.get(name, 0) + 1
            if name == "movement" and attempts[name] == 1:
                return {"status": "failed", "reason": "shared movement stalled", "evidence": {"moved": 0.0}}
            if name == "movement" and attempts[name] == 2:
                return {"status": "observed", "reason": "moved alone", "evidence": {"moved": 140.0}}
            return {"status": "observed", "reason": "", "evidence": {"ok": True}}

        # Monotonic timestamps for the 3 server runs:
        # group-1 (2 cases): 100.0 -> 136.0 (36.0s -> 200.0 cases/h)
        # retry-01 (1 case): 200.0 -> 218.0 (18.0s -> 200.0 cases/h)
        # group-2 (1 case): 300.0 -> 372.0 (72.0s -> 50.0 cases/h)
        ticks = iter([100.0, 136.0, 200.0, 218.0, 300.0, 372.0])
        with mock.patch.object(playtest.time, "monotonic", side_effect=lambda: next(ticks)):
            payload, table, code = playtest.run_suite(
                "fake-game",
                "fake-seed",
                playtest.default_cases(),
                players=2,
                preflight_fn=lambda _: 16.0,
                find_bot_fn=lambda *_: "fake-bot.exe",
                run_cls=harness.make_run_cls(),
                bot_cls=harness.make_bot_cls(),
                run_case_fn=fake_run_case,
            )

        self.assertEqual(code, 1)
        self.assertFalse(payload["ok"])
        self.assertEqual([r["area"] for r in harness.runs], [0, 0, 2])
        self.assertEqual([r["shared"] for r in payload["runs"]], [True, False, False])
        self.assertEqual([r["retry"] for r in payload["runs"]], [False, True, False])
        self.assertEqual(payload["runs"][0]["elapsed_s"], 36.0)
        self.assertEqual(payload["runs"][0]["cases_per_hour"], 200.0)
        self.assertEqual(payload["runs"][0]["server_peak_gib"], 3.4)
        self.assertEqual(payload["runs"][1]["cases"], ["movement"])
        self.assertEqual(payload["runs"][1]["elapsed_s"], 18.0)
        self.assertEqual(payload["runs"][1]["cases_per_hour"], 200.0)
        self.assertEqual(payload["runs"][1]["server_peak_gib"], 2.9)
        self.assertEqual(payload["runs"][2]["elapsed_s"], 72.0)
        self.assertEqual(payload["runs"][2]["cases_per_hour"], 50.0)
        self.assertEqual(payload["runs"][2]["server_peak_gib"], 4.1)

        metrics = payload["metrics"]
        self.assertEqual(metrics["total_elapsed_s"], 126.0)
        self.assertEqual(metrics["server_peak_gib"], 4.1)
        self.assertEqual(
            metrics["groups"],
            {
                "count": 2,
                "cases": 3,
                "elapsed_s": 108.0,
                "cases_per_hour": 100.0,
                "server_peak_gib": 4.1,
            },
        )
        self.assertEqual(
            metrics["retries"],
            {
                "count": 1,
                "cases": 1,
                "elapsed_s": 18.0,
                "cases_per_hour": 200.0,
                "server_peak_gib": 2.9,
            },
        )

        move_row = payload["rows"][1]
        self.assertEqual(move_row["status"], "failed")
        self.assertEqual(move_row["reason"], "shared movement stalled")
        self.assertEqual(move_row["evidence"], {"moved": 0.0})
        self.assertEqual(move_row["player"], 2)
        self.assertIn("retry", move_row)
        self.assertEqual(move_row["retry"]["status"], "observed")
        self.assertEqual(move_row["retry"]["reason"], "moved alone")
        self.assertEqual(move_row["retry"]["evidence"], {"moved": 140.0})
        self.assertEqual(move_row["retry"]["player"], 1)
        self.assertEqual(move_row["retry"]["elapsed_s"], 18.0)
        self.assertEqual(move_row["retry"]["server_peak_gib"], 2.9)
        self.assertEqual(move_row["retry"]["problems"], [])
        self.assertIsNone(move_row["retry"]["error"])
        self.assertNotIn("retry", payload["rows"][0])
        self.assertNotIn("retry", payload["rows"][2])
        self.assertIn("movement", table)
        self.assertIn("shared movement stalled", table)
        self.assertIn("moved alone", table)

    def test_lone_failed_case_not_retried(self) -> None:
        harness = _FakeHarness()
        cases = [{"name": "quest-214", "kind": "quest", "area": 2, "quest": 214, "resources": ["quest"]}]
        payload, _, code = playtest.run_suite(
            "fake-game",
            "fake-seed",
            cases,
            players=2,
            preflight_fn=lambda _: 16.0,
            find_bot_fn=lambda *_: "fake-bot.exe",
            run_cls=harness.make_run_cls(),
            bot_cls=harness.make_bot_cls(),
            run_case_fn=lambda *_: {"status": "failed", "reason": "did not complete", "evidence": {}},
        )
        self.assertEqual(code, 1)
        self.assertEqual(len(harness.runs), 1)
        self.assertNotIn("retry", payload["rows"][0])
        self.assertEqual(payload["metrics"]["retries"]["count"], 0)


if __name__ == "__main__":
    unittest.main()
