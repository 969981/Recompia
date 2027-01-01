# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for bot_probe case runner with fixed bridge replies:
  python -B -m unittest tools/coop-test/test_bot_probe.py"""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
import unittest
from collections import defaultdict
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_probe as bp  # noqa: E402
from companion import BridgeError  # noqa: E402

# Synthetic cell box [1030, 0, 1030, 1034, 4, 1034]:
#   x in [600.0, 1000.0), y in [0.0, 400.0), z in [600.0, 1000.0)
#   staged start_pos = (450.0, 100.0, 800.0)
BOX_RAW16 = [1030, 0, 1030, 1034, 4, 1034, 0]
BOX_START = (450.0, 100.0, 800.0)
BOX_INSIDE = (700.0, 100.0, 800.0)
BOX_EAST_OUT = (1150.0, 100.0, 800.0)


def pos_reply(
    x: float,
    y: float,
    z: float,
    *,
    slot: int = 1,
    member: int | None = None,
    daytime: float = 1000.0,
    area: int = 2,
    stage_up: bool = True,
) -> dict[str, Any]:
    return {
        "area": area,
        "stage_up": stage_up,
        "daytime": daytime,
        "players": [{
            "slot": slot,
            "member": slot if member is None else member,
            "x": x,
            "y": y,
            "z": z,
        }],
    }


def pos_empty(*, daytime: float = 1000.0, area: int = 2, stage_up: bool = True) -> dict[str, Any]:
    return {"area": area, "stage_up": stage_up, "daytime": daytime, "players": []}


def qget(qid: int, state: int, *, met: bool = False, qlist: str = "") -> dict[str, Any]:
    return {"id": qid, "state": state, "met": met, "list": qlist}


def qwhy_box(
    qid: int,
    *,
    state: int = 3,
    met: bool = False,
    steps: Any = None,
    raw16: list[int] | None = None,
    gate_type: int = 5,
    extra_gates: list[dict[str, Any]] | None = None,
    reason: str | None = None,
) -> dict[str, Any]:
    gates: list[dict[str, Any]] = [{
        "start": False,
        "noticeOnly": False,
        "met": met,
        "type": gate_type,
        "raw16": list(BOX_RAW16 if raw16 is None else raw16),
    }]
    if extra_gates:
        gates.extend(extra_gates)
    row: dict[str, Any] = {
        "quest": qid,
        "state": state,
        "word": state | (0x100 if met else 0),
        "flag": 1 if met else 0,
        "content": qid,
        "gates": gates,
        "ms": 1000,
        "steps": [] if steps is None else steps,
    }
    if reason is not None:
        row["reason"] = reason
    return row


class FakeClock:
    def __init__(self, start: float = 100.0) -> None:
        self.now = start

    def monotonic(self) -> float:
        return self.now

    def sleep(self, dt: float) -> None:
        self.now += max(0.0, float(dt))


class FakeBot:
    def __init__(self, *, path: str = "line", radius: float = 300.0, alive_after: int | None = None) -> None:
        self.path = path
        self.radius = radius
        self.cmds: list[str] = []
        self._alive_checks = 0
        self._alive_after = alive_after

    def alive(self) -> bool:
        self._alive_checks += 1
        return self._alive_after is None or self._alive_checks <= self._alive_after

    def returncode(self) -> int | None:
        return None if self.alive() else 1

    def send(self, cmd: str) -> None:
        self.cmds.append(cmd)


class FixedServer:
    """Scripted bridge returning fixed replies per method (no simulation)."""

    def __init__(self, replies: dict[str, list[Any]], *, alive_after: int | None = None) -> None:
        self._queues: dict[str, list[Any]] = defaultdict(list)
        for method, seq in replies.items():
            self._queues[method] = list(seq)
        self.calls: list[tuple[str, dict[str, Any]]] = []
        self._alive_checks = 0
        self._alive_after = alive_after

    def alive(self) -> bool:
        self._alive_checks += 1
        return self._alive_after is None or self._alive_checks <= self._alive_after

    def call(self, method: str, **kwargs: Any) -> Any:
        self.calls.append((method, dict(kwargs)))
        if method == "quest.state":
            raise AssertionError("bot_probe must never call quest.state")
        seq = self._queues.get(method)
        if not seq:
            raise AssertionError(f"unexpected bridge call: {method}({kwargs})")
        item = seq.pop(0) if len(seq) > 1 else seq[0]
        if isinstance(item, BaseException):
            raise item
        return item


class BotProbeTests(unittest.TestCase):
    def _run(
        self,
        server: FixedServer,
        case: dict[str, Any],
        *,
        bot: FakeBot | None = None,
        slot: int = 1,
    ) -> dict[str, Any]:
        clock = FakeClock()
        bot_obj = FakeBot() if bot is None else bot
        with mock.patch.object(bp.time, "monotonic", side_effect=clock.monotonic), \
             mock.patch.object(bp.time, "sleep", side_effect=clock.sleep):
            res = bp.run_case(server, bot_obj, slot, case)
        self.assertIn(res["status"], bp.VALID_STATUSES)
        self.assertIsInstance(res["reason"], str)
        self.assertTrue(res["reason"])
        self.assertIsInstance(res["evidence"], dict)
        self.assertTrue(json.dumps(res))
        self.assertFalse(any(m == "quest.state" for m, _ in server.calls))
        return res

    def test_no_segment_interpolation_helper(self) -> None:
        self.assertFalse(hasattr(bp, "_segment_crossed_box"))

    def test_real_style_gate_record_progression_observed(self) -> None:
        qid = 101
        bot = FakeBot()
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),            # initial unstarted
                qget(qid, 3, met=False, qlist="to_end"),      # why poll 1
                qget(qid, 3, met=False, qlist="to_end"),      # why poll 2
                qget(qid, 3, met=False, qlist="to_end"),      # pre-walk check
                qget(qid, 3, met=False, qlist="to_end"),      # walk poll 1: still outside
                qget(qid, 3, met=False, qlist="to_end"),      # walk poll 2: genuinely inside
                qget(qid, 3, met=True, qlist="to_end"),       # walk poll 3: gate met while inside
                qget(qid, 4, met=False, qlist=""),            # walk poll 4: completed
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [
                {"quest": qid, "state": 1, "word": 1, "flag": 0},  # tick lag before open snapshot
                qwhy_box(qid),
            ],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),      # init pos
                pos_reply(0.0, 100.0, 0.0),      # cur pos before staging
                pos_reply(*BOX_START),           # tp arrived
                pos_reply(*BOX_START),           # pre-walk pos (outside)
                pos_reply(520.0, 100.0, 800.0),  # walk poll 1: outside west
                pos_reply(*BOX_INSIDE),          # walk poll 2: genuine inside sample
                pos_reply(820.0, 100.0, 800.0),  # walk poll 3: genuine inside sample
                pos_reply(*BOX_EAST_OUT),        # walk poll 4: walked past after genuine inside
            ],
        })
        case = {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "why_timeout": 5.0, "tp_timeout": 5.0, "walk_timeout": 5.0}
        res = self._run(srv, case, bot=bot)
        self.assertEqual(res["status"], bp.OBSERVED)
        self.assertTrue(res["evidence"]["crossed"])
        self.assertFalse(res["evidence"]["inside_on_completion"])
        self.assertFalse(res["evidence"]["jumped_across"])
        self.assertEqual(res["evidence"]["first_inside_pos"], list(BOX_INSIDE))
        self.assertEqual(res["evidence"]["states"], [1, 3, 4])
        self.assertEqual(bot.cmds, ["still", "walk", "still"])

    def test_completion_race_accepted_when_immediate_pos_is_inside(self) -> None:
        qid = 102
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
                qget(qid, 3, met=False, qlist="to_end"),
                qget(qid, 3, met=False, qlist="to_end"),      # walk poll 1: outside
                qget(qid, 4, met=False, qlist=""),            # walk poll 2: completed right as bot entered
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(qid)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(540.0, 100.0, 800.0),               # walk poll 1: outside
                pos_reply(*BOX_INSIDE),                       # walk poll 2: genuine inside sample on completion
            ],
        })
        case = {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "walk_timeout": 5.0}
        res = self._run(srv, case)
        self.assertEqual(res["status"], bp.OBSERVED)
        self.assertTrue(res["evidence"]["crossed"])
        self.assertTrue(res["evidence"]["inside_on_completion"])
        self.assertEqual(res["evidence"]["first_inside_pos"], list(BOX_INSIDE))

    def test_false_crossing_jump_across_on_completion_is_tool_fault_never_observed(self) -> None:
        qid = 103
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
                qget(qid, 3, met=False, qlist="to_end"),
                qget(qid, 3, met=False, qlist="to_end"),      # walk poll 1: outside west
                qget(qid, 4, met=False, qlist=""),            # walk poll 2: completed with teleport to outside east
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(qid)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),                        # walk poll 1: outside west
                pos_reply(*BOX_EAST_OUT),                     # walk poll 2: outside east (never sampled inside!)
            ],
        })
        case = {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "walk_timeout": 5.0}
        res = self._run(srv, case)
        self.assertEqual(res["status"], bp.TOOL_FAULT)
        self.assertIn("insufficient evidence", res["reason"].lower())
        self.assertFalse(res["evidence"]["crossed"])
        self.assertTrue(res["evidence"]["jumped_across"])
        self.assertIsNone(res["evidence"]["first_inside_pos"])
        self.assertEqual(res["evidence"]["jump_pair"], [list(BOX_START), list(BOX_EAST_OUT)])

    def test_false_crossing_jump_across_without_completion_is_tool_fault_never_failed_or_observed(self) -> None:
        qid = 104
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(qid)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(*BOX_EAST_OUT),                     # jumped straight across; never sampled inside
            ],
        })
        case = {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "walk_timeout": 1.0}
        res = self._run(srv, case)
        self.assertEqual(res["status"], bp.TOOL_FAULT)
        self.assertIn("insufficient evidence", res["reason"].lower())
        self.assertFalse(res["evidence"]["crossed"])
        self.assertTrue(res["evidence"]["jumped_across"])

    def test_early_completion_while_remaining_outside_is_failed(self) -> None:
        qid = 105
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
                qget(qid, 3, met=False, qlist="to_end"),
                qget(qid, 4, met=False, qlist=""),
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(qid)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(480.0, 100.0, 800.0),               # still west of box
            ],
        })
        case = {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "walk_timeout": 5.0}
        res = self._run(srv, case)
        self.assertEqual(res["status"], bp.FAILED)
        self.assertFalse(res["evidence"]["crossed"])
        self.assertFalse(res["evidence"]["jumped_across"])

    def test_genuine_inside_sample_without_completion_is_failed(self) -> None:
        qid = 106
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(qid)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(*BOX_INSIDE),
            ],
        })
        case = {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "walk_timeout": 1.0}
        res = self._run(srv, case)
        self.assertEqual(res["status"], bp.FAILED)
        self.assertTrue(res["evidence"]["crossed"])
        self.assertEqual(res["evidence"]["first_inside_pos"], list(BOX_INSIDE))

    def test_null_steps_returns_not_reachable(self) -> None:
        qid = 107
        srv = FixedServer({
            "status": [{"area": 1}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [{
                "quest": qid,
                "state": 3,
                "word": 3,
                "flag": 0,
                "content": qid,
                "gates": [],
                "reason": "content unavailable or not loaded",
                "ms": 1000,
                "steps": None,
            }],
            "pos": [pos_reply(0.0, 100.0, 0.0, area=1)],
        })
        case = {"kind": "quest", "quest": qid, "area": 1, "settle": 0.0, "why_timeout": 1.0}
        res = self._run(srv, case)
        self.assertEqual(res["status"], bp.NOT_REACHABLE)
        self.assertIn("null", res["reason"].lower())

    def test_open_steps_returns_not_reachable(self) -> None:
        qid = 112
        srv = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(qid, 1, met=False, qlist=""),
                qget(qid, 3, met=False, qlist="to_end"),
            ],
            "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(qid, steps=[{"record": 10, "state": 0, "phase": 0, "runs": 0, "condition": None}])],
            "pos": [pos_reply(0.0, 100.0, 0.0)],
        })
        res = self._run(srv, {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "why_timeout": 1.0})
        self.assertEqual(res["status"], bp.NOT_REACHABLE)
        self.assertIn("open step", res["reason"].lower())

    def test_completed_or_open_seed_returns_not_reachable_without_starting(self) -> None:
        for seed_q in (
            qget(108, 4, met=False, qlist=""),
            qget(108, 3, met=False, qlist="to_end"),
            qget(108, 1, met=False, qlist="to_start"),
            qget(108, 1, met=True, qlist=""),
        ):
            srv = FixedServer({"status": [{"area": 2}], "quest.get": [seed_q]})
            res = self._run(srv, {"kind": "quest", "quest": 108, "area": 2, "settle": 0.0})
            self.assertEqual(res["status"], bp.NOT_REACHABLE, seed_q)
            self.assertFalse(any(m == "quest.start" for m, _ in srv.calls))

    def test_malformed_or_absent_quest_state_never_treated_as_unstarted(self) -> None:
        malformed_replies: list[Any] = [
            {},
            {"id": 109},
            {"id": 109, "state": None, "met": False, "list": ""},
            {"id": 109, "state": True, "met": False, "list": ""},
            {"id": 109, "state": -1, "met": False, "list": ""},
            {"id": 109, "state": 5, "met": False, "list": ""},
            {"id": 109, "state": "1", "met": False, "list": ""},
            {"id": 109, "state": 1, "met": False},
            {"id": 109, "state": 1, "list": ""},
            {"id": 109, "state": 1, "met": "no", "list": ""},
            None,
            ["unexpected"],
        ]
        for bad in malformed_replies:
            srv = FixedServer({"status": [{"area": 2}], "quest.get": [bad]})
            res = self._run(srv, {"kind": "quest", "quest": 109, "area": 2, "settle": 0.0})
            self.assertEqual(res["status"], bp.TOOL_FAULT, f"expected TOOL_FAULT for {bad!r}")
            self.assertFalse(any(m == "quest.start" for m, _ in srv.calls))

    def test_wrong_quest_ids_rejected_everywhere(self) -> None:
        # Wrong/missing/bool ID on quest.get before start
        for qid, bad_get in (
            (110, qget(999, 1, met=False, qlist="")),
            (110, {"id": None, "state": 1, "met": False, "list": ""}),
            (1, {"id": True, "state": 1, "met": False, "list": ""}),
        ):
            srv = FixedServer({"status": [{"area": 2}], "quest.get": [bad_get]})
            res = self._run(srv, {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0})
            self.assertEqual(res["status"], bp.TOOL_FAULT, (qid, bad_get))

        # Wrong ID on quest.start reply
        srv_start = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [qget(110, 1, met=False, qlist="")],
            "pos": [pos_reply(0.0, 100.0, 0.0)],
            "quest.start": [qget(999, 3, met=False, qlist="to_end")],
        })
        self.assertEqual(self._run(srv_start, {"kind": "quest", "quest": 110, "area": 2, "settle": 0.0})["status"], bp.TOOL_FAULT)

        # Wrong/missing/None/bool quest ID on quest.why
        for qid, bad_why in (
            (110, {**qwhy_box(110), "quest": 999}),
            (110, {**qwhy_box(110), "quest": None}),
            (110, {k: v for k, v in qwhy_box(110).items() if k != "quest"}),
            (1, {**qwhy_box(1), "quest": True}),
            (110, {k: v for k, v in qwhy_box(110).items() if k != "steps"}),
        ):
            srv = FixedServer({
                "status": [{"area": 2}],
                "quest.get": [qget(qid, 1, met=False, qlist=""), qget(qid, 3, met=False, qlist="to_end")],
                "pos": [pos_reply(0.0, 100.0, 0.0)],
                "quest.start": [qget(qid, 3, met=False, qlist="to_end")],
                "quest.why": [bad_why],
            })
            res = self._run(srv, {"kind": "quest", "quest": qid, "area": 2, "settle": 0.0, "why_timeout": 1.0})
            self.assertEqual(res["status"], bp.TOOL_FAULT, (qid, bad_why))

        # Wrong ID on quest.get during walk
        srv_walk = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(110, 1, met=False, qlist=""),
                qget(110, 3, met=False, qlist="to_end"),
                qget(110, 3, met=False, qlist="to_end"),
                qget(999, 4, met=False, qlist=""),
            ],
            "quest.start": [qget(110, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(110)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_reply(*BOX_INSIDE),
            ],
        })
        self.assertEqual(self._run(srv_walk, {"kind": "quest", "quest": 110, "area": 2, "settle": 0.0})["status"], bp.TOOL_FAULT)

    def test_bridge_faults_and_process_exit_return_tool_fault(self) -> None:
        # BridgeError on quest.get
        srv_err = FixedServer({"status": [{"area": 2}], "quest.get": [BridgeError("bridge closed")]})
        res = self._run(srv_err, {"kind": "quest", "quest": 111, "area": 2, "settle": 0.0})
        self.assertEqual(res["status"], bp.TOOL_FAULT)
        self.assertIn("bridge closed", res["reason"])

        # Slot/member mixup in pos
        srv_mix = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [qget(111, 1, met=False, qlist="")],
            "pos": [pos_reply(0.0, 100.0, 0.0, slot=1, member=2)],
        })
        res_mix = self._run(srv_mix, {"kind": "quest", "quest": 111, "area": 2, "settle": 0.0})
        self.assertEqual(res_mix["status"], bp.TOOL_FAULT)
        self.assertIn("mixup", res_mix["reason"].lower())

        # Missing pos when quest completes on first walk poll
        srv_miss = FixedServer({
            "status": [{"area": 2}],
            "quest.get": [
                qget(111, 1, met=False, qlist=""),
                qget(111, 3, met=False, qlist="to_end"),
                qget(111, 3, met=False, qlist="to_end"),
                qget(111, 4, met=False, qlist=""),
            ],
            "quest.start": [qget(111, 3, met=False, qlist="to_end")],
            "quest.why": [qwhy_box(111)],
            "tp": [{}],
            "pos": [
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(0.0, 100.0, 0.0),
                pos_reply(*BOX_START),
                pos_reply(*BOX_START),
                pos_empty(),
            ],
        })
        self.assertEqual(self._run(srv_miss, {"kind": "quest", "quest": 111, "area": 2, "settle": 0.0})["status"], bp.TOOL_FAULT)

        # Server process exits
        srv_dead = FixedServer({"status": [{"area": 2}]}, alive_after=0)
        self.assertEqual(self._run(srv_dead, {"kind": "quest", "quest": 111, "area": 2, "settle": 0.0})["status"], bp.TOOL_FAULT)

        # Bot process exits
        srv_ok = FixedServer({"status": [{"area": 2}]})
        self.assertEqual(
            self._run(srv_ok, {"kind": "quest", "quest": 111, "area": 2, "settle": 0.0}, bot=FakeBot(alive_after=0))["status"],
            bp.TOOL_FAULT,
        )

    def test_non_finite_negative_bool_and_unbounded_timeouts_rejected(self) -> None:
        bad_cases = [
            {"kind": "quest", "quest": 101, "settle": -1.0},
            {"kind": "quest", "quest": 101, "settle": math.inf},
            {"kind": "quest", "quest": 101, "settle": math.nan},
            {"kind": "quest", "quest": 101, "settle": True},
            {"kind": "quest", "quest": 101, "settle": bp.MAX_TIMEOUT_S + 1.0},
            {"kind": "quest", "quest": 101, "why_timeout": 0.0},
            {"kind": "quest", "quest": 101, "why_timeout": math.inf},
            {"kind": "quest", "quest": 101, "why_timeout": math.nan},
            {"kind": "quest", "quest": 101, "why_timeout": bp.MAX_TIMEOUT_S + 1.0},
            {"kind": "quest", "quest": 101, "tp_timeout": -5.0},
            {"kind": "quest", "quest": 101, "tp_timeout": math.inf},
            {"kind": "quest", "quest": 101, "walk_timeout": 0.0},
            {"kind": "quest", "quest": 101, "walk_timeout": math.nan},
            {"kind": "quest", "quest": 101, "walk_timeout": bp.MAX_TIMEOUT_S + 1.0},
            {"kind": "world", "settle": -0.1, "observe": 1.0},
            {"kind": "world", "settle": 0.0, "observe": 0.0},
            {"kind": "world", "settle": 0.0, "observe": math.inf},
            {"kind": "world", "settle": 0.0, "observe": bp.MAX_TIMEOUT_S + 1.0},
            {"kind": "world", "settle": True, "observe": 1.0},
            {"kind": "movement", "seconds": 0.0},
            {"kind": "movement", "seconds": math.inf},
            {"kind": "movement", "seconds": math.nan},
            {"kind": "movement", "seconds": True},
            {"kind": "movement", "seconds": bp.MAX_TIMEOUT_S + 1.0},
        ]
        for case in bad_cases:
            srv = FixedServer({})
            res = self._run(srv, case)
            self.assertEqual(res["status"], bp.TOOL_FAULT, case)
            self.assertEqual(srv.calls, [], case)

    def test_world_case_observed_failed_and_malformed(self) -> None:
        srv_ok = FixedServer({
            "status": [{"area": 1}],
            "pos": [
                pos_reply(10.0, 0.0, 10.0, area=1, daytime=100.0),
                pos_reply(20.0, 0.0, 10.0, area=1, daytime=110.0),
            ],
            "npcs": [
                {"npcs": [{"chara": 5, "actor_id": 1, "x": 0.0, "y": 0.0, "z": 0.0}]},
                {"npcs": [{"chara": 5, "actor_id": 1, "x": 50.0, "y": 0.0, "z": 0.0}]},
            ],
            "quest.list": [{"states": {"1": 3}}, {"states": {"1": 3}}],
        })
        res = self._run(srv_ok, {"kind": "world", "area": 1, "settle": 0.0, "observe": 1.0})
        self.assertEqual(res["status"], bp.OBSERVED)
        self.assertEqual(res["evidence"]["daytime"]["delta"], 10.0)
        self.assertEqual(res["evidence"]["npcs_horiz"]["moved"], 1)

        srv_bad_npcs = FixedServer({
            "status": [{"area": 1}],
            "pos": [pos_reply(10.0, 0.0, 10.0, area=1, daytime=100.0)],
            "npcs": [{"npcs": "invalid"}],
            "quest.list": [{"states": {}}],
        })
        self.assertEqual(
            self._run(srv_bad_npcs, {"kind": "world", "area": 1, "settle": 0.0, "observe": 1.0})["status"],
            bp.TOOL_FAULT,
        )

    def test_movement_case_integrates_with_bot_walk(self) -> None:
        def walk_snap(x: float, arrived: bool = False) -> dict[str, Any]:
            return {
                "count": 1,
                "npcs": [{
                    "chara": 7,
                    "actor_id": 1,
                    "x": x,
                    "y": 0.0,
                    "z": 0.0,
                    "walk": {
                        "target": [200.0, 0.0, 0.0],
                        "arrived": arrived,
                        "failed": False,
                        "stuck_seconds": 0.0,
                        "has_path": not arrived,
                    },
                }],
            }

        srv = FixedServer({
            "status": [{"area": 1}],
            "pos": [pos_reply(0.0, 0.0, 0.0, area=1)],
            "npcs": [
                walk_snap(0.0),
                walk_snap(50.0),
                walk_snap(100.0),
                walk_snap(150.0),
                walk_snap(200.0, arrived=True),
            ],
        })
        clock = FakeClock()
        import bot_walk  # noqa: E402

        orig_observe = bot_walk.observe

        def fast_observe(server: Any, seconds: float = 45.0) -> dict[str, Any]:
            return orig_observe(server, seconds=seconds, clock=clock.monotonic, sleep=clock.sleep)

        with mock.patch.object(bot_walk, "observe", side_effect=fast_observe):
            res = self._run(srv, {"kind": "movement", "area": 1, "seconds": 10.0})
        self.assertEqual(res["status"], bp.OBSERVED)
        self.assertEqual(len(res["evidence"]["observed_walks"]), 1)

    def test_cli_case_builder_and_summary_stable(self) -> None:
        base = dict(
            quest=None, movement=False, movement_seconds=45.0, area=2,
            walk_timeout=20.0, why_timeout=15.0, settle=None, observe=10.0,
        )
        c_world = bp._case_from_args(argparse.Namespace(**base))
        self.assertEqual(c_world, {"kind": "world", "area": 2, "settle": 10.0, "observe": 10.0})

        c_quest = bp._case_from_args(argparse.Namespace(**{**base, "quest": 101}))
        self.assertEqual(c_quest, {"kind": "quest", "quest": 101, "area": 2, "walk_timeout": 20.0, "why_timeout": 15.0})

        c_move = bp._case_from_args(argparse.Namespace(**{**base, "movement": True, "movement_seconds": 30.0}))
        self.assertEqual(c_move, {"kind": "movement", "area": 2, "seconds": 30.0})

        summary = bp.format_summary({
            "status": bp.OBSERVED,
            "reason": "ok",
            "scope": bp.SCOPE,
            "case": c_quest,
            "exit_codes": {"server": 0, "bot": 0},
            "alarms": [],
            "problems": [],
        })
        self.assertIn("status: observed", summary)
        self.assertIn("quest=101", summary)
        self.assertIn("area=2", summary)

        # run_probe rejects invalid/unbounded CLI timeouts before preflight or server launch.
        bad_args = argparse.Namespace(
            game="unused", seed="unused", bot=None, area=0, quest=101, movement=False,
            movement_seconds=45.0, out=None, json=True, name="ProbeBot", path="line",
            radius=200.0, speed=300.0, settle=0.0, observe=10.0, join_timeout=math.inf,
            why_timeout=15.0, walk_timeout=20.0, max_seconds=600, min_phys_gib=8.0, quick=False,
        )
        with mock.patch.object(bp, "preflight", side_effect=AssertionError("preflight must not run")):
            res = bp.run_probe(bad_args)
        self.assertEqual(res["status"], bp.TOOL_FAULT)
        self.assertIn("join_timeout", res["reason"])


if __name__ == "__main__":
    unittest.main()
