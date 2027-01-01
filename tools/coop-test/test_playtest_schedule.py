#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for playtest_schedule: python -B -m unittest tools/coop-test/test_playtest_schedule.py"""
from __future__ import annotations

import copy
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from playtest_schedule import (  # noqa: E402
    KNOWN_KINDS,
    RESERVED_CASE_FIELDS,
    validate_case,
    validate_cases,
    validate_players,
    waves,
)


class WavesSchedulingTests(unittest.TestCase):
    def test_empty_cases(self) -> None:
        self.assertEqual(waves([], 1), [])
        self.assertEqual(waves([], 3), [])
        self.assertEqual(waves((), 4, allow_four=True), [])

    def test_world_and_movement_parallel_in_same_area_with_disjoint_resources(self) -> None:
        c1 = {"name": "clock", "kind": "world", "area": 0, "resources": ["clock"]}
        c2 = {"name": "npc-walk", "kind": "movement", "area": 0, "resources": ["npc:1"]}
        c3 = {"name": "pos-check", "kind": "world", "area": 0}
        result = waves([c1, c2, c3], 3)
        self.assertEqual(len(result), 1)
        self.assertEqual(result[0], [c1, c2, c3])
        # Original dict identity preserved (assigned to bots by index).
        self.assertIs(result[0][0], c1)
        self.assertIs(result[0][1], c2)
        self.assertIs(result[0][2], c3)

    def test_respects_player_count_and_preserves_order(self) -> None:
        cases = [
            {"name": f"w{i}", "kind": "world" if i % 2 == 0 else "movement", "area": 1}
            for i in range(5)
        ]
        snapshot = copy.deepcopy(cases)

        w1 = waves(cases, 1)
        self.assertEqual([len(w) for w in w1], [1, 1, 1, 1, 1])

        w2 = waves(cases, 2)
        self.assertEqual([len(w) for w in w2], [2, 2, 1])

        w3 = waves(cases, 3)
        self.assertEqual([len(w) for w in w3], [3, 2])

        w4 = waves(cases, 4, allow_four=True)
        self.assertEqual([len(w) for w in w4], [4, 1])

        # Flattened order and original dicts unchanged.
        for scheduled in (w1, w2, w3, w4):
            flat = [c for w in scheduled for c in w]
            self.assertEqual(len(flat), len(cases))
            for got, orig in zip(flat, cases):
                self.assertIs(got, orig)
        self.assertEqual(cases, snapshot)

    def test_never_mixes_areas(self) -> None:
        c1 = {"name": "a0-clock", "kind": "world", "area": 0}
        c2 = {"name": "a2-npc", "kind": "movement", "area": 2}
        c3 = {"name": "a2-pos", "kind": "world", "area": 2}
        c4 = {"name": "a0-npc", "kind": "movement", "area": 0}
        result = waves([c1, c2, c3, c4], 3)
        self.assertEqual(result, [[c1], [c2, c3], [c4]])

    def test_never_overlaps_same_resource_and_keeps_order(self) -> None:
        c1 = {"name": "npc-a", "kind": "movement", "area": 0, "resources": ["npc:1", "zone:north"]}
        c2 = {"name": "npc-b", "kind": "movement", "area": 0, "resources": ["npc:1"]}
        c3 = {"name": "clock", "kind": "world", "area": 0, "resources": ["clock"]}
        # c2 conflicts with c1 on "npc:1", so c2 starts wave 2; c3 does not jump ahead of c2.
        result = waves([c1, c2, c3], 3)
        self.assertEqual(result, [[c1], [c2, c3]])

    def test_quest_always_runs_alone(self) -> None:
        c1 = {"name": "clock", "kind": "world", "area": 2}
        q = {"name": "box-214", "kind": "quest", "area": 2, "quest": 214}
        c2 = {"name": "npc", "kind": "movement", "area": 2}
        result = waves([c1, q, c2], 3)
        self.assertEqual(result, [[c1], [q], [c2]])

    def test_unknown_kind_always_runs_alone(self) -> None:
        c1 = {"name": "clock", "kind": "world", "area": 0}
        u = {"name": "mystery", "kind": "inventory", "area": 0}
        c2 = {"name": "npc", "kind": "movement", "area": 0}
        result = waves([c1, u, c2], 3)
        self.assertEqual(result, [[c1], [u], [c2]])

    def test_shared_world_change_always_runs_alone(self) -> None:
        c1 = {"name": "clock", "kind": "world", "area": 0}
        mut = {"name": "break-block", "kind": "world", "area": 0, "read_only": False}
        c2 = {"name": "npc", "kind": "movement", "area": 0}
        result = waves([c1, mut, c2], 3)
        self.assertEqual(result, [[c1], [mut], [c2]])

    def test_extra_metadata_and_generator_input(self) -> None:
        c1 = {"name": "clock", "kind": "world", "area": 0, "timeout": 10}
        c2 = {"name": "npc", "kind": "movement", "area": 0, "resources": (), "note": "ok"}
        result = waves((c for c in (c1, c2)), 2)
        self.assertEqual(result, [[c1, c2]])
        self.assertIs(result[0][0], c1)
        self.assertIs(result[0][1], c2)


