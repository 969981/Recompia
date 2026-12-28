# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for scenarios/meal_move.py quest observation helpers."""
from __future__ import annotations

import os
import sys
import unittest

_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, _HERE)
sys.path.insert(0, os.path.join(_HERE, "scenarios"))
import meal_move as mm  # noqa: E402


def _leaf(*, kind=mm.LEARNED_MOVE_KIND, invert=0, args=None, value=0, ms=100):
    return {
        "kind": kind,
        "invert": invert,
        "args": [mm.MOVE] if args is None else args,
        "value": value,
        "ms": ms,
    }


def _step(record, condition, *, phase="wait", runs=0):
    return {"record": record, "phase": phase, "runs": runs, "condition": condition}


class MealObservationTests(unittest.TestCase):
    def test_pending_finds_matching_nested_zero_leaf(self) -> None:
        why = {
            "steps": [
                _step(
                    42,
                    {
                        "op": "and",
                        "children": [
                            _leaf(kind=9999, value=0, ms=90),
                            _leaf(value=0, ms=120),
                        ],
                    },
                    phase="active",
                    runs=1,
                )
            ]
        }
        got = mm._find_pending_move_test(why)
        self.assertEqual(
            got,
            {
                "source": "steps",
                "record": 42,
                "phase": "active",
                "runs": 1,
                "value": 0,
                "ms": 120,
            },
        )

    def test_pending_rejects_inverted_wrong_move_and_invalid_readings(self) -> None:
        cases = [
            None,
            [],
            {},
            {"ran_steps": [_step(42, _leaf(value=0, ms=100))]},
            {"steps": [_step(42, _leaf(invert=1, value=0, ms=100))]},
            {"steps": [_step(42, _leaf(args=[mm.MOVE + 1], value=0, ms=100))]},
            {"steps": [_step(42, _leaf(kind=mm.LEARNED_MOVE_KIND + 1, value=0, ms=100))]},
            {"steps": [_step(42, _leaf(value=1, ms=100))]},
            {"steps": [_step(42, _leaf(value=False, ms=100))]},
            {"steps": [_step(42, _leaf(value=0, ms=True))]},
            {"steps": [_step(42, {"kind": mm.LEARNED_MOVE_KIND, "invert": 0, "args": [mm.MOVE], "value": 0})]},
            {"steps": [_step(True, _leaf(value=0, ms=100))]},
        ]
        for why in cases:
            with self.subTest(why=why):
                self.assertIsNone(mm._find_pending_move_test(why))

    def test_learned_accepts_fresh_positive_leaf_in_steps_and_ran_steps(self) -> None:
        initial = {"record": 42, "value": 0, "ms": 120}

        in_steps = {
            "steps": [
                _step(42, {"op": "and", "children": [_leaf(value=1, ms=121)]}, phase="active", runs=2)
            ]
        }
        self.assertEqual(
            mm._find_learned_observation(in_steps, initial),
            {
                "source": "steps",
                "record": 42,
                "phase": "active",
                "runs": 2,
                "value": 1,
                "ms": 121,
            },
        )

        in_ran = {
            "steps": [],
            "ran_steps": [
                _step(42, _leaf(value=1, ms=250), phase="done", runs=1)
            ],
        }
        self.assertEqual(
            mm._find_learned_observation(in_ran, initial),
            {
                "source": "ran_steps",
                "record": 42,
                "phase": "done",
                "runs": 1,
                "value": 1,
                "ms": 250,
            },
        )

    def test_learned_rejects_inverted_wrong_record_wrong_move_stale_and_missing(self) -> None:
        initial = {"record": 42, "value": 0, "ms": 120}
        cases = [
            None,
            [],
            {},
            {"steps": [_step(42, _leaf(invert=1, value=1, ms=200))]},
            {"ran_steps": [_step(42, _leaf(invert=1, value=1, ms=200))]},
            {"steps": [_step(99, _leaf(value=1, ms=200))]},
            {"ran_steps": [_step(99, _leaf(value=1, ms=200))]},
            {"steps": [_step(42, _leaf(args=[mm.MOVE + 1], value=1, ms=200))]},
            {"steps": [_step(42, _leaf(kind=mm.LEARNED_MOVE_KIND + 1, value=1, ms=200))]},
            {"steps": [_step(42, _leaf(value=1, ms=120))]},
            {"steps": [_step(42, _leaf(value=1, ms=119))]},
            {"ran_steps": [_step(42, _leaf(value=1, ms=120))]},
            {"steps": [_step(42, _leaf(value=0, ms=200))]},
            {"steps": [_step(42, _leaf(value=True, ms=200))]},
            {"steps": [_step(42, _leaf(value=1, ms=True))]},
            {"steps": [_step(42, {"kind": mm.LEARNED_MOVE_KIND, "invert": 0, "args": [mm.MOVE], "value": 1})]},
            {"steps": [_step(42, None)]},
        ]
        for why in cases:
            with self.subTest(why=why):
                self.assertIsNone(mm._find_learned_observation(why, initial))


if __name__ == "__main__":
    unittest.main()
