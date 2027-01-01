#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for Companion bag cursor navigation, meal_move.eat, and later_batch doll selection:
  python -B -m unittest tools/coop-test/test_bag_cursor.py"""
from __future__ import annotations

import os
import sys
import types
import unittest

_HERE = os.path.dirname(os.path.abspath(__file__))
for _p in (_HERE, os.path.join(_HERE, "scenarios"), os.path.join(_HERE, "..", "world-diff")):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import companion  # noqa: E402
from companion import Companion, Failure  # noqa: E402
from quests import port  # noqa: E402
from quests.errors import ActError, SetupError  # noqa: E402
import common  # noqa: E402
import later_batch  # noqa: E402
import meal_move  # noqa: E402

_UNSET = object()


class FakeClock:
    def __init__(self) -> None:
        self.now = 1000.0

    def time(self) -> float:
        self.now += 0.02
        return self.now

    def sleep(self, seconds: float) -> None:
        self.now += seconds


class FakeBagCompanion(Companion):
    """Real Companion subclass backed by an in-memory bag screen model (no game process or sockets)."""

    def __init__(
        self,
        *,
        slots: list[dict] | None = None,
        page_sizes: tuple[int, ...] = (30, 30, 30, 30),
        has_handy: bool = True,
        grid_first: int = 0,
        start_page: int = 0,
        start_index: int = 0,
        stale_selected_slot: int = 0,
        screen: str = "bag",
        wrap_pages: bool = False,
        slide_polls: int = 0,
    ) -> None:
        self.home = ""
        self.state_path = ""
        self.state = {}
        self.proc = None
        self.b = None
        self.slots = [dict(s) for s in (slots or [])]
        self.page_sizes = page_sizes
        self.has_handy = has_handy
        self.grid_first = grid_first
        self.page = start_page
        self.index = start_index
        self.selected_slot = stale_selected_slot
        self.screen_kind = screen
        self.wrap_pages = wrap_pages
        self.slide_polls = slide_polls
        self.pending_slide = 0
        self.browsing = True
        self.input_off = False
        self.include_bag_cursor = True
        self.bag_cursor_override: dict | None = None
        self.readable = True
        self.bag_override: dict | None = None
        self.status_fields: dict = {
            "member": 1, "stage_up": True, "placed": True, "area": 1, "mode": 0, "hand": 0,
            "item_out": False, "item_out_slot": None, "item_out_id": None, "item_out_count": None,
        }
        self.target_fields: dict = {
            "talk_ready": 0, "pickup": 0, "carry": 0, "target_actor_id": 0,
            "object": 0, "drop": 0, "pop_slot": 0, "swing_valid": False,
            "swing_pos": [0.0, 0.0, 0.0], "terminal": {"have_ray": True, "prompt_target": 0, "prompt_label": ""},
        }
        self.presses: list[tuple[str, str]] = []  # (screen_before_press, button)
        self.on_press = None
        self.on_ui_screen = None
        self.close_bag_on_a = True
        self.bag_a_next_screen = "none"
        self.update_selected_on_bag_a = True
        self.bag_a_selected_override: int | None = None
        self.update_item_out_on_bag_a = True
        self.bag_a_item_out_override: object = _UNSET
        self.bag_a_item_out_slot_override: object = _UNSET
        self.bag_a_item_out_id_override: object = _UNSET
        self.bag_a_item_out_count_override: object = _UNSET
        self.online_slots: list[dict] | None = None  # when set, models live online bag separately from offline self.slots
        self.bag_a_hand_override: int | None = None
        self.on_world_a = None
        self.log_text = ""

    def running(self) -> bool:
        return True

    def read_log(self) -> str:
        return self.log_text

    def _bounds(self) -> tuple[int, int, int, int]:
        size = self.page_sizes[self.page] if 0 <= self.page < len(self.page_sizes) else 0
        gf = self.grid_first
        gl = gf + size - 1 if size > 0 else -1
        if self.has_handy and gl >= 0:
            hf = gl + 1
            hl = hf + 9
        else:
            hf, hl = -1, -1
        return gf, gl, hf, hl

    def _slot_at_cursor(self) -> int | None:
        gf, gl, hf, hl = self._bounds()
        if gf >= 0 and gf <= self.index <= gl:
            return self.page * 30 + (self.index - gf)
        if hf >= 0 and hf <= self.index <= hl:
            return 120 + (self.index - hf)
        return None

    def press(self, button: str, frames: int = companion.TAP, settle: float = 0.0) -> None:
        self.presses.append((self.screen_kind, button))
        if self.on_press:
            handled = self.on_press(self, button)
            if handled:
                return
        if self.screen_kind == "none":
            if button == "X":
                self.screen_kind = "bag"
            elif button == "A" and self.on_world_a:
                self.on_world_a(self)
            return
        if self.screen_kind != "bag":
            if button == "B":
                self.screen_kind = "none"
            return
        if button == "B":
            self.screen_kind = "none"
            return
        if button == "A":
            cur_slot = self._slot_at_cursor()
            if self.update_selected_on_bag_a:
                if self.bag_a_selected_override is not None:
                    self.selected_slot = self.bag_a_selected_override
                elif cur_slot is not None:
                    self.selected_slot = cur_slot
            if self.update_item_out_on_bag_a:
                live_bag = self.slots if self.online_slots is None else self.online_slots
                out_slot = self.selected_slot if self.bag_a_item_out_slot_override is _UNSET else self.bag_a_item_out_slot_override
                entry = next((s for s in live_bag if s.get("slot") == out_slot), None) if isinstance(out_slot, int) and not isinstance(out_slot, bool) else None
                live_count = entry.get("count", 0) if entry else 0
                live_id = entry.get("id", 0) if (entry and live_count > 0) else 0
                has_item = bool(entry and live_count > 0)
                self.status_fields["item_out"] = (
                    has_item if self.bag_a_item_out_override is _UNSET else self.bag_a_item_out_override
                )
                self.status_fields["item_out_slot"] = out_slot
                self.status_fields["item_out_id"] = (
                    (live_id if isinstance(out_slot, int) and not isinstance(out_slot, bool) else None)
                    if self.bag_a_item_out_id_override is _UNSET
                    else self.bag_a_item_out_id_override
                )
                self.status_fields["item_out_count"] = (
                    (live_count if isinstance(out_slot, int) and not isinstance(out_slot, bool) else None)
                    if self.bag_a_item_out_count_override is _UNSET
                    else self.bag_a_item_out_count_override
                )
            if self.bag_a_hand_override is not None:
                self.status_fields["hand"] = self.bag_a_hand_override
            if self.close_bag_on_a:
                self.screen_kind = self.bag_a_next_screen
            return
        if not self.browsing or self.input_off:
            return
        if button in ("L", "R"):
            # If cursor is in container panel above grid_first, L/R pages container, not bag
            if self.grid_first > 0 and self.index < self.grid_first:
                return
            delta = 1 if button == "R" else -1
            nxt = self.page + delta
            if self.wrap_pages and len(self.page_sizes) > 0:
                nxt %= len(self.page_sizes)
            if 0 <= nxt < len(self.page_sizes) and nxt != self.page:
                self.page = nxt
                self.pending_slide = self.slide_polls
                gf, gl, hf, hl = self._bounds()
                max_idx = hl if hl >= 0 else gl
                if max_idx >= 0 and self.index > max_idx:
                    self.index = gf
            return
        gf, gl, hf, hl = self._bounds()
        min_idx = 0
        max_idx = hl if hl >= 0 else gl
        if button == "RIGHT" and self.index + 1 <= max_idx and (self.index % 10) < 9:
            self.index += 1
        elif button == "LEFT" and self.index - 1 >= min_idx and (self.index % 10) > 0:
            self.index -= 1
        elif button == "DOWN" and self.index + 10 <= max_idx:
            self.index += 10
        elif button == "UP" and self.index - 10 >= min_idx:
            self.index -= 10

    def status(self) -> dict:
        return dict(self.status_fields, screen=self.screen_kind)

    def call(self, method: str, **params) -> dict:
        if method == "ui.screen":
            if self.on_ui_screen:
                self.on_ui_screen(self)
            out: dict = {
                "kind": self.screen_kind,
                "menu_up": self.screen_kind != "none",
                "loading": False,
                "fade_out": False,
                "fade_busy": False,
                "input_locked": False,
            }
            if self.screen_kind == "bag" and self.include_bag_cursor:
                if self.bag_cursor_override is not None:
                    out["bag_cursor"] = dict(self.bag_cursor_override)
                else:
                    sliding = self.pending_slide > 0
                    if sliding:
                        self.pending_slide -= 1
                    gf, gl, hf, hl = self._bounds()
                    out["bag_cursor"] = {
                        "index": self.index,
                        "page": self.page,
                        "grid_first": gf,
                        "grid_last": gl,
                        "handy_first": hf,
                        "handy_last": hl,
                        "browsing": False if sliding else self.browsing,
                        "input_off": True if sliding else self.input_off,
                    }
            return out
        if method == "bag":
            if self.bag_override is not None:
                return dict(self.bag_override)
            return {
                "readable": self.readable,
                "selected_slot": self.selected_slot,
                "used": len(self.slots),
                "slots": [dict(s) for s in self.slots],
            }
        if method == "status":
            return dict(self.status_fields)
        if method == "target":
            return dict(self.target_fields)
        if method == "ability":
            return {"current": 1}
        raise AssertionError(f"unexpected bridge call: {method}({params})")


class FakeServer:
    def __init__(self, player: FakeBagCompanion, give_slot: int = 35, *, consume_after_polls: int = 0) -> None:
        self.player = player
        self.give_slot = give_slot
        self.consume_after_polls = consume_after_polls
        self.pending_consume: tuple[int, int] | None = None
        self.bag: dict[int, int] = {}
        self.log = ""
        self.calls: list[tuple[str, dict]] = []

    def alive(self) -> bool:
        return True

    def read_log(self) -> str:
        return self.log

    def console(self, cmd: str, answer: str = "", seconds: int = 10) -> list[str]:
        return [cmd]

    def trigger_consume(self, item: int) -> None:
        self.pending_consume = (item, self.consume_after_polls)

    def call(self, method: str, **params) -> dict:
        self.calls.append((method, params))
        if method == "bag.give":
            item, count = params["item"], params["count"]
            self.bag[item] = self.bag.get(item, 0) + count
            existing = next((s for s in self.player.slots if s["slot"] == self.give_slot), None)
            if existing and existing["id"] == item:
                existing["count"] += count
            else:
                self.player.slots.append({"slot": self.give_slot, "id": item, "count": count})
            return {"slot": self.give_slot, "item": item, "count": count}
        if method == "player":
            if self.pending_consume is not None:
                item, left = self.pending_consume
                if left <= 0:
                    self.bag[item] = max(0, self.bag.get(item, 0) - 1)
                    self.pending_consume = None
                else:
                    self.pending_consume = (item, left - 1)
            return {"slots": [{"item": i, "count": n} for i, n in self.bag.items() if n > 0]}
        if method == "tp":
            return {}
        raise AssertionError(f"unexpected server call: {method}({params})")


class ClockBase(unittest.TestCase):
    def setUp(self) -> None:
        self.clock = FakeClock()
        saved = (companion.time, common.time, meal_move.time, later_batch.time)
        companion.time = common.time = meal_move.time = later_batch.time = self.clock
        self.addCleanup(self._restore, saved)

    def _restore(self, saved) -> None:
        companion.time, common.time, meal_move.time, later_batch.time = saved


class BagCursorSelectionTests(ClockBase):
    def test_grid_selection_ignores_stale_hud_selected_slot(self) -> None:
        p = FakeBagCompanion(
            slots=[{"slot": 17, "id": 22, "count": 2}],
            start_page=0,
            start_index=0,
            stale_selected_slot=17,  # HUD already matches 17, but live bag cursor is at 0
        )
        res = p.select_bag_item(22)
        self.assertEqual((res["slot"], res["region"], res["page"], res["index"]), (17, "grid", 0, 17))
        self.assertEqual(res["page_steps"], 0)
        self.assertEqual(res["cursor_steps"], 8)
        self.assertEqual([b for _, b in p.presses], ["DOWN"] + ["RIGHT"] * 7)

    def test_multipage_r_and_l_with_slide_and_short_last_page(self) -> None:
        # 40-slot bag: page 0 has 30 slots (0..29), page 1 has 10 slots (0..9) + handy (10..19)
        p = FakeBagCompanion(
            slots=[{"slot": 35, "id": 22, "count": 2}],
            page_sizes=(30, 10),
            start_page=0,
            start_index=25,
            stale_selected_slot=120,
            slide_polls=2,
        )
        res = p.select_bag_item(22)
        self.assertEqual((res["slot"], res["region"], res["page"], res["index"]), (35, "grid", 1, 5))
        self.assertEqual(res["page_steps"], 1)
        self.assertEqual(p.presses[0], ("bag", "R"))
        self.assertEqual(p.index, 5)

        # Navigate back from page 2 to page 0 using L
        p2 = FakeBagCompanion(
            slots=[{"slot": 12, "id": 99, "count": 1}],
            page_sizes=(30, 30, 30),
            start_page=2,
            start_index=15,
        )
        res2 = p2.select_bag_item(99)
        self.assertEqual((res2["page"], res2["index"], res2["page_steps"]), (0, 12, 2))
        self.assertEqual([b for _, b in p2.presses[:2]], ["L", "L"])

    def test_handy_row_selection_without_paging_and_back_to_grid(self) -> None:
        p = FakeBagCompanion(
            slots=[{"slot": 124, "id": 22, "count": 2}, {"slot": 3, "id": 77, "count": 1}],
            page_sizes=(30, 30, 30),
            start_page=2,
            start_index=1,
            stale_selected_slot=0,
        )
        res = p.select_bag_item(22)
        self.assertEqual((res["slot"], res["region"], res["page"], res["index"]), (124, "handy", 2, 34))
        self.assertEqual(res["page_steps"], 0)
        self.assertNotIn("L", [b for _, b in p.presses])
        self.assertNotIn("R", [b for _, b in p.presses])

        # From handy row on page 2 to page 0 grid slot 3
        res2 = p.select_bag_item(77)
        self.assertEqual((res2["slot"], res2["region"], res2["page"], res2["index"]), (3, "grid", 0, 3))
        self.assertEqual(res2["page_steps"], 2)

    def test_container_offset_grid_first_and_leaving_box_before_paging(self) -> None:
        # Open standard storage box above bag: box 0..19, bag grid 20..49, handy 50..59
        p = FakeBagCompanion(
            slots=[{"slot": 33, "id": 22, "count": 1}, {"slot": 122, "id": 44, "count": 1}],
            page_sizes=(30, 30),
            grid_first=20,
            start_page=0,
            start_index=3,  # inside box panel
        )
        res = p.select_bag_item(22)
        self.assertEqual((res["page"], res["index"], res["page_steps"]), (1, 23, 1))
        self.assertEqual([b for _, b in p.presses[:3]], ["DOWN", "DOWN", "R"])

        res_h = p.select_bag_item(44)
        self.assertEqual((res_h["region"], res_h["index"]), ("handy", 52))

    def test_refuses_no_handy_row_and_out_of_range_slot(self) -> None:
        p = FakeBagCompanion(slots=[{"slot": 120, "id": 22, "count": 1}], has_handy=False)
        with self.assertRaisesRegex(Failure, "no handy row"):
            p.select_bag_item(22)

        # Short page 1 (10 slots) cannot show slot 45 (offset 15 > grid_last 9)
        p2 = FakeBagCompanion(slots=[{"slot": 45, "id": 22, "count": 1}], page_sizes=(30, 10), start_page=1)
        with self.assertRaisesRegex(Failure, "outside grid"):
            p2.select_bag_item(22)

    def test_refuses_missing_ambiguous_and_explicit_disambiguation(self) -> None:
        p = FakeBagCompanion(slots=[{"slot": 1, "id": 10, "count": 1}])
        with self.assertRaisesRegex(Failure, "missing from bag"):
            p.select_bag_item(22)

        p2 = FakeBagCompanion(slots=[{"slot": 2, "id": 22, "count": 1}, {"slot": 35, "id": 22, "count": 1}])
        with self.assertRaisesRegex(Failure, "ambiguous.*\\[2, 35\\]"):
            p2.select_bag_item(22)
        res = p2.select_bag_item(22, slot=35)
        self.assertEqual((res["slot"], res["page"], res["index"]), (35, 1, 5))

        with self.assertRaisesRegex(Failure, "does not hold item 22"):
            p2.select_bag_item(22, slot=10)

    def test_refuses_changed_item_mid_navigation(self) -> None:
        p = FakeBagCompanion(slots=[{"slot": 5, "id": 22, "count": 2}], start_index=0)

        def mutate_on_last_step(me: FakeBagCompanion, button: str) -> bool:
            if me.index == 4:
                me.slots = [{"slot": 5, "id": 99, "count": 2}]
            return False

        p.on_press = mutate_on_last_step
        with self.assertRaisesRegex(Failure, "changed in bag slot 5"):
            p.select_bag_item(22)

    def test_refuses_missing_or_invalid_bag_cursor_and_not_ready_and_closed(self) -> None:
        p = FakeBagCompanion(slots=[{"slot": 0, "id": 22, "count": 1}], screen="none")
        with self.assertRaisesRegex(Failure, "bag is not open"):
            p.select_bag_item(22)

        p2 = FakeBagCompanion(slots=[{"slot": 0, "id": 22, "count": 1}])
        p2.include_bag_cursor = False
        with self.assertRaisesRegex(Failure, "no bag_cursor"):
            p2.select_bag_item(22)

        p3 = FakeBagCompanion(slots=[{"slot": 0, "id": 22, "count": 1}])
        p3.bag_cursor_override = {
            "index": True, "page": 0, "grid_first": 0, "grid_last": 29,
            "handy_first": 30, "handy_last": 39, "browsing": True, "input_off": False,
        }
        with self.assertRaisesRegex(Failure, "missing/invalid fields \\['index'\\]"):
            p3.select_bag_item(22)

        p4 = FakeBagCompanion(slots=[{"slot": 0, "id": 22, "count": 1}])
        p4.bag_cursor_override = {
            "index": 0, "page": -1, "grid_first": 0, "grid_last": 29,
            "handy_first": 30, "handy_last": 39, "browsing": True, "input_off": False,
        }
        with self.assertRaisesRegex(Failure, "negative page"):
            p4.select_bag_item(22)

        p5 = FakeBagCompanion(slots=[{"slot": 0, "id": 22, "count": 1}])
        p5.browsing = False
        with self.assertRaisesRegex(Failure, "not ready"):
            p5.select_bag_item(22, ready_timeout=0.3)

        p6 = FakeBagCompanion(slots=[{"slot": 0, "id": 22, "count": 1}])
        p6.input_off = True
        with self.assertRaisesRegex(Failure, "not ready"):
            p6.select_bag_item(22, ready_timeout=0.3)

        p7 = FakeBagCompanion(slots=[{"slot": 5, "id": 22, "count": 1}], start_index=0)
        p7.on_press = lambda me, btn: setattr(me, "screen_kind", "talk") or True
        with self.assertRaisesRegex(Failure, "bag is not open.*talk"):
            p7.select_bag_item(22)

    def test_refuses_page_stall_page_wrap_cursor_stall_and_oscillation(self) -> None:
        # Single-page bag stalls when trying to reach page 1 (fails fast in 2 presses)
        p = FakeBagCompanion(slots=[{"slot": 31, "id": 22, "count": 1}], page_sizes=(30,), start_page=0)
        with self.assertRaisesRegex(Failure, "bag page stalled"):
            p.select_bag_item(22)
        self.assertEqual(len(p.presses), 2)

        # Two-page bag wraps 0 -> 1 -> 0 when trying to reach page 2
        p_wrap = FakeBagCompanion(slots=[{"slot": 61, "id": 22, "count": 1}], page_sizes=(30, 30), start_page=0, wrap_pages=True)
        with self.assertRaisesRegex(Failure, "bag page wrapped"):
            p_wrap.select_bag_item(22)
        self.assertEqual([b for _, b in p_wrap.presses], ["R", "R"])

        # Cursor stalls (index never moves)
        p_stall = FakeBagCompanion(slots=[{"slot": 5, "id": 22, "count": 1}], start_index=0)
        p_stall.on_press = lambda me, btn: True  # swallow press
        with self.assertRaisesRegex(Failure, "bag cursor stalled"):
            p_stall.select_bag_item(22)
        self.assertEqual(len(p_stall.presses), 2)

        # Oscillating cursor hits max_cursor_steps bound
        p_osc = FakeBagCompanion(slots=[{"slot": 5, "id": 22, "count": 1}], start_index=0)
        p_osc.on_press = lambda me, btn: setattr(me, "index", 1 if me.index == 0 else 0) or True
        with self.assertRaisesRegex(Failure, "did not reach index 5.*in 6 steps"):
            p_osc.select_bag_item(22, max_cursor_steps=6)
        self.assertEqual(len(p_osc.presses), 6)

        # Page drift during cursor movement
        p_drift = FakeBagCompanion(slots=[{"slot": 5, "id": 22, "count": 1}], page_sizes=(30, 30), start_index=0)
        p_drift.on_press = lambda me, btn: setattr(me, "page", 1) or True
        with self.assertRaisesRegex(Failure, "page drifted from 0 to 1"):
            p_drift.select_bag_item(22)

        # Unreadable selector 0 index (-1)
        p_neg = FakeBagCompanion(slots=[{"slot": 5, "id": 22, "count": 1}], start_index=-1)
        with self.assertRaisesRegex(Failure, "unreadable \\(-1\\)"):
            p_neg.select_bag_item(22)


class MealMoveTests(ClockBase):
    def _make_rig(self, give_slot: int = 35, *, consume: bool = True, consume_after_polls: int = 2):
        p = FakeBagCompanion(
            slots=[{"slot": 0, "id": 1, "count": 5}],
            page_sizes=(30, 30),
            start_page=0,
            start_index=0,
            stale_selected_slot=0,
            screen="none",
        )
        srv = FakeServer(p, give_slot=give_slot, consume_after_polls=consume_after_polls)
        if consume:
            p.on_world_a = lambda me: srv.trigger_consume(22)
        run = types.SimpleNamespace(server=srv, players=[p], items={})
        return run, p, srv

    def test_eat_happy_path_paged_and_handy_single_world_a(self) -> None:
        for give_slot, region in ((35, "grid"), (124, "handy")):
            with self.subTest(region=region):
                run, p, _ = self._make_rig(give_slot=give_slot, consume=True, consume_after_polls=2)
                out = meal_move.eat(run, p, 1, 22)
                self.assertEqual(out["before"], 2)
                self.assertEqual(out["after"], 1)
                self.assertEqual(out["picked"]["slot"], give_slot)
                self.assertEqual(out["picked"]["region"], region)
                self.assertEqual(out["world"]["selected_slot"], give_slot)
                self.assertEqual(out["world"]["status"]["hand"], 0)
                self.assertIs(out["world"]["status"]["item_out"], True)
                self.assertEqual(out["world"]["status"]["item_out_slot"], give_slot)
                self.assertEqual(out["world"]["status"]["item_out_id"], 22)
                self.assertEqual(out["world"]["status"]["item_out_count"], 2)
                self.assertNotIn("hand_item", out["world"]["status"])
                # Exactly one bag A and one world A (no blind extra presses)
                self.assertEqual(p.presses.count(("bag", "A")), 1)
                self.assertEqual(p.presses.count(("none", "A")), 1)

    def test_eat_diagnoses_bag_not_closing_or_wrong_screen(self) -> None:
        run, p, _ = self._make_rig(give_slot=5)
        p.close_bag_on_a = False
        with self.assertRaisesRegex(AssertionError, "bag to close to world screen"):
            meal_move.eat(run, p, 1, 22)
        self.assertEqual(p.presses.count(("none", "A")), 0)

        run2, p2, _ = self._make_rig(give_slot=5)
        p2.bag_a_next_screen = "talk"
        with self.assertRaisesRegex(AssertionError, "bag to close to world screen.*talk"):
            meal_move.eat(run2, p2, 1, 22)
        self.assertEqual(p2.presses.count(("none", "A")), 0)

    def test_eat_requires_item_out_slot_and_matching_bag_item(self) -> None:
        # Stale selected_slot still points to slot 0 (item 1) instead of picked slot 5 (item 22)
        run, p, _ = self._make_rig(give_slot=5)
        p.update_selected_on_bag_a = False
        p.bag_a_item_out_override = True
        p.bag_a_item_out_slot_override = 5
        with self.assertRaisesRegex(AssertionError, "not confirmed in hand"):
            meal_move.eat(run, p, 1, 22)
        self.assertEqual(p.presses.count(("none", "A")), 0)

        # Stale selected_slot pointing to a different slot even if that slot also holds item 22
        run_dup, p_dup, _ = self._make_rig(give_slot=5)

        def redirect_slot_after_bag_a(me: FakeBagCompanion) -> None:
            if me.screen_kind == "none" and me.presses and me.presses[-1] == ("bag", "A"):
                me.slots.append({"slot": 9, "id": 22, "count": 1})
                me.selected_slot = 9

        p_dup.on_ui_screen = redirect_slot_after_bag_a
        with self.assertRaisesRegex(AssertionError, "not confirmed in hand"):
            meal_move.eat(run_dup, p_dup, 1, 22)
        self.assertEqual(p_dup.presses.count(("none", "A")), 0)

        # Missing selected_slot, unreadable bag, empty slot, or wrong item in slot after closing bag is rejected
        for label, make_bad in (
            ("missing_selected_slot", lambda me: setattr(me, "selected_slot", None)),
            ("unreadable_bag", lambda me: setattr(me, "readable", False)),
            ("empty_held_slot", lambda me: [s.__setitem__("count", 0) for s in me.slots if s.get("slot") == 5]),
            ("wrong_item_in_held_slot", lambda me: [s.__setitem__("id", 99) for s in me.slots if s.get("slot") == 5]),
        ):
            with self.subTest(label):
                run_b, p_b, _ = self._make_rig(give_slot=5)

                def poison_after_close(me: FakeBagCompanion, fn=make_bad) -> None:
                    if me.screen_kind == "none" and me.presses and me.presses[-1] == ("bag", "A"):
                        fn(me)

                p_b.on_ui_screen = poison_after_close
                with self.assertRaisesRegex(AssertionError, "not confirmed in hand"):
                    meal_move.eat(run_b, p_b, 1, 22)
                self.assertEqual(p_b.presses.count(("none", "A")), 0)

        # Liquid state alone never earns food credit; unreadable, false, non-bool, or wrong item_out_slot is rejected
        for label, setup in (
            ("liquid_hand_2_alone_item_out_false", lambda me: (
                setattr(me, "bag_a_hand_override", 2),
                setattr(me, "bag_a_item_out_override", False),
            )),
            ("liquid_hand_2_with_legacy_hand_item_unreadable_item_out", lambda me: (
                setattr(me, "bag_a_hand_override", 2),
                me.status_fields.__setitem__("hand_item", 22),
                setattr(me, "bag_a_item_out_override", None),
                setattr(me, "bag_a_item_out_slot_override", None),
            )),
            ("unreadable_item_out_and_slot", lambda me: (
                setattr(me, "bag_a_item_out_override", None),
                setattr(me, "bag_a_item_out_slot_override", None),
            )),
            ("unreadable_item_out_only", lambda me: setattr(me, "bag_a_item_out_override", None)),
            ("unreadable_item_out_slot_only", lambda me: setattr(me, "bag_a_item_out_slot_override", None)),
            ("item_out_false", lambda me: setattr(me, "bag_a_item_out_override", False)),
            ("item_out_int_1_not_bool", lambda me: setattr(me, "bag_a_item_out_override", 1)),
            ("missing_item_out_key", lambda me: (
                setattr(me, "update_item_out_on_bag_a", False),
                me.status_fields.pop("item_out", None),
                me.status_fields.__setitem__("item_out_slot", 5),
            )),
            ("missing_item_out_slot_key", lambda me: (
                setattr(me, "update_item_out_on_bag_a", False),
                me.status_fields.__setitem__("item_out", True),
                me.status_fields.pop("item_out_slot", None),
            )),
            ("wrong_item_out_slot_0", lambda me: setattr(me, "bag_a_item_out_slot_override", 0)),
            ("wrong_item_out_slot_matching_item", lambda me: (
                setattr(
                    me,
                    "on_ui_screen",
                    lambda m: (
                        m.slots.append({"slot": 9, "id": 22, "count": 1})
                        if m.screen_kind == "none" and m.presses and m.presses[-1] == ("bag", "A")
                        and not any(s.get("slot") == 9 for s in m.slots)
                        else None
                    ),
                ),
                setattr(me, "bag_a_item_out_slot_override", 9),
            )),
            ("bool_item_out_slot", lambda me: setattr(me, "bag_a_item_out_slot_override", True)),
            ("stale_offline_copy_online_empty", lambda me: (
                setattr(me, "online_slots", []),
                setattr(me, "bag_a_item_out_override", True),
            )),
            ("stale_offline_copy_online_wrong_item", lambda me: (
                setattr(me, "online_slots", [{"slot": 5, "id": 99, "count": 1}]),
                setattr(me, "bag_a_item_out_override", True),
            )),
            ("missing_item_out_id_key", lambda me: (
                setattr(me, "update_item_out_on_bag_a", False),
                me.status_fields.__setitem__("item_out", True),
                me.status_fields.__setitem__("item_out_slot", 5),
                me.status_fields.pop("item_out_id", None),
                me.status_fields.__setitem__("item_out_count", 2),
            )),
            ("missing_item_out_count_key", lambda me: (
                setattr(me, "update_item_out_on_bag_a", False),
                me.status_fields.__setitem__("item_out", True),
                me.status_fields.__setitem__("item_out_slot", 5),
                me.status_fields.__setitem__("item_out_id", 22),
                me.status_fields.pop("item_out_count", None),
            )),
            ("unreadable_item_out_id", lambda me: setattr(me, "bag_a_item_out_id_override", None)),
            ("unreadable_item_out_count", lambda me: setattr(me, "bag_a_item_out_count_override", None)),
            ("wrong_item_out_id", lambda me: setattr(me, "bag_a_item_out_id_override", 99)),
            ("zero_item_out_id", lambda me: setattr(me, "bag_a_item_out_id_override", 0)),
            ("zero_item_out_count", lambda me: setattr(me, "bag_a_item_out_count_override", 0)),
            ("bool_item_out_id", lambda me: setattr(me, "bag_a_item_out_id_override", True)),
            ("bool_item_out_count", lambda me: setattr(me, "bag_a_item_out_count_override", True)),
        ):
            with self.subTest(label):
                run_h, p_h, _ = self._make_rig(give_slot=5)
                setup(p_h)
                with self.assertRaisesRegex(AssertionError, "not confirmed in hand"):
                    meal_move.eat(run_h, p_h, 1, 22)
                self.assertEqual(p_h.presses.count(("none", "A")), 0)

        # Missing target field and competing world target (talk_ready=1) both block world A
        run_mt, p_mt, _ = self._make_rig(give_slot=5)
        del p_mt.target_fields["talk_ready"]
        with self.assertRaisesRegex(AssertionError, "missing target fields.*talk_ready"):
            meal_move.eat(run_mt, p_mt, 1, 22)
        self.assertEqual(p_mt.presses.count(("none", "A")), 0)

        run_t, p_t, _ = self._make_rig(give_slot=5)
        p_t.target_fields["talk_ready"] = 1
        with self.assertRaisesRegex(AssertionError, "world A is blocked by target.*talk_ready"):
            meal_move.eat(run_t, p_t, 1, 22)
        self.assertEqual(p_t.presses.count(("none", "A")), 0)

    def test_eat_before_after_checks_fail_without_assert_and_no_stand_in_branch(self) -> None:
        # Premature consumption before world A raises AssertionError (works under python -O too)
        run_pre, p_pre, srv_pre = self._make_rig(give_slot=5, consume=True)

        def consume_before_world_a(me: FakeBagCompanion, button: str) -> bool:
            if me.screen_kind == "bag" and button == "A":
                srv_pre.bag[22] = 1
            return False

        p_pre.on_press = consume_before_world_a
        with self.assertRaisesRegex(AssertionError, "changed from 2 to 1 before world A"):
            meal_move.eat(run_pre, p_pre, 1, 22)
        self.assertEqual(p_pre.presses.count(("none", "A")), 0)

        # Zero server bag count after bag.give raises AssertionError (works under python -O too)
        run_zero, p_zero, srv_zero = self._make_rig(give_slot=5, consume=True)
        orig_call = srv_zero.call

        def drop_server_count(method: str, **params) -> dict:
            out = orig_call(method, **params)
            if method == "bag.give":
                srv_zero.bag[params["item"]] = 0
            return out

        srv_zero.call = drop_server_count
        with self.assertRaisesRegex(AssertionError, "server bag count for item 22 is 0"):
            meal_move.eat(run_zero, p_zero, 1, 22)

        # Real meal_move.eat has no special-case quests.stand_in branch
        from quests import stand_in as s

        stand_run = s.Run(s.World({1: {"records": {}}}))
        stand_player = stand_run.players[0]
        orig_stand_call = stand_player.call

        def stand_call_with_count(method, **params):
            out = orig_stand_call(method, **params)
            if method == "bag":
                out["slots"] = [dict(x, count=2) for x in out["slots"]]
            return out

        stand_player.call = stand_call_with_count
        with self.assertRaises(AttributeError):
            meal_move.eat(stand_run, stand_player, 1, 22)

    def test_eat_diagnoses_no_server_consumption_without_extra_presses(self) -> None:
        run, p, _ = self._make_rig(give_slot=35, consume=False)
        with self.assertRaisesRegex(AssertionError, "not consumed on the server.*before=2, after=2"):
            meal_move.eat(run, p, 1, 22)
        # No blind extra A presses after the single world A
        self.assertEqual(p.presses.count(("bag", "A")), 1)
        self.assertEqual(p.presses.count(("none", "A")), 1)

    def test_coop_port_eat_maps_failure_and_assertion(self) -> None:
        run, p, _ = self._make_rig(give_slot=35, consume=True)
        cp = port.CoopPort(run, sleep=self.clock.sleep)
        cp.eat(22)
        self.assertEqual(p.presses.count(("none", "A")), 1)

        # Missing bag_cursor -> Failure -> CoopPort._guard -> SetupError
        run_bad, p_bad, _ = self._make_rig(give_slot=35, consume=True)
        p_bad.include_bag_cursor = False
        cp_bad = port.CoopPort(run_bad, sleep=self.clock.sleep)
        with self.assertRaises(SetupError):
            cp_bad.eat(22)

        # No consumption -> AssertionError -> CoopPort.eat -> ActError
        run_nc, _, _ = self._make_rig(give_slot=35, consume=False)
        cp_nc = port.CoopPort(run_nc, sleep=self.clock.sleep)
        with self.assertRaises(ActError):
            cp_nc.eat(22)


class LaterBatchDollTests(ClockBase):
    def _run_doll_check(self, run):
        captured = {}
        saved = (later_batch.check, later_batch.abilities.run, later_batch.stand)

        def only_doll(r, name, act):
            if name.startswith("85:"):
                captured["out"] = act()
            return True

        later_batch.check = only_doll
        later_batch.abilities.run = lambda r: None
        later_batch.stand = lambda r, s, spot: None
        try:
            later_batch.run(run)
        finally:
            later_batch.check, later_batch.abilities.run, later_batch.stand = saved
        return captured.get("out")

    def test_doll_executes_real_scenario_check_on_paged_slot(self) -> None:
        p = FakeBagCompanion(
            slots=[{"slot": 0, "id": 1, "count": 1}],
            page_sizes=(30, 30),
            start_page=0,
            start_index=0,
            stale_selected_slot=0,
            screen="none",
        )
        srv = FakeServer(p, give_slot=34)
        placed = False

        def on_press(me: FakeBagCompanion, button: str) -> bool:
            nonlocal placed
            if me.screen_kind == "none" and button == "ZR":
                placed = True
            elif me.screen_kind == "none" and button == "A" and placed:
                srv.log += "talks: doll asked server ok\n"
            return False

        p.on_press = on_press
        run = types.SimpleNamespace(server=srv, players=[p, p], items={})

        line = self._run_doll_check(run)
        self.assertEqual(line, "talks: doll asked server ok")
        self.assertIn(("bag", "R"), p.presses)
        self.assertEqual(p.presses.count(("bag", "A")), 1)
        self.assertEqual(p.screen(), "none")
        self.assertEqual(p.call("bag")["selected_slot"], 34)

    def test_doll_refuses_missing_bag_cursor_and_closes_bag_in_finally(self) -> None:
        p = FakeBagCompanion(
            slots=[{"slot": 0, "id": 1, "count": 1}],
            page_sizes=(30, 30),
            start_page=0,
            start_index=0,
            stale_selected_slot=0,
            screen="none",
        )
        p.include_bag_cursor = False
        srv = FakeServer(p, give_slot=34)
        run = types.SimpleNamespace(server=srv, players=[p, p], items={})

        with self.assertRaisesRegex(Failure, "no bag_cursor"):
            self._run_doll_check(run)
        self.assertEqual(p.presses.count(("bag", "A")), 0)
        self.assertEqual(p.screen(), "none")

    def test_doll_rejects_missing_slot_stale_offline_wrong_held_item_and_no_held_proof(self) -> None:
        cases = (
            ("missing_selected_slot", lambda me: (
                setattr(me, "update_selected_on_bag_a", False),
                setattr(me, "selected_slot", None),
                setattr(me, "bag_a_item_out_override", True),
                setattr(me, "bag_a_item_out_slot_override", 34),
                setattr(me, "bag_a_item_out_id_override", later_batch.DOLL),
                setattr(me, "bag_a_item_out_count_override", 2),
            )),
            ("missing_item_out_slot", lambda me: setattr(me, "bag_a_item_out_slot_override", None)),
            ("item_out_false", lambda me: setattr(me, "bag_a_item_out_override", False)),
            ("stale_offline_copy_online_empty", lambda me: (
                setattr(me, "online_slots", []),
                setattr(me, "bag_a_item_out_override", True),
            )),
            ("stale_offline_copy_online_wrong_item", lambda me: (
                setattr(me, "online_slots", [{"slot": 34, "id": 99, "count": 1}]),
                setattr(me, "bag_a_item_out_override", True),
            )),
            ("wrong_held_item_id", lambda me: setattr(me, "bag_a_item_out_id_override", 99)),
            ("zero_held_item_count", lambda me: setattr(me, "bag_a_item_out_count_override", 0)),
        )
        for label, setup in cases:
            with self.subTest(label):
                p = FakeBagCompanion(
                    slots=[{"slot": 0, "id": 1, "count": 1}],
                    page_sizes=(30, 30),
                    start_page=0,
                    start_index=0,
                    stale_selected_slot=0,
                    screen="none",
                )
                setup(p)
                srv = FakeServer(p, give_slot=34)
                run = types.SimpleNamespace(server=srv, players=[p, p], items={})

                with self.assertRaisesRegex(Failure, "not confirmed in hand"):
                    self._run_doll_check(run)
                self.assertEqual(p.presses.count(("bag", "A")), 1)
                self.assertEqual(p.presses.count(("none", "ZR")), 0)
                self.assertEqual(p.presses.count(("none", "A")), 0)
                self.assertEqual(p.screen(), "none")

    def test_doll_missing_server_evidence_raises_assertion_even_under_optimize(self) -> None:
        p = FakeBagCompanion(
            slots=[{"slot": 0, "id": 1, "count": 1}],
            page_sizes=(30, 30),
            start_page=0,
            start_index=0,
            stale_selected_slot=0,
            screen="none",
        )
        srv = FakeServer(p, give_slot=34)
        run = types.SimpleNamespace(server=srv, players=[p, p], items={})

        with self.assertRaisesRegex(AssertionError, "doll could not be placed and inspected"):
            self._run_doll_check(run)
        self.assertEqual(p.presses.count(("none", "ZR")), 1)
        self.assertEqual(p.presses.count(("none", "A")), 2)
        self.assertEqual(p.screen(), "none")


if __name__ == "__main__":
    unittest.main()