class WavesValidationTests(unittest.TestCase):
    def test_player_bounds_and_four_player_opt_in(self) -> None:
        case = [{"name": "clock", "kind": "world", "area": 0}]
        for bad in (0, -1, 5, True, False, 2.0, "2", None):
            with self.assertRaises(ValueError, msg=f"players={bad!r}"):
                waves(case, bad)  # type: ignore[arg-type]
            with self.assertRaises(ValueError, msg=f"validate_players={bad!r}"):
                validate_players(bad)

        with self.assertRaises(ValueError):
            waves(case, 4)
        with self.assertRaises(ValueError):
            waves(case, 4, allow_four=False)
        with self.assertRaises(ValueError):
            waves(case, 2, allow_four="yes")  # type: ignore[arg-type]

        self.assertEqual(validate_players(3), 3)
        self.assertEqual(validate_players(4, allow_four=True), 4)
        self.assertEqual(waves(case, 4, allow_four=True), [case])

    def test_cases_container_validation(self) -> None:
        for bad in ("not-a-list", b"bytes", {"name": "x", "kind": "world", "area": 0}, 123, None):
            with self.assertRaises(ValueError, msg=f"cases={bad!r}"):
                waves(bad, 2)  # type: ignore[arg-type]
        with self.assertRaises(ValueError):
            validate_cases([], allow_empty=False)

    def test_case_field_validation(self) -> None:
        bad_cases = [
            "not-a-dict",
            {"kind": "world", "area": 0},  # missing name
            {"name": "   ", "kind": "world", "area": 0},  # blank name
            {"name": 1, "kind": "world", "area": 0},  # non-str name
            {"name": "a", "area": 0},  # missing kind
            {"name": "a", "kind": "", "area": 0},  # blank kind
            {"name": "a", "kind": "world"},  # missing area
            {"name": "a", "kind": "world", "area": -1},  # negative area
            {"name": "a", "kind": "world", "area": True},  # bool area
            {"name": "a", "kind": "world", "area": "0"},  # str area
            {"name": "q", "kind": "quest", "area": 2},  # quest missing id
            {"name": "q", "kind": "quest", "area": 2, "quest": -1},  # negative quest
            {"name": "q", "kind": "quest", "area": 2, "quest": False},  # bool quest
            {"name": "w", "kind": "world", "area": 0, "quest": 15},  # quest id on non-quest
            {"name": "w", "kind": "world", "area": 0, "resources": "clock"},  # str instead of list
            {"name": "w", "kind": "world", "area": 0, "resources": [""]},  # blank resource
            {"name": "w", "kind": "world", "area": 0, "resources": [123]},  # non-str resource
            {"name": "w", "kind": "world", "area": 0, "read_only": 0},  # non-bool read_only
            {"name": "w", "kind": "world", "area": 0, "read_only": "false"},  # str read_only
            {"name": "w", "kind": "world", "area": 0, "read_only": None},  # None read_only
        ]
        for bad in bad_cases:
            with self.assertRaises(ValueError, msg=f"bad case={bad!r}"):
                waves([bad], 2)  # type: ignore[list-item]

    def test_rejects_reserved_result_fields(self) -> None:
        self.assertEqual(RESERVED_CASE_FIELDS, frozenset({"status", "reason", "evidence", "player", "retry"}))
        for field, value in (
            ("status", "observed"),
            ("reason", "forged"),
            ("evidence", {"fake": True}),
            ("player", 1),
            ("retry", {"status": "observed"}),
        ):
            bad = {"name": "w", "kind": "world", "area": 0, field: value}
            with self.assertRaises(ValueError, msg=f"reserved field={field!r}"):
                validate_case(bad)
            with self.assertRaises(ValueError, msg=f"waves reserved field={field!r}"):
                waves([bad], 2)

    def test_validate_case_identity_copy_and_allowed_kinds(self) -> None:
        orig = {"name": "  world  ", "kind": "world", "area": 0, "read_only": False, "settle": 5}
        same = validate_case(orig, copy=False)
        self.assertIs(same, orig)
        self.assertEqual(orig["name"], "  world  ")

        copied = validate_case(orig, allowed_kinds=KNOWN_KINDS, copy=True)
        self.assertIsNot(copied, orig)
        self.assertEqual(
            copied,
            {"name": "world", "kind": "world", "area": 0, "resources": [], "read_only": False, "settle": 5},
        )

        with self.assertRaises(ValueError):
            validate_case({"name": "u", "kind": "inventory", "area": 0}, allowed_kinds=KNOWN_KINDS)


if __name__ == "__main__":
    unittest.main()
