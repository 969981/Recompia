# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for scenarios/follower_walk.py observation logic."""
from __future__ import annotations

import os
import sys
import unittest
from unittest import mock

_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, _HERE)
sys.path.insert(0, os.path.join(_HERE, "scenarios"))
import follower_walk as fw  # noqa: E402


class FakeClock:
    def __init__(self) -> None:
        self.now = 0.0

    def monotonic(self) -> float:
        return self.now

    def sleep(self, dt: float) -> None:
        self.now += dt


class FakePlayer:
    def __init__(self, on_stick=None) -> None:
        self.calls: list[tuple[str, dict]] = []
        self._on_stick = on_stick

    def call(self, method: str, **kwargs):
        self.calls.append((method, kwargs))
        if method == "pad.stick" and self._on_stick is not None:
            self._on_stick(kwargs)
        return {}

    def screen(self) -> str:
        return "world"


class FakeServer:
    def __init__(self, npcs_fn, followers_fn) -> None:
        self._npcs_fn = npcs_fn
        self._followers_fn = followers_fn

    def call(self, method: str, **kwargs):
        if method == "npcs":
            return {"npcs": self._npcs_fn()}
        raise AssertionError(f"unexpected server.call({method!r})")

    def console(self, cmd: str, *args):
        if cmd == "followers":
            return self._followers_fn()
        raise AssertionError(f"unexpected server.console({cmd!r})")


class FakeRun:
    def __init__(self, server, player) -> None:
        self.server = server
        self.players = [player]


def _run_scenario(
    *,
    slot: int = 1,
    initial_player: tuple[float, float] = (0.0, 0.0),
    npcs_fn,
    followers_fn,
    on_stick=None,
    on_follow=None,
):
    clock = FakeClock()
    state = {"px": initial_player[0], "pz": initial_player[1]}

    def stick_handler(kwargs):
        if on_stick is not None:
            on_stick(state, kwargs)

    player = FakePlayer(on_stick=stick_handler)
    server = FakeServer(npcs_fn=npcs_fn, followers_fn=followers_fn)
    fake_run = FakeRun(server, player)

    class FakePort:
        def __init__(self, _run):
            pass

        def follow(self, chara):
            if on_follow is not None:
                on_follow(chara)

    def fake_player_pos(_server, req_slot):
        if req_slot != slot:
            return None
        return {"x": state["px"], "z": state["pz"]}

    with (
        mock.patch.object(fw.time, "monotonic", clock.monotonic),
        mock.patch.object(fw.time, "sleep", clock.sleep),
        mock.patch.object(fw, "settle", lambda *a, **kw: None),
        mock.patch.object(fw, "slot_of", lambda _p: slot),
        mock.patch.object(fw, "CoopPort", FakePort),
        mock.patch.object(fw, "player_pos", fake_player_pos),
        mock.patch.dict(os.environ, {}, clear=False),
    ):
        os.environ.pop("COOP_TEST_FOLLOWER", None)
        res = fw.run(fake_run)
    return res, player


