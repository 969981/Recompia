#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for quests/command_checks.py:
  python -B -m unittest tools/coop-test/quests/test_command_checks.py
  python -B -m unittest discover -s tools/coop-test/quests -t tools/coop-test
"""
from __future__ import annotations

import inspect
import json
import os
import sys
import types
import unittest
from typing import Any
from unittest import mock

_HERE = os.path.dirname(os.path.abspath(__file__))
_ROOT = os.path.dirname(_HERE)
if _ROOT not in sys.path:
    sys.path.insert(0, _ROOT)

import play_commands  # noqa: E402
from companion import BridgeError  # noqa: E402
from quests import command_checks as cc  # noqa: E402
from quests.commands import PlayerCommands  # noqa: E402
from quests.errors import ActError, GameGone, SetupError  # noqa: E402


class _FakeClock:
    def __init__(self, start: float = 100.0) -> None:
        self.now = start
        self.sleeps: list[float] = []

    def monotonic(self) -> float:
        return self.now

    def sleep(self, seconds: float) -> None:
        self.sleeps.append(seconds)
        self.now += seconds


class _FakeServer:
    def __init__(self) -> None:
        self.is_alive = True
        self.calls: list[tuple[str, dict[str, Any]]] = []
        self.console_calls: list[tuple[str, str | None]] = []
        self.handlers: dict[str, Any] = {}
        self.console_lines: list[str] = []
        self.log_text = ""

    def alive(self) -> bool:
        return self.is_alive

    def call(self, method: str, **params: Any) -> Any:
        self.calls.append((method, params))
        handler = self.handlers[method]
        return handler(**params) if callable(handler) else handler

    def console(self, cmd: str, wait_for: str | None = None) -> list[str]:
        self.console_calls.append((cmd, wait_for))
        return list(self.console_lines)

    def read_log(self) -> str:
        return self.log_text


class _FakePlayer:
    def __init__(self, slot: int = 1) -> None:
        self.is_running = True
        self.slot = slot
        self.calls: list[tuple[str, dict[str, Any]]] = []
        self.presses: list[tuple[str, int]] = []
        self.handlers: dict[str, Any] = {}

    def running(self) -> bool:
        return self.is_running

    def status(self) -> dict[str, Any]:
        return {"member": self.slot}

    def call(self, method: str, **params: Any) -> Any:
        self.calls.append((method, params))
        handler = self.handlers[method]
        return handler(**params) if callable(handler) else handler

    def press(self, button: str, frames: int = 6) -> None:
        self.presses.append((button, frames))


_MUTATING_METHODS = frozenset({
    "pad.stick", "pad.press", "pad.clear", "tp", "bag.give",
    "quest.start", "quest.state", "quest.met", "leave",
})


class SpecsContractTests(unittest.TestCase):
    def test_specs_count_shape_uniqueness_and_arity(self) -> None:
        self.assertTrue(cc.SPECS)
        self.assertFalse(set(cc.SPECS) & set(play_commands.ACTIONS))
        for name, spec in cc.SPECS.items():
            self.assertEqual(play_commands.SPECS[name], spec)

        pc_methods = set(PlayerCommands.__dict__)
        seen_methods: set[str] = set()
        for cli_name, spec in cc.SPECS.items():
            with self.subTest(cli_name=cli_name):
                self.assertIsInstance(cli_name, str)
                self.assertEqual(cli_name, cli_name.lower())
                self.assertFalse(any(ch.isspace() for ch in cli_name))
                self.assertIsInstance(spec, tuple)
                self.assertEqual(len(spec), 2)
                method_name, bounds = spec
                self.assertIsInstance(method_name, str)
                self.assertNotIn(method_name, seen_methods)
                seen_methods.add(method_name)
                self.assertNotIn(method_name, pc_methods)
                self.assertTrue(hasattr(cc.CommandChecks, method_name))
                fn = getattr(cc.CommandChecks, method_name)
                self.assertTrue(callable(fn))
                params = list(inspect.signature(fn).parameters.values())[1:]
                self.assertEqual(len(params), len(bounds))
                self.assertIsInstance(bounds, tuple)
                for lo, hi in bounds:
                    self.assertIsInstance(lo, int)
                    self.assertIsInstance(hi, int)
                    self.assertNotIsInstance(lo, bool)
                    self.assertNotIsInstance(hi, bool)
                    self.assertLessEqual(lo, hi)

    def test_specs_parse_with_play_commands_parser(self) -> None:
        merged = {**play_commands.SPECS, **cc.SPECS}
        with mock.patch.object(play_commands, "SPECS", merged):
            for cli_name, (_, bounds) in cc.SPECS.items():
                with self.subTest(cli_name=cli_name):
                    lo_line = " ".join([cli_name] + [str(lo) for lo, _ in bounds])
                    hi_line = " ".join([cli_name] + [str(hi) for _, hi in bounds])
                    self.assertEqual(
                        play_commands.parse_line(lo_line, 1)[1],
                        (cli_name, [lo for lo, _ in bounds]),
                    )
                    self.assertEqual(
                        play_commands.parse_line(hi_line, 2)[1],
                        (cli_name, [hi for _, hi in bounds]),
                    )
                    if bounds:
                        bad_lo = " ".join([cli_name] + [str(bounds[0][0] - 1)] + [str(lo) for lo, _ in bounds[1:]])
                        with self.assertRaises(ValueError):
                            play_commands.parse_line(bad_lo, 3)


class CommandChecksTests(unittest.TestCase):
    def setUp(self) -> None:
        self.clock = _FakeClock()
        self.server = _FakeServer()
        self.player = _FakePlayer(slot=1)
        self.run = types.SimpleNamespace(server=self.server, players=[self.player])
        self.cmds = PlayerCommands(self.run, sleep=self.clock.sleep)
        patcher = mock.patch.object(cc.time, "monotonic", self.clock.monotonic)
        patcher.start()
        self.addCleanup(patcher.stop)

    def _assert_read_only(self) -> None:
        self.assertEqual(self.player.presses, [])
        for method, _ in self.server.calls:
            self.assertNotIn(method, _MUTATING_METHODS)
        for method, _ in self.player.calls:
            self.assertNotIn(method, _MUTATING_METHODS)
        for cmd, _ in self.server.console_calls:
            self.assertEqual(cmd, "requests")

    def _assert_json_safe(self, result: dict[str, Any]) -> None:
        encoded = json.dumps(result)
        self.assertEqual(json.loads(encoded), result)

    # -- quests --

    def test_quest_why(self) -> None:
        self.server.handlers["quest.why"] = lambda quest: {
            "quest": quest,
            "state": 3,
            "steps": [{"id": 10, "met": False}],
            "gates": [{"type": 5, "start": False, "met": True, "raw16": [1, 2, 3, 4, 5, 6]}],
        }
        res = self.cmds.quest_why(214)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res["quest"], 214)
        self.assertEqual(res["state"], 3)
        self.assertEqual(res["steps"], [{"id": 10, "met": False}])
        self.assertEqual(res["gates"], [{"type": 5, "start": False, "met": True, "raw16": [1, 2, 3, 4, 5, 6]}])

        with self.assertRaises(ValueError):
            self.cmds.quest_why(0)

    def test_expect_quest_polls_and_times_out(self) -> None:
        states = iter([2, 3, 4])
        self.server.handlers["quest.get"] = lambda quest: {
            "id": quest, "state": next(states), "list": "open", "met": False,
        }
        res = self.cmds.expect_quest(214, 4)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res, {"quest": 214, "state": 4, "list": "open", "met": False})
        self.assertEqual(len(self.clock.sleeps), 2)

        self.server.handlers["quest.get"] = lambda quest: {
            "id": quest, "state": 3, "list": "open", "met": False,
        }
        with self.assertRaisesRegex(ActError, r"quest 214 state 4 not met"):
            self.cmds.expect_quest(214, 4)

        with self.assertRaises(ValueError):
            self.cmds.expect_quest(214, 5)
        with self.assertRaises(ValueError):
            self.cmds.expect_quest(214, True)

    def test_expect_quest_met(self) -> None:
        flags = iter([False, True])
        self.server.handlers["quest.get"] = lambda quest: {
            "id": quest, "state": 3, "list": "open", "met": next(flags),
        }
        res = self.cmds.expect_quest_met(50)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertTrue(res["met"])
        self.assertEqual(len(self.clock.sleeps), 1)

        self.server.handlers["quest.get"] = lambda quest: {
            "id": quest, "state": 3, "list": "open", "met": False,
        }
        with self.assertRaisesRegex(ActError, r"quest 50 met not met"):
            self.cmds.expect_quest_met(50)

    # -- requests --

    def test_request_listed_and_unlisted(self) -> None:
        self.server.console_lines = [
            "unique 7: state 3, progress 1, flags 0x0a; bound actor 0x1234, chara 44",
            "quests begun (1): 10:3",
        ]
        res = self.cmds.request(7)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(
            res,
            {
                "request": 7, "listed": True, "state": 3, "progress": 1,
                "flags": "0a", "actor": "1234", "resident": 44,
            },
        )

        missing = self.cmds.request(99)
        self._assert_json_safe(missing)
        self.assertEqual(
            missing,
            {
                "request": 99, "listed": False, "state": None, "progress": None,
                "flags": None, "actor": None, "resident": None,
            },
        )

    def test_expect_request_state_and_unlisted_zero(self) -> None:
        snapshots = iter([
            ["unique 7: state 2, progress 0, flags 0x00; bound actor 0x10, chara 44"],
            ["unique 7: state 3, progress 0, flags 0x00; bound actor 0x10, chara 44"],
        ])
        self.server.console = lambda cmd, wait_for=None: (
            self.server.console_calls.append((cmd, wait_for)) or next(snapshots)
        )
        res = self.cmds.expect_request(7, 3)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res["state"], 3)

        snapshots2 = iter([
            ["unique 7: state 4, progress 1, flags 0x00; bound actor 0x10, chara 44"],
            ["quests begun (0): "],
        ])
        self.server.console = lambda cmd, wait_for=None: (
            self.server.console_calls.append((cmd, wait_for)) or next(snapshots2)
        )
        cleared = self.cmds.expect_request(7, 0)
        self._assert_json_safe(cleared)
        self.assertFalse(cleared["listed"])

        self.server.console = lambda cmd, wait_for=None: [
            "unique 7: state 2, progress 0, flags 0x00; bound actor 0x10, chara 44"
        ]
        with self.assertRaisesRegex(ActError, r"unique request 7 state 4 not met"):
            self.cmds.expect_request(7, 4)

    # -- bag and PP --

    def test_expect_bag_and_at_least_and_pp(self) -> None:
        counts = iter([1, 3])
        self.server.handlers["player"] = lambda slot: {
            "pp": 42,
            "slots": [{"item": 12, "count": next(counts)}, {"item": 99, "count": 5}],
        }
        res = self.cmds.expect_bag(12, 3)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res, {"slot": 1, "item": 12, "count": 3})

        counts2 = iter([2, 6])
        self.server.handlers["player"] = lambda slot: {
            "pp": 42,
            "slots": [{"item": 12, "count": next(counts2)}],
        }
        res2 = self.cmds.expect_bag_at_least(12, 5)
        self._assert_json_safe(res2)
        self.assertEqual(res2, {"slot": 1, "item": 12, "minimum": 5, "count": 6})

        self.server.handlers["player"] = lambda slot: {"pp": 42, "slots": [{"item": 12, "count": 1}]}
        pp_res = self.cmds.pp()
        self._assert_json_safe(pp_res)
        self.assertEqual(pp_res, {"slot": 1, "pp": 42})

        with self.assertRaisesRegex(ActError, r"bag item 12 count == 5 not met"):
            self.cmds.expect_bag(12, 5)
        with self.assertRaisesRegex(ActError, r"bag item 12 count >= 5 not met"):
            self.cmds.expect_bag_at_least(12, 5)

        self.server.handlers["player"] = lambda slot: {"slots": []}
        with self.assertRaises(SetupError):
            self.cmds.pp()

    # -- blocks --

    def test_block_expect_block_and_expect_ahead(self) -> None:
        self.server.handlers["cell"] = lambda x, y, z: {"block": 15 if (x, y, z) == (10, 2, 20) else 0}
        res = self.cmds.block(10, 2, 20)
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res, {"cell": [10, 2, 20], "block": 15})

        seq = iter([15, 0])
        self.server.handlers["cell"] = lambda x, y, z: {"block": next(seq)}
        res2 = self.cmds.expect_block(10, 2, 20, 0)
        self._assert_json_safe(res2)
        self.assertEqual(res2, {"cell": [10, 2, 20], "block": 0})

        # cell (1024, 2, 1024) -> x=50, y=200, z=50; ahead is (1024, 2, 1025)
        self.server.handlers["pos"] = {
            "players": [{"slot": 1, "member": 1, "x": 50.0, "y": 200.0, "z": 50.0}]
        }
        ahead_seq = iter([8, 0])
        seen_cells: list[tuple[int, int, int]] = []
        self.server.handlers["cell"] = lambda x, y, z: (
            seen_cells.append((x, y, z)) or {"block": next(ahead_seq)}
        )
        res3 = self.cmds.expect_ahead(0)
        self._assert_json_safe(res3)
        self.assertEqual(res3, {"cell": [1024, 2, 1025], "block": 0})
        self.assertEqual(seen_cells, [(1024, 2, 1025), (1024, 2, 1025)])

        self.server.handlers["cell"] = lambda x, y, z: {"block": 9}
        with self.assertRaisesRegex(ActError, r"cell \[10, 2, 20\] block 0 not met"):
            self.cmds.expect_block(10, 2, 20, 0)

    # -- abilities --

    def test_ability_and_expect_ability(self) -> None:
        self.player.handlers["ability"] = {"current": 2}
        res = self.cmds.ability()
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res, {"ability": 2})

        seq = iter([2, 4])
        self.player.handlers["ability"] = lambda: {"current": next(seq)}
        res2 = self.cmds.expect_ability(4)
        self._assert_json_safe(res2)
        self.assertEqual(res2, {"ability": 4})

        self.player.handlers["ability"] = {"current": 1}
        with self.assertRaisesRegex(ActError, r"ability 4 not met"):
            self.cmds.expect_ability(4)

    # -- NPCs --

    def test_npc_location_and_expect_near(self) -> None:
        self.server.handlers["pos"] = {
            "players": [{"slot": 1, "member": 1, "x": 50.0, "y": 200.0, "z": 50.0}]
        }
        self.server.handlers["npcs"] = {
            "npcs": [
                {"chara": 44, "actor_id": 20, "x": 550.0, "y": 200.0, "z": 50.0},
                {"chara": 44, "actor_id": 10, "x": 150.0, "y": 200.0, "z": 50.0},
            ]
        }
        loc = self.cmds.npc_location(44)
        self._assert_json_safe(loc)
        self._assert_read_only()
        self.assertEqual(loc["actor_id"], 10)
        self.assertEqual(loc["distance"], 100.0)
        self.assertEqual(loc["cell"], [1025, 2, 1024])

        with self.assertRaises(SetupError):
            self.cmds.npc_location(999)

        npc_frames = iter([
            {"npcs": []},
            {"npcs": [{"chara": 44, "actor_id": 10, "x": 350.0, "y": 200.0, "z": 50.0}]},
            {"npcs": [{"chara": 44, "actor_id": 10, "x": 90.0, "y": 200.0, "z": 50.0}]},
        ])
        self.server.handlers["npcs"] = lambda: next(npc_frames)
        near = self.cmds.expect_near(44, 50)
        self._assert_json_safe(near)
        self.assertEqual(near, {"chara": 44, "radius": 50, "distance": 40.0, "cell": [1024, 2, 1024], "actor_id": 10})

        self.server.handlers["npcs"] = {"npcs": []}
        with self.assertRaisesRegex(ActError, r"creature 44 within 50 not met.*not in area"):
            self.cmds.expect_near(44, 50)

    # -- area --

    def test_area_and_expect_area_with_transient_bridge_error(self) -> None:
        self.server.handlers["status"] = {"area": 2, "stage_up": True}
        self.player.handlers["status"] = {"area": 2, "stage_up": True, "placed": True}
        res = self.cmds.area()
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(
            res,
            {
                "server_area": 2, "client_area": 2,
                "server_stage_up": True, "client_stage_up": True, "placed": True,
            },
        )

        calls = {"n": 0}

        def srv_status() -> dict[str, Any]:
            calls["n"] += 1
            if calls["n"] == 1:
                raise BridgeError("reconnecting")
            if calls["n"] == 2:
                return {"area": 2, "stage_up": False}
            return {"area": 2, "stage_up": True}

        self.server.handlers["status"] = srv_status
        self.player.handlers["status"] = {"area": 2, "stage_up": True, "placed": True}
        ready = self.cmds.expect_area(2)
        self._assert_json_safe(ready)
        self.assertEqual(ready["server_area"], 2)
        self.assertTrue(ready["placed"])

        self.server.handlers["status"] = {"area": 1, "stage_up": True}
        self.player.handlers["status"] = {"area": 1, "stage_up": True, "placed": True}
        with self.assertRaisesRegex(ActError, r"area 2 ready not met"):
            self.cmds.expect_area(2)

    # -- screen, talks, walls, and process exit --

    def test_screen_and_expect_world_screen(self) -> None:
        busy = {
            "kind": "talk", "menu_up": False, "loading": False,
            "fade_out": False, "fade_busy": False, "input_locked": True,
        }
        fading = {
            "kind": "none", "menu_up": False, "loading": False,
            "fade_out": False, "fade_busy": True, "input_locked": False,
        }
        clear = {
            "kind": "none", "menu_up": False, "loading": False,
            "fade_out": False, "fade_busy": False, "input_locked": False,
        }
        self.player.handlers["ui.screen"] = busy
        cur = self.cmds.screen()
        self._assert_json_safe(cur)
        self._assert_read_only()
        self.assertEqual(cur["kind"], "talk")
        self.assertFalse(cur["world"])

        frames = iter([busy, fading, clear])
        self.player.handlers["ui.screen"] = lambda: next(frames)
        world = self.cmds.expect_world_screen()
        self._assert_json_safe(world)
        self.assertTrue(world["world"])
        self.assertEqual(world["kind"], "none")

        self.player.handlers["ui.screen"] = busy
        with self.assertRaisesRegex(ActError, r"clear world screen not met"):
            self.cmds.expect_world_screen()

    def test_expect_no_talk_and_expect_no_walls(self) -> None:
        logs = iter([
            "talks: talk 11 started: slot 1 with creature 44, event 100, scene 5\n",
            (
                "talks: talk 11 started: slot 1 with creature 44, event 100, scene 5\n"
                "talks: talk 11 of slot 1 with creature 44 over after 1.2 s: done; 1 answers, 0 by default\n"
            ),
        ])
        self.server.read_log = lambda: next(logs)
        res = self.cmds.expect_no_talk()
        self._assert_json_safe(res)
        self._assert_read_only()
        self.assertEqual(res, {"active_talks": []})

        self.server.read_log = lambda: "talks: talk 12 started: slot 1 with creature 44, event 100, scene 5\n"
        with self.assertRaisesRegex(ActError, r"all server talks ended not met.*\[12\]"):
            self.cmds.expect_no_talk()

        self.player.handlers["wall.violations"] = {}
        with self.assertRaises(SetupError):
            self.cmds.expect_no_walls()
        self.player.handlers["wall.violations"] = {"total": 0}
        self.assertEqual(self.cmds.expect_no_walls(), {"violations": 0})

        self.player.handlers["wall.violations"] = {"total": 3}
        with self.assertRaisesRegex(ActError, r"3 wall violation"):
            self.cmds.expect_no_walls()

    def test_game_gone_stops_polling_immediately(self) -> None:
        self.server.is_alive = False
        with self.assertRaises(GameGone):
            self.cmds.expect_ability(1)

        self.server.is_alive = True
        self.player.is_running = False
        with self.assertRaises(GameGone):
            self.cmds.screen()


if __name__ == "__main__":
    unittest.main()
