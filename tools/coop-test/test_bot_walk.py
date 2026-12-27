# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for bot_walk classifier and observer: python -B -m unittest tools/coop-test/test_bot_walk.py"""
from __future__ import annotations

import json
import os
import sys
import unittest
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_walk as bw  # noqa: E402


def npc(
    chara: int,
    actor_id: int,
    x: float,
    y: float,
    z: float,
    *,
    target: list[float] | tuple[float, float, float] = (200.0, 0.0, 0.0),
    arrived: bool = False,
    failed: bool = False,
    stuck_seconds: float = 0.0,
    has_path: bool = True,
) -> dict[str, Any]:
    return {
        "chara": chara,
        "actor_id": actor_id,
        "x": x,
        "y": y,
        "z": z,
        "walk": {
            "target": list(target),
            "arrived": arrived,
            "failed": failed,
            "stuck_seconds": stuck_seconds,
            "has_path": has_path,
        },
    }


def npc_no_walk(chara: int, actor_id: int, x: float, y: float, z: float) -> dict[str, Any]:
    return {"chara": chara, "actor_id": actor_id, "x": x, "y": y, "z": z}


def snap(*entries: dict[str, Any]) -> dict[str, Any]:
    return {"count": len(entries), "npcs": list(entries)}


class ClassifierTests(unittest.TestCase):
    def assert_valid_result(self, res: dict[str, Any], expected_status: str) -> None:
        self.assertEqual(res["status"], expected_status)
        self.assertIsInstance(res["reason"], str)
        self.assertTrue(res["reason"])
        self.assertIsInstance(res["evidence"], dict)
        serialized = json.dumps(res)
        self.assertNotIn("pass", res["status"].lower())
        self.assertNotIn("pass", res["reason"].lower())
        self.assertTrue(serialized)

    def test_sustained_horizontal_walk_then_native_arrival(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 40.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.50, snap(npc(10, 1, 80.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 1, 130.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (1.00, snap(npc(10, 1, 180.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (1.25, snap(npc(10, 1, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_OBSERVED)
        self.assertEqual(len(res["evidence"]["observed_walks"]), 1)
        w = res["evidence"]["observed_walks"][0]
        self.assertEqual(w["actor"], [10, 1])
        self.assertGreaterEqual(w["progress_steps"], bw.MIN_PROGRESS_STEPS)
        self.assertAlmostEqual(w["observed_progress"], 200.0)

    def test_arrival_with_cleared_zero_target_when_path_ends(self) -> None:
        samples = [
            (0.00, snap(npc(10, 2, 100.0, 0.0, 100.0, target=[300.0, 0.0, 100.0]))),
            (0.25, snap(npc(10, 2, 150.0, 0.0, 100.0, target=[300.0, 0.0, 100.0]))),
            (0.50, snap(npc(10, 2, 200.0, 0.0, 100.0, target=[300.0, 0.0, 100.0]))),
            (0.75, snap(npc(10, 2, 260.0, 0.0, 100.0, target=[300.0, 0.0, 100.0]))),
            (1.00, snap(npc(10, 2, 300.0, 0.0, 100.0, target=[0.0, 0.0, 0.0], has_path=False, arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_OBSERVED)

    def test_already_arrived_from_first_sample_is_not_reachable(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
            (0.25, snap(npc(10, 1, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)

    def test_load_jump_directly_to_target_rejected(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 1000.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
        self.assertEqual(len(res["evidence"]["load_jumps"]), 1)
        self.assertIn("load jump", res["reason"])

    def test_load_jump_mid_walk_resets_episode_and_blocks_false_arrival(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 30.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0]))),
            (0.50, snap(npc(10, 1, 60.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 1, 90.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0]))),
            (1.00, snap(npc(10, 1, 990.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0]))),
            (1.25, snap(npc(10, 1, 1000.0, 0.0, 0.0, target=[1000.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
        self.assertEqual(len(res["evidence"]["load_jumps"]), 1)
        self.assertEqual(len(res["evidence"]["incomplete_arrivals"]), 1)

    def test_load_jump_followed_by_sustained_walk_is_observed_with_jump_reported(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[2200.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 2000.0, 0.0, 0.0, target=[2200.0, 0.0, 0.0]))),
            (0.50, snap(npc(10, 1, 2050.0, 0.0, 0.0, target=[2200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 1, 2100.0, 0.0, 0.0, target=[2200.0, 0.0, 0.0]))),
            (1.00, snap(npc(10, 1, 2150.0, 0.0, 0.0, target=[2200.0, 0.0, 0.0]))),
            (1.25, snap(npc(10, 1, 2200.0, 0.0, 0.0, target=[2200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_OBSERVED)
        self.assertEqual(len(res["evidence"]["load_jumps"]), 1)
        self.assertIn("load jump", res["reason"])

    def test_native_failure_on_tracked_active_path(self) -> None:
        for has_path_at_fail in (False, True):
            samples = [
                (0.00, snap(npc(12, 3, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
                (0.25, snap(npc(12, 3, 30.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
                (0.50, snap(npc(12, 3, 30.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], has_path=has_path_at_fail, failed=True))),
            ]
            res = bw.classify(samples)
            self.assert_valid_result(res, bw.STATUS_FAILED)
            self.assertEqual(res["evidence"]["failures"][0]["kind"], "native_failed")

    def test_stalled_active_path_from_native_stuck_seconds(self) -> None:
        samples = [
            (0.00, snap(npc(12, 4, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=1.0))),
            (0.25, snap(npc(12, 4, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=5.0))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_FAILED)
        self.assertEqual(res["evidence"]["failures"][0]["kind"], "native_stalled")

    def test_stale_failed_or_stuck_ignored_without_tracked_active_path(self) -> None:
        cases = [
            # Idle actor with stale stuck_seconds
            [
                (0.00, snap(npc(12, 5, 0.0, 0.0, 0.0, has_path=False, stuck_seconds=10.0))),
                (0.25, snap(npc(12, 5, 0.0, 0.0, 0.0, has_path=False, stuck_seconds=10.0))),
            ],
            # Idle actor with stale failed flag
            [
                (0.00, snap(npc(12, 6, 0.0, 0.0, 0.0, has_path=False, failed=True))),
                (0.25, snap(npc(12, 6, 0.0, 0.0, 0.0, has_path=False, failed=True))),
            ],
            # Stale failed flag already set on first sample before any tracked active path
            [
                (0.00, snap(npc(12, 7, 0.0, 0.0, 0.0, has_path=True, failed=True))),
                (0.25, snap(npc(12, 7, 0.0, 0.0, 0.0, has_path=False, failed=True))),
            ],
            # Path dropped to idle first, then failed flag later while idle
            [
                (0.00, snap(npc(12, 8, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], has_path=True))),
                (0.25, snap(npc(12, 8, 10.0, 0.0, 0.0, has_path=False))),
                (0.50, snap(npc(12, 8, 10.0, 0.0, 0.0, has_path=False, failed=True))),
            ],
            # Single-sample stale stuck_seconds that immediately drops to idle
            [
                (0.00, snap(npc(12, 9, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], has_path=True, stuck_seconds=9.0))),
                (0.25, snap(npc(12, 9, 0.0, 0.0, 0.0, has_path=False, stuck_seconds=9.0))),
            ],
        ]
        for samples in cases:
            res = bw.classify(samples)
            self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
            self.assertEqual(res["evidence"]["failures"], [])

    def test_failure_takes_precedence_over_other_actor_arrival(self) -> None:
        samples = [
            (0.00, snap(npc(1, 1, 0.0, 0.0, 0.0, target=[120.0, 0.0, 0.0]), npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc(1, 1, 40.0, 0.0, 0.0, target=[120.0, 0.0, 0.0]), npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=5.5))),
            (0.50, snap(npc(1, 1, 80.0, 0.0, 0.0, target=[120.0, 0.0, 0.0]), npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=5.75))),
            (0.75, snap(npc(1, 1, 120.0, 0.0, 0.0, target=[120.0, 0.0, 0.0], arrived=True), npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=6.0))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_FAILED)
        self.assertEqual(len(res["evidence"]["observed_walks"]), 1)
        self.assertEqual(len(res["evidence"]["failures"]), 1)

    def test_changed_goal_resets_progress_and_is_reported(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 50.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.50, snap(npc(10, 1, 100.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 1, 110.0, 0.0, 0.0, target=[120.0, 0.0, 0.0]))),
            (1.00, snap(npc(10, 1, 120.0, 0.0, 0.0, target=[120.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
        self.assertEqual(len(res["evidence"]["goal_changes"]), 1)
        self.assertIn("goal change", res["reason"])

    def test_observation_gaps_do_not_fake_progress(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (2.50, snap(npc(10, 1, 190.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (2.75, snap(npc(10, 1, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
        self.assertEqual(len(res["evidence"]["observation_gaps"]), 1)
        self.assertEqual(res["evidence"]["observation_gaps"][0]["kind"], "sample_gap")
        self.assertIn("observation gap", res["reason"])

    def test_actor_missing_gap_reported_honestly(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap()),
            (0.50, snap(npc(10, 1, 190.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 1, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
        self.assertEqual(res["evidence"]["observation_gaps"][0]["kind"], "actor_missing")

    def test_mixed_valid_and_missing_walk_actors_skips_missing_as_gap(self) -> None:
        samples = [
            (0.00, snap(npc_no_walk(99, 1, 5.0, 0.0, 5.0), npc(10, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc_no_walk(99, 1, 5.0, 0.0, 5.0), npc(10, 2, 50.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.50, snap(npc_no_walk(99, 1, 5.0, 0.0, 5.0), npc(10, 2, 100.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc_no_walk(99, 1, 5.0, 0.0, 5.0), npc(10, 2, 150.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (1.00, snap(npc_no_walk(99, 1, 5.0, 0.0, 5.0), npc(10, 2, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_OBSERVED)
        self.assertEqual(res["evidence"]["actors_seen"], 2)
        self.assertEqual(res["evidence"]["actors_with_walk"], 1)
        self.assertEqual(len(res["evidence"]["observation_gaps"]), 1)
        self.assertEqual(res["evidence"]["observation_gaps"][0]["kind"], "walk_missing")
        self.assertEqual(res["evidence"]["observation_gaps"][0]["actor"], [99, 1])

        # Temporary missing walk mid-episode also acts as a gap and does not fake progress.
        mid_gap = [
            (0.00, snap(npc(10, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc_no_walk(10, 2, 90.0, 0.0, 0.0))),
            (0.50, snap(npc(10, 2, 190.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 2, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res_mid = bw.classify(mid_gap)
        self.assert_valid_result(res_mid, bw.STATUS_NOT_REACHABLE)
        self.assertEqual([g["kind"] for g in res_mid["evidence"]["observation_gaps"]], ["walk_missing"])

    def test_no_npcs_distinguished_from_missing_walk_telemetry(self) -> None:
        no_npcs = [(0.00, snap()), (0.25, snap())]
        res_empty = bw.classify(no_npcs)
        self.assert_valid_result(res_empty, bw.STATUS_NOT_REACHABLE)
        self.assertEqual(res_empty["evidence"]["actors_seen"], 0)
        self.assertIn("no NPCs", res_empty["reason"])

        none_with_walk = [
            (0.00, snap(npc_no_walk(1, 1, 0.0, 0.0, 0.0), npc_no_walk(2, 2, 10.0, 0.0, 0.0))),
            (0.25, snap(npc_no_walk(1, 1, 0.0, 0.0, 0.0), npc_no_walk(2, 2, 10.0, 0.0, 0.0))),
        ]
        res_missing = bw.classify(none_with_walk)
        self.assert_valid_result(res_missing, bw.STATUS_TOOL_FAULT)
        self.assertEqual(res_missing["evidence"]["actors_seen"], 2)
        self.assertEqual(res_missing["evidence"]["actors_with_walk"], 0)
        self.assertIn("missing native walk telemetry", res_missing["reason"])

    def test_vertical_only_and_oscillation_not_observed(self) -> None:
        vertical = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[0.0, 200.0, 0.0]))),
            (0.25, snap(npc(10, 1, 0.0, 60.0, 0.0, target=[0.0, 200.0, 0.0]))),
            (0.50, snap(npc(10, 1, 0.0, 120.0, 0.0, target=[0.0, 200.0, 0.0]))),
            (0.75, snap(npc(10, 1, 0.0, 200.0, 0.0, target=[0.0, 200.0, 0.0], arrived=True))),
        ]
        self.assert_valid_result(bw.classify(vertical), bw.STATUS_NOT_REACHABLE)

        osc = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 20.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.50, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 1, 20.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (1.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (1.25, snap(npc(10, 1, 20.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        self.assert_valid_result(bw.classify(osc), bw.STATUS_NOT_REACHABLE)

    def test_different_actor_id_does_not_share_episode(self) -> None:
        samples = [
            (0.00, snap(npc(10, 1, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.25, snap(npc(10, 1, 80.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.50, snap(npc(10, 1, 160.0, 0.0, 0.0, target=[200.0, 0.0, 0.0]))),
            (0.75, snap(npc(10, 2, 200.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], arrived=True))),
        ]
        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)

    def test_tool_faults_on_malformed_walk_bad_types_and_non_monotonic(self) -> None:
        malformed_cases = [
            [(0.0, snap(npc(1, 1, 0, 0, 0), {"chara": 2, "actor_id": 2, "x": 0, "y": 0, "z": 0, "walk": None}))],
            [(0.0, {"npcs": [{"chara": 1, "actor_id": 1, "x": 0, "y": 0, "z": 0, "walk": {}}]})],
            [(0.0, {"npcs": [{"chara": 1, "actor_id": 1, "x": 0, "y": 0, "z": 0,
                              "walk": {"target": [0, 0], "arrived": False, "failed": False, "stuck_seconds": 0.0, "has_path": True}}]})],
            [(0.0, {"npcs": [{"chara": 1, "actor_id": 1, "x": 0, "y": 0, "z": 0,
                              "walk": {"target": [0, 0, 0], "arrived": 1, "failed": False, "stuck_seconds": 0.0, "has_path": True}}]})],
            [(0.0, {"npcs": [{"chara": 1, "actor_id": 1, "x": 0, "y": 0, "z": 0,
                              "walk": {"target": [0, 0, 0], "arrived": False, "failed": False, "stuck_seconds": -0.5, "has_path": True}}]})],
            [(1.0, snap()), (0.5, snap())],
            [(0.0, snap(npc(1, 1, 0, 0, 0), npc(1, 1, 10, 0, 0)))],
        ]
        for samples in malformed_cases:
            self.assert_valid_result(bw.classify(samples), bw.STATUS_TOOL_FAULT)

    def test_evidence_growth_bounded_for_45s_x_50_actors(self) -> None:
        samples = []
        for i in range(181):  # 0.00s .. 45.00s at 0.25s
            t = i * 0.25
            entries: list[dict[str, Any]] = []
            for a in range(50):
                if a < 10:
                    entries.append(npc_no_walk(a, a, 0.0, 0.0, 0.0))
                elif a < 25:
                    # Changing goal every sample + occasional jump
                    x = float((i % 2) * 1000) if a < 15 else float(i)
                    entries.append(npc(a, a, x, 0.0, 0.0, target=[float(500 + i * 10), 0.0, 0.0]))
                elif a < 35:
                    # Alternates active and idle (dropped paths)
                    entries.append(npc(a, a, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], has_path=(i % 2 == 0)))
                else:
                    # Stays active at end (15 active paths) or hits short arrivals
                    entries.append(npc(a, a, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], has_path=True, arrived=(a < 40 and i % 3 == 2)))
            samples.append((t, snap(*entries)))

        res = bw.classify(samples)
        self.assert_valid_result(res, bw.STATUS_NOT_REACHABLE)
        ev = res["evidence"]
        self.assertEqual(ev["samples"], 181)
        self.assertEqual(ev["actors_seen"], 50)
        self.assertEqual(ev["actors_with_walk"], 40)
        for key in (
            "observed_walks",
            "failures",
            "active_paths_at_end",
            "incomplete_arrivals",
            "dropped_paths",
            "goal_changes",
            "load_jumps",
            "observation_gaps",
            "invalid_targets",
        ):
            self.assertLessEqual(len(ev[key]), bw.MAX_EVIDENCE_ITEMS, key)
        self.assertGreater(ev["counts"]["goal_changes"], bw.MAX_EVIDENCE_ITEMS)
        self.assertGreater(ev["counts"]["load_jumps"], bw.MAX_EVIDENCE_ITEMS)
        self.assertGreater(ev["counts"]["dropped_paths"], bw.MAX_EVIDENCE_ITEMS)
        self.assertLess(len(json.dumps(res)), 65536)


class ObserveTests(unittest.TestCase):
    def test_observe_requests_walk_true_exact_kwargs_and_continues_full_window_after_arrival(self) -> None:
        now = [100.0]
        sleeps: list[float] = []
        responses = [
            snap(npc(7, 1, 0.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc(7, 1, 40.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc(7, 1, 80.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc(7, 1, 120.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc(7, 1, 160.0, 0.0, 0.0, target=[160.0, 0.0, 0.0], arrived=True)),
        ]
        calls: list[tuple[str, dict[str, Any]]] = []

        class FakeServer:
            def alive(self) -> bool:
                return True

            def call(self, method: str, **kwargs: Any) -> dict[str, Any]:
                calls.append((method, dict(kwargs)))
                return responses[min(len(calls) - 1, len(responses) - 1)]

        def fake_sleep(dt: float) -> None:
            sleeps.append(round(dt, 4))
            now[0] += dt

        res = bw.observe(FakeServer(), seconds=2.0, clock=lambda: now[0], sleep=fake_sleep)
        self.assertEqual(res["status"], bw.STATUS_OBSERVED)
        self.assertEqual(calls, [("npcs", {"walk": True})] * 9)
        self.assertEqual(sleeps, [0.25] * 8)
        self.assertEqual(res["evidence"]["window_s"], 2.0)
        self.assertEqual(len(res["evidence"]["observed_walks"]), 1)

    def test_observe_continues_after_arrival_and_exits_early_when_second_actor_stalls(self) -> None:
        now = [50.0]
        sleeps: list[float] = []
        responses = [
            snap(
                npc(1, 1, 0.0, 0.0, 0.0, target=[160.0, 0.0, 0.0]),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=0.0),
            ),
            snap(
                npc(1, 1, 40.0, 0.0, 0.0, target=[160.0, 0.0, 0.0]),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=0.25),
            ),
            snap(
                npc(1, 1, 80.0, 0.0, 0.0, target=[160.0, 0.0, 0.0]),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=0.5),
            ),
            snap(
                npc(1, 1, 120.0, 0.0, 0.0, target=[160.0, 0.0, 0.0]),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=0.75),
            ),
            # Actor 1 arrives at t=1.00s; actor 2 is still active and not stalled yet.
            snap(
                npc(1, 1, 160.0, 0.0, 0.0, target=[160.0, 0.0, 0.0], arrived=True, has_path=False),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=1.0),
            ),
            # Observer keeps running past arrival; actor 2 still below stall threshold at t=1.25s.
            snap(
                npc(1, 1, 160.0, 0.0, 0.0, target=[160.0, 0.0, 0.0], arrived=True, has_path=False),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=3.5),
            ),
            # Actor 2 stalls at t=1.50s -> observer exits early with STATUS_FAILED.
            snap(
                npc(1, 1, 160.0, 0.0, 0.0, target=[160.0, 0.0, 0.0], arrived=True, has_path=False),
                npc(2, 2, 0.0, 0.0, 0.0, target=[200.0, 0.0, 0.0], stuck_seconds=5.25),
            ),
        ]
        calls: list[tuple[str, dict[str, Any]]] = []

        class FakeServer:
            def alive(self) -> bool:
                return True

            def call(self, method: str, **kwargs: Any) -> dict[str, Any]:
                calls.append((method, dict(kwargs)))
                return responses[min(len(calls) - 1, len(responses) - 1)]

        def fake_sleep(dt: float) -> None:
            sleeps.append(round(dt, 4))
            now[0] += dt

        res = bw.observe(FakeServer(), seconds=45.0, clock=lambda: now[0], sleep=fake_sleep)
        self.assertEqual(res["status"], bw.STATUS_FAILED)
        self.assertEqual(calls, [("npcs", {"walk": True})] * 7)
        self.assertEqual(sleeps, [0.25] * 6)
        self.assertEqual(res["evidence"]["window_s"], 1.5)
        self.assertEqual(len(res["evidence"]["observed_walks"]), 1)
        self.assertEqual(res["evidence"]["observed_walks"][0]["actor"], [1, 1])
        self.assertEqual(len(res["evidence"]["failures"]), 1)
        self.assertEqual(res["evidence"]["failures"][0]["kind"], "native_stalled")
        self.assertEqual(res["evidence"]["failures"][0]["actor"], [2, 2])

    def test_observe_reports_tool_fault_on_bridge_error_or_server_exit(self) -> None:
        class DeadServer:
            def alive(self) -> bool:
                return False

            def call(self, method: str, **kwargs: Any) -> dict[str, Any]:
                raise AssertionError("should not call when dead")

        res_dead = bw.observe(DeadServer(), seconds=5.0, clock=lambda: 0.0, sleep=lambda _: None)
        self.assertEqual(res_dead["status"], bw.STATUS_TOOL_FAULT)

        class BrokenServer:
            def alive(self) -> bool:
                return True

            def call(self, method: str, **kwargs: Any) -> dict[str, Any]:
                self.last = (method, dict(kwargs))
                raise RuntimeError("bridge disconnected")

        srv = BrokenServer()
        res_err = bw.observe(srv, seconds=5.0, clock=lambda: 0.0, sleep=lambda _: None)
        self.assertEqual(res_err["status"], bw.STATUS_TOOL_FAULT)
        self.assertEqual(srv.last, ("npcs", {"walk": True}))
        self.assertIn("bridge disconnected", res_err["reason"])

    def test_observe_mixed_empty_missing_and_malformed_walk(self) -> None:
        def run_with(responses: list[dict[str, Any]], seconds: float = 0.5) -> tuple[dict[str, Any], list[tuple[str, dict[str, Any]]]]:
            now = [0.0]
            calls: list[tuple[str, dict[str, Any]]] = []

            class FakeServer:
                def alive(self) -> bool:
                    return True

                def call(self, method: str, **kwargs: Any) -> dict[str, Any]:
                    calls.append((method, dict(kwargs)))
                    return responses[min(len(calls) - 1, len(responses) - 1)]

            def fake_sleep(dt: float) -> None:
                now[0] += dt

            return bw.observe(FakeServer(), seconds=seconds, clock=lambda: now[0], sleep=fake_sleep), calls

        res_empty, calls_empty = run_with([snap()])
        self.assertEqual(res_empty["status"], bw.STATUS_NOT_REACHABLE)
        self.assertIn("no NPCs", res_empty["reason"])
        self.assertTrue(calls_empty and all(c == ("npcs", {"walk": True}) for c in calls_empty))

        res_missing, calls_missing = run_with([snap(npc_no_walk(1, 1, 0.0, 0.0, 0.0))])
        self.assertEqual(res_missing["status"], bw.STATUS_TOOL_FAULT)
        self.assertIn("missing native walk telemetry", res_missing["reason"])
        self.assertTrue(calls_missing and all(c == ("npcs", {"walk": True}) for c in calls_missing))

        res_bad, calls_bad = run_with([snap({"chara": 1, "actor_id": 1, "x": 0.0, "y": 0.0, "z": 0.0, "walk": None})])
        self.assertEqual(res_bad["status"], bw.STATUS_TOOL_FAULT)
        self.assertEqual(calls_bad, [("npcs", {"walk": True})])

        mixed = [
            snap(npc_no_walk(99, 1, 0.0, 0.0, 0.0), npc(7, 2, 0.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc_no_walk(99, 1, 0.0, 0.0, 0.0), npc(7, 2, 40.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc_no_walk(99, 1, 0.0, 0.0, 0.0), npc(7, 2, 80.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc_no_walk(99, 1, 0.0, 0.0, 0.0), npc(7, 2, 120.0, 0.0, 0.0, target=[160.0, 0.0, 0.0])),
            snap(npc_no_walk(99, 1, 0.0, 0.0, 0.0), npc(7, 2, 160.0, 0.0, 0.0, target=[160.0, 0.0, 0.0], arrived=True)),
        ]
        res_mixed, calls_mixed = run_with(mixed, seconds=2.0)
        self.assertEqual(res_mixed["status"], bw.STATUS_OBSERVED)
        self.assertEqual(calls_mixed, [("npcs", {"walk": True})] * 9)
        self.assertEqual(res_mixed["evidence"]["observation_gaps"][0]["kind"], "walk_missing")


if __name__ == "__main__":
    unittest.main()