class FollowerWalkTests(unittest.TestCase):
    def test_actual_distance_closure_succeeds(self) -> None:
        phase = {"invited": False, "walked": False, "polls": 0}

        def npcs():
            if not phase["walked"]:
                return [{"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True}]
            phase["polls"] += 1
            z = 50.0 + min(phase["polls"] * 100.0, 300.0)
            return [{"chara": 10, "actor_id": 101, "x": 0.0, "z": z, "drawn": True}]

        def followers():
            if not phase["invited"]:
                return []
            return ["follower data 7 chara 10 -> slot 1"]

        def on_stick(state, kwargs):
            if kwargs["ly"] > 0:
                state["pz"] += 600.0
                phase["walked"] = True

        res, player = _run_scenario(
            slot=1,
            npcs_fn=npcs,
            followers_fn=followers,
            on_stick=on_stick,
            on_follow=lambda _c: phase.__setitem__("invited", True),
        )
        self.assertEqual(res["chara"], 10)
        self.assertEqual(res["actor_id"], 101)
        self.assertEqual(res["slot"], 1)
        self.assertEqual(res["follower"], "follower data 7 chara 10 -> slot 1")
        self.assertGreaterEqual(res["player_moved"], fw.MIN_PLAYER_MOVE)
        self.assertGreaterEqual(res["npc_moved"], fw.MIN_FOLLOW_CLOSE)
        self.assertGreaterEqual(res["closed"], fw.MIN_FOLLOW_CLOSE)
        self.assertLess(res["gap_now"], res["gap_before"])
        self.assertEqual(player.calls[-1], ("pad.clear", {}))

    def test_wrong_slot_rejected_before_walk(self) -> None:
        invited = {"done": False}

        def npcs():
            return [{"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True}]

        def followers():
            if not invited["done"]:
                return []
            return ["follower data 7 chara 10 -> slot 2"]

        with self.assertRaisesRegex(AssertionError, r"missing 'follower data N chara 10 -> slot 1'"):
            _run_scenario(
                slot=1,
                npcs_fn=npcs,
                followers_fn=followers,
                on_follow=lambda _c: invited.__setitem__("done", True),
            )

    def test_wrong_actor_moving_does_not_count(self) -> None:
        phase = {"invited": False, "walked": False}

        def npcs():
            if not phase["walked"]:
                return [
                    {"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True},
                    {"chara": 10, "actor_id": 202, "x": 0.0, "z": 500.0, "drawn": True},
                ]
            # Original actor_id 101 stays stationary; different actor_id 202 closes to player.
            return [
                {"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True},
                {"chara": 10, "actor_id": 202, "x": 0.0, "z": 590.0, "drawn": True},
            ]

        def followers():
            return ["follower data 7 chara 10 -> slot 1"] if phase["invited"] else []

        def on_stick(state, kwargs):
            if kwargs["ly"] > 0:
                state["pz"] += 600.0
                phase["walked"] = True

        with self.assertRaisesRegex(AssertionError, r"actor_id 101 did not close distance"):
            _run_scenario(
                slot=1,
                npcs_fn=npcs,
                followers_fn=followers,
                on_stick=on_stick,
                on_follow=lambda _c: phase.__setitem__("invited", True),
            )

    def test_wrong_actor_replacing_original_fails_disappeared(self) -> None:
        phase = {"invited": False, "walked": False}

        def npcs():
            if not phase["walked"]:
                return [{"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True}]
            return [{"chara": 10, "actor_id": 999, "x": 0.0, "z": 550.0, "drawn": True}]

        def followers():
            return ["follower data 7 chara 10 -> slot 1"] if phase["invited"] else []

        def on_stick(state, kwargs):
            if kwargs["ly"] > 0:
                state["pz"] += 600.0
                phase["walked"] = True

        with self.assertRaisesRegex(AssertionError, r"actor_id 101 disappeared during walk"):
            _run_scenario(
                slot=1,
                npcs_fn=npcs,
                followers_fn=followers,
                on_stick=on_stick,
                on_follow=lambda _c: phase.__setitem__("invited", True),
            )

    def test_stationary_follower_fails(self) -> None:
        phase = {"invited": False}

        def npcs():
            return [{"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True}]

        def followers():
            return ["follower data 7 chara 10 -> slot 1"] if phase["invited"] else []

        def on_stick(state, kwargs):
            if kwargs["ly"] > 0:
                state["pz"] += 600.0

        with self.assertRaisesRegex(AssertionError, r"did not close distance.*npc_moved=0\.0.*closed=0\.0"):
            _run_scenario(
                slot=1,
                npcs_fn=npcs,
                followers_fn=followers,
                on_stick=on_stick,
                on_follow=lambda _c: phase.__setitem__("invited", True),
            )

    def test_sideways_follower_fails(self) -> None:
        phase = {"invited": False, "walked": False}

        def npcs():
            x = 300.0 if phase["walked"] else 0.0
            return [{"chara": 10, "actor_id": 101, "x": x, "z": 50.0, "drawn": True}]

        def followers():
            return ["follower data 7 chara 10 -> slot 1"] if phase["invited"] else []

        def on_stick(state, kwargs):
            if kwargs["ly"] > 0:
                state["pz"] += 600.0
                phase["walked"] = True

        with self.assertRaisesRegex(AssertionError, r"did not close distance.*npc_moved=300\.0.*closed=-"):
            _run_scenario(
                slot=1,
                npcs_fn=npcs,
                followers_fn=followers,
                on_stick=on_stick,
                on_follow=lambda _c: phase.__setitem__("invited", True),
            )

    def test_player_blocked_fails_and_clears_pad(self) -> None:
        phase = {"invited": False}
        player_box: list[FakePlayer] = []

        def npcs():
            return [{"chara": 10, "actor_id": 101, "x": 0.0, "z": 50.0, "drawn": True}]

        def followers():
            return ["follower data 7 chara 10 -> slot 1"] if phase["invited"] else []

        clock = FakeClock()
        player = FakePlayer(on_stick=lambda _kw: None)
        player_box.append(player)
        server = FakeServer(npcs_fn=npcs, followers_fn=followers)

        class FakePort:
            def __init__(self, _run):
                pass

            def follow(self, _chara):
                phase["invited"] = True

        with (
            mock.patch.object(fw.time, "monotonic", clock.monotonic),
            mock.patch.object(fw.time, "sleep", clock.sleep),
            mock.patch.object(fw, "settle", lambda *a, **kw: None),
            mock.patch.object(fw, "slot_of", lambda _p: 1),
            mock.patch.object(fw, "CoopPort", FakePort),
            mock.patch.object(fw, "player_pos", lambda _s, _slot: {"x": 0.0, "z": 0.0}),
            mock.patch.dict(os.environ, {}, clear=False),
        ):
            os.environ.pop("COOP_TEST_FOLLOWER", None)
            with self.assertRaisesRegex(AssertionError, r"player did not move away from settled NPC"):
                fw.run(FakeRun(server, player))

        self.assertIn(("pad.clear", {}), player_box[0].calls)
        self.assertEqual(player_box[0].calls[-1], ("pad.clear", {}))

    def test_pad_cleanup_on_exception(self) -> None:
        clock = FakeClock()

        def boom(_kw):
            raise RuntimeError("injected stick failure")

        player = FakePlayer(on_stick=boom)
        server = FakeServer(npcs_fn=lambda: [], followers_fn=lambda: [])

        with (
            mock.patch.object(fw.time, "monotonic", clock.monotonic),
            mock.patch.object(fw.time, "sleep", clock.sleep),
            mock.patch.object(fw, "player_pos", lambda _s, _slot: {"x": 0.0, "z": 0.0}),
        ):
            with self.assertRaisesRegex(RuntimeError, "injected stick failure"):
                fw._walk_away(server, player, 1, (0.0, 0.0), (0.0, 50.0), 50.0)

        self.assertEqual(player.calls[-1], ("pad.clear", {}))


if __name__ == "__main__":
    unittest.main()
