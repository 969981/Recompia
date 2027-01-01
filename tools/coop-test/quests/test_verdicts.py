# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests for quest runner verdicts and false-green prevention:
  python -B -m unittest discover -s tools/coop-test/quests -t tools/coop-test"""
from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from quests import cases, journal, port, report, runner, scenario, stand_in as s  # noqa: E402
from quests.tables import Tables  # noqa: E402

AND = s.AND


def one(tree, **more):
    return dict({"records": {10: tree}}, **more)


def coop_run_ok(run):
    """Exact exit-status rule from coop_run.py: ok is False if any item has result == 'failed'."""
    return bool(run.items) and not any(i.get("result") == "failed" for i in run.items.values())


def coop_run_raw_ok(run):
    """Exact expression from coop_run.py (without extra guards): fails only when an item is 'failed'."""
    return not any(i.get("result") == "failed" for i in run.items.values())


def ok_row(quest, **overrides):
    row = {
        "quest": quest,
        "verdict": runner.FINISHED,
        "record": None,
        "kind": None,
        "reason": "",
        "passed_records": [10],
        "acts": ["scene record=10 args=[7]"],
        "acted_records": [10],
        "completed_acts": [{"driver": "scene", "record": 10, "gate": None, "ops": ["bring", "press", "settle"]}],
        "seconds": 5.0,
        "steps": [["start", quest], ["settle"], ["bring", 44], ["press", "A", 6], ["settle"]],
        "untold": [],
        "untold_at_records": {},
        "alarms": [],
    }
    row.update(overrides)
    return row


def bag_only_row(quest, **overrides):
    return ok_row(
        quest,
        acts=["bag record=10 args=[5, 1, 2]"],
        completed_acts=[{"driver": "bag", "record": 10, "gate": None, "ops": ["give", "settle"]}],
        steps=[["start", quest], ["settle"], ["give", 5, 1], ["settle"]],
        **overrides,
    )


class ClassifyAndSummarizeTests(unittest.TestCase):
    def test_no_passed_or_calibrated_path(self):
        self.assertFalse(hasattr(report, "PASSED"))
        self.assertEqual(report.coop_result(report.OBSERVED), "observed")
        for bad in (report.FAILED, report.TOOL_FAULT, report.UNREACHABLE, "passed"):
            self.assertEqual(report.coop_result(bad), "failed", bad)

    def test_classify_observed_vs_unreachable_vs_failed_vs_tool_fault(self):
        v, _ = report.classify_quest(ok_row(1))
        self.assertEqual(v, report.OBSERVED)

        for raw in (runner.NO_DRIVER, runner.DONE, runner.WAITS, runner.STAGING):
            v, _ = report.classify_quest(ok_row(1, verdict=raw, acts=[], reason="not available"))
            self.assertEqual(v, report.UNREACHABLE, raw)
            self.assertEqual(report.coop_result(v), "failed")

        # Staged-only completion (finished with no player acts) is unreachable, never observed
        for row in (
            ok_row(1, acts=[], completed_acts=[], reason="by staging alone: nothing was played"),
            ok_row(1, acts=[], completed_acts=[], reason=""),
            ok_row(1, steps=[["start", 1], ["settle"]], completed_acts=[]),
            ok_row(1, steps=[["start", 1], ["settle"]], completed_acts=[{"driver": "scene", "record": 10, "gate": None, "ops": ["settle"]}]),
        ):
            self.assertEqual(report.classify_quest(row)[0], report.UNREACHABLE)

        # Bag-grant-only automatic quest reports limited bag-condition evidence, never played/observed
        v_bag, d_bag = report.classify_quest(bag_only_row(1))
        self.assertEqual((v_bag, report.coop_result(v_bag)), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", d_bag)
        self.assertIn("not played", d_bag)
        v_bag_rec, d_bag_rec = report.classify_quest(bag_only_row(1), past_record=10)
        self.assertEqual((v_bag_rec, report.coop_result(v_bag_rec)), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", d_bag_rec)

        # Genuine failures
        for row in (
            ok_row(1, verdict=runner.STUCK, reason="did not advance"),
            ok_row(1, verdict=runner.CRASHED, reason="bridge closed"),
            {"quest": 1, "verdict": runner.CRASHED, "reason": "the run ended in this quest"},
            ok_row(1, alarms=["write-wall VIOLATION at 1"]),
            bag_only_row(1, alarms=["STATE ALARM"]),
            ok_row(1, verdict=runner.NO_DRIVER, alarms=["STATE ALARM"]),
            ok_row(1, untold=["story flags"]),
        ):
            self.assertEqual(report.classify_quest(row)[0], report.FAILED, row)

        # Tool faults
        for row in (
            ok_row(1, verdict=runner.STAGING, reason="the runner failed: KeyError: 'x'"),
            ok_row(1, reason="; after it: bridge timeout"),
            ok_row(1, steps="not-a-list"),
            ok_row(1, steps=[["start", 1], ["bogus_op"]]),
            ok_row(1, steps=[["start", 1], [""]]),
            ok_row(1, steps=[["start", 1], ["press", "A", 6], ["quest.state", 1, 4]]),
            ok_row(1, alarms=None),
            ok_row(1, untold=None),
            ok_row(1, alarms=None, untold=None),
            ok_row(1, completed_acts=None),
            ok_row(1, completed_acts=[{"driver": "x", "record": 10, "gate": None, "ops": ["bogus_op"]}]),
            ok_row(1, steps=[["start", 1], ["give", 5, 1]], completed_acts=[{"driver": "scene", "record": 10, "gate": None, "ops": ["press"]}]),
            {"quest": 1, "verdict": runner.FINISHED, "acts": ["bag"]},
            {"quest": 1, "verdict": "mystery"},
            "not-a-dict",
        ):
            self.assertEqual(report.classify_quest(row)[0], report.TOOL_FAULT, row)

        # Null alarms/untold cannot earn observed even with check_told=False or past_record
        self.assertEqual(report.classify_quest(ok_row(1, untold=None), check_told=False)[0], report.TOOL_FAULT)
        self.assertEqual(report.classify_quest(ok_row(1, alarms=None), past_record=10)[0], report.TOOL_FAULT)
        self.assertEqual(report.classify_quest(ok_row(1, untold=None), check_told=False, past_record=10)[0], report.TOOL_FAULT)
        # Crash/alarm priority still reports failed even if the other post-quest field is null
        self.assertEqual(report.classify_quest({"quest": 1, "verdict": runner.CRASHED, "reason": "boom", "alarms": None, "untold": None})[0], report.FAILED)
        self.assertEqual(report.classify_quest(ok_row(1, alarms=["STATE ALARM"], untold=None))[0], report.FAILED)
        # Boolean spoofing in record lists is rejected as tool_fault
        self.assertEqual(report.classify_quest(ok_row(1, passed_records=[True], acted_records=[True]), past_record=1)[0], report.TOOL_FAULT)
        # Legacy rows lacking completed_acts fail closed as tool_fault for both full quest and past_record
        legacy_ok = {k: v for k, v in ok_row(1).items() if k != "completed_acts"}
        self.assertEqual(report.classify_quest(legacy_ok)[0], report.TOOL_FAULT)
        self.assertEqual(report.classify_quest(legacy_ok, past_record=10)[0], report.TOOL_FAULT)
        # Legacy bag-only and setup-only rows lacking completed_acts still preserve unreachable classifications
        legacy_bag = {k: v for k, v in bag_only_row(1).items() if k != "completed_acts"}
        self.assertEqual(report.classify_quest(legacy_bag)[0], report.UNREACHABLE)
        self.assertEqual(report.classify_quest(legacy_bag, past_record=10)[0], report.UNREACHABLE)
        legacy_setup = {k: v for k, v in ok_row(1, steps=[["start", 1], ["settle"]]).items() if k != "completed_acts"}
        self.assertEqual(report.classify_quest(legacy_setup)[0], report.UNREACHABLE)
        # Mixed run whose final completed driver is setup give only: full quest is unreachable, earlier action record stays observed
        mixed_give_last = ok_row(
            1,
            passed_records=[10, 11],
            acted_records=[10, 11],
            acts=["scene record=10 args=[7]", "bag record=11 args=[5, 1, 2]"],
            steps=[["start", 1], ["settle"], ["bring", 44], ["press", "A", 6], ["settle"], ["give", 5, 1], ["settle"]],
            completed_acts=[
                {"driver": "scene", "record": 10, "gate": None, "ops": ["bring", "press", "settle"]},
                {"driver": "bag", "record": 11, "gate": None, "ops": ["give", "settle"]},
            ],
        )
        v_mix, d_mix = report.classify_quest(mixed_give_last)
        self.assertEqual((v_mix, report.coop_result(v_mix)), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", d_mix)
        self.assertEqual(report.classify_quest(mixed_give_last, past_record=10)[0], report.OBSERVED)
        self.assertEqual(report.classify_quest(mixed_give_last, past_record=11)[0], report.UNREACHABLE)
        # Unknown step ops cannot earn observed for past_record either
        self.assertEqual(report.classify_quest(ok_row(1, steps=[["start", 1], ["bogus_op"]]), past_record=10)[0], report.TOOL_FAULT)

    def test_summarize_priority_filtering_and_empty(self):
        self.assertEqual((report.summarize_quests([])["verdict"], report.summarize_quests([])["result"]), (report.UNREACHABLE, "failed"))
        self.assertEqual(report.summarize_quests({})["verdict"], report.TOOL_FAULT)

        rows = [
            ok_row(1),
            ok_row(2, verdict=runner.NO_DRIVER, acts=[]),
            ok_row(3, verdict=runner.STAGING, reason="the runner failed: RuntimeError: boom"),
            ok_row(4, verdict=runner.STUCK),
        ]
        # Priority: failed > tool_fault > unreachable > observed
        s_all = report.summarize_quests(rows, requested=[1, 2, 3, 4], played=[1, 2, 3, 4])
        self.assertEqual((s_all["verdict"], s_all["result"]), (report.FAILED, "failed"))
        self.assertEqual(s_all["verdict_counts"], {"observed": 1, "unreachable": 1, "tool_fault": 1, "failed": 1})

        self.assertEqual(report.summarize_quests(rows, requested=[1, 2, 3], played=[1, 2, 3])["verdict"], report.TOOL_FAULT)
        self.assertEqual(report.summarize_quests(rows, requested=[1, 2], played=[1, 2])["verdict"], report.UNREACHABLE)

        # Filtering to requested=[1] ignores stale unrelated failed/tool_fault/unreachable rows 2, 3, 4
        s_one = report.summarize_quests(rows, requested=[1], played=[1])
        self.assertEqual((s_one["verdict"], s_one["result"]), (report.OBSERVED, "observed"))
        self.assertEqual(s_one["ignored_journal"], 3)
        self.assertNotIn("calibrated", s_one)

        # Missing requested ID cannot be masked by unrelated ok row 1
        s_miss = report.summarize_quests([ok_row(1)], requested=[5], played=[], left=1)
        self.assertEqual((s_miss["verdict"], s_miss["result"], s_miss["missing"]), (report.UNREACHABLE, "failed", [5]))

        # Zero played in this invocation (stale-only journal) is unreachable, not observed
        s_reused = report.summarize_quests([ok_row(1)], requested=[1], played=[], resumed=[1], left=0)
        self.assertEqual((s_reused["verdict"], s_reused["result"]), (report.UNREACHABLE, "failed"))

        # Bag-only automatic quest is reported separately as limited bag-condition evidence, never as played
        s_bag = report.summarize_quests([ok_row(1), bag_only_row(2)], requested=[1, 2], played=[1, 2])
        self.assertEqual((s_bag["verdict"], s_bag["result"]), (report.UNREACHABLE, "failed"))
        self.assertEqual(s_bag["limited_bag_evidence"], [2])
        self.assertNotIn("finished with player acts", s_bag["why"])
        txt_bag = report.summary_text([ok_row(1), bag_only_row(2)], requested=[1, 2])
        self.assertIn("limited bag-condition evidence (not played): 1 ([2])", txt_bag)

    def test_report_cli_and_compare_verdicts(self):
        before = [ok_row(1, acts=[], reason="by staging alone: nothing was played"), ok_row(2)]
        after = [ok_row(1), ok_row(2, alarms=["STATE ALARM"])]
        diff = report.compare_verdicts(before, after)
        self.assertEqual(len(diff), 2)
        self.assertIn("unreachable", diff[0])
        self.assertIn("observed", diff[0])
        self.assertIn("failed", diff[1])

        with tempfile.TemporaryDirectory() as folder:
            good_path = os.path.join(folder, "good.json")
            staged_path = os.path.join(folder, "staged.json")
            with open(good_path, "w", encoding="utf-8") as f:
                json.dump([ok_row(2)], f)
            with open(staged_path, "w", encoding="utf-8") as f:
                json.dump([ok_row(2, acts=[], reason="by staging alone")], f)

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc_good = report.main(["verdict", good_path, "--ids", "2", "--json"])
            self.assertEqual(rc_good, 0)
            payload = json.loads(buf.getvalue())
            self.assertEqual((payload["verdict"], payload["result"]), (report.OBSERVED, "observed"))

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc_staged = report.main(["verdict", staged_path, "--ids", "2"])
            self.assertEqual(rc_staged, 1)
            self.assertIn("unreachable", buf.getvalue())

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc_missing = report.main(["verdict", good_path, "--ids", "2,3"])
            self.assertEqual(rc_missing, 1)

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc_table = report.main(["table", staged_path, "--ids", "2"])
            self.assertEqual(rc_table, 0)
            self.assertIn("verdict: unreachable", buf.getvalue())


class BaseClockTest(unittest.TestCase):
    def setUp(self):
        self.clock = s.Clock()
        saved = port.common.time, port.meal_move.time, port.time, cases.time, scenario.time
        port.common.time = port.meal_move.time = port.time = cases.time = scenario.time = self.clock
        self.addCleanup(lambda: (
            setattr(port.common, "time", saved[0]),
            setattr(port.meal_move, "time", saved[1]),
            setattr(port, "time", saved[2]),
            setattr(cases, "time", saved[3]),
            setattr(scenario, "time", saved[4]),
        ))

    def rig(self, world, **tables):
        t = Tables(talk_scenes={scene: {c} for c, scene in world.talks.items()})
        for k, v in tables.items():
            setattr(t, k, v)
        return port.CoopPort(s.Run(world), sleep=self.clock.sleep), t, runner.Limits()


class CaseVerdictTests(BaseClockTest):
    def test_arbitrary_calibrated_flag_cannot_grant_passed(self):
        # Quest case with calibrated: True still yields observed only, never passed
        p, t, limits = self.rig(s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7}))
        ev = cases.evaluate_case(p, {"name": "q1", "quest": 1, "calibrated": True}, t, limits, self.clock.time)
        self.assertEqual((ev["verdict"], ev["result"]), (report.OBSERVED, "observed"))
        self.assertNotIn("calibrated", ev)
        self.assertIn("uncalibrated", ev["evidence"])

        # Steps case with calibrated: True still yields observed only, never passed
        p2, t2, limits2 = self.rig(s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7}))
        ev2 = cases.evaluate_case(
            p2,
            {"name": "s1", "steps": [["start", 1], ["talk", 44]], "expect": {"quest": 1, "state": 4}, "calibrated": True},
            t2, limits2, self.clock.time,
        )
        self.assertEqual((ev2["verdict"], ev2["result"]), (report.OBSERVED, "observed"))
        self.assertNotIn("calibrated", ev2)
        self.assertIn(["press", "A", 6], p2.steps)

        # Bag-only automatic quest cannot earn observed even with calibrated: True
        p_bag, t_bag, l_bag = self.rig(s.World({1: one(s.leaf(2020, 5, 1, 2))}))
        ev_bag = cases.evaluate_case(p_bag, {"name": "q-bag", "quest": 1, "calibrated": True}, t_bag, l_bag, self.clock.time)
        self.assertEqual((ev_bag["verdict"], ev_bag["result"]), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", ev_bag["why"])

        # run_case API compatibility: returns (bool, str)
        p3, t3, limits3 = self.rig(s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7}))
        ok, why = cases.run_case(p3, {"name": "q1", "quest": 1}, t3, limits3)
        self.assertTrue(ok)
        self.assertIn("observed", why)

    def test_staged_only_already_done_no_driver_timer_are_unreachable(self):
        # Staged-only completion (quest has no records, finishes with 0 player acts)
        p, t, limits = self.rig(s.World({1: {"records": {}}}))
        ev = cases.evaluate_case(p, {"name": "staged", "quest": 1, "calibrated": True}, t, limits, self.clock.time)
        self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"))
        ok, why = cases.run_case(self.rig(s.World({1: {"records": {}}}))[0], {"name": "staged", "quest": 1}, t, limits, self.clock.time)
        self.assertFalse(ok)
        self.assertIn("staging alone", why)

        for label, world in (
            ("done", s.World({1: {"state": 4}})),
            ("nodrv", s.World({1: one(s.group(AND, s.leaf(2900, 1, 2, 3, 4, 5)))})),
            ("timer", s.World({1: one(s.group(AND, s.leaf(20, 1, 60, 0, 1)))})),
        ):
            p, t, limits = self.rig(world)
            ev = cases.evaluate_case(p, {"name": label, "quest": 1}, t, limits, self.clock.time)
            self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"), label)

    def test_manual_steps_require_actual_action_and_state_change(self):
        self.assertIn("give", cases.SETUP_OPS)
        # Setup-only steps (start/met/settle/bring/tp/give) get no credit
        for steps in (
            [["start", 1], ["settle"]],
            [["start", 1], ["give", 5, 1]],
            [["give", 9, 1]],
            [["start", 1], ["tp", 100, 0, 100], ["bring", 44], ["give", 5, 1], ["settle"]],
        ):
            p, t, limits = self.rig(s.World({1: one(s.leaf(2020, 5, 1, 2))}, creatures={44}))
            ev = cases.evaluate_case(p, {"name": "setup-only", "steps": steps, "expect": {"quest": 1, "state": 4}}, t, limits, self.clock.time)
            self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"), steps)
            self.assertIn("only setup ops", ev["why"], steps)

        # State already matching BEFORE case starts (with a real player act) -> unreachable
        p_done, t_done, l_done = self.rig(s.World({1: {"state": 4}}, creatures={44}, talks={44: 7}))
        ev = cases.evaluate_case(p_done, {"name": "already", "steps": [["talk", 44]], "expect": {"quest": 1, "state": 4}}, t_done, l_done, self.clock.time)
        self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"))
        ok, why = cases.run_case(p_done, {"name": "already", "steps": [["talk", 44]], "expect": {"quest": 1, "state": 4}}, t_done, l_done)
        self.assertFalse(ok)
        self.assertIn("already at state 4", why)

        # State already matching AFTER setup (before first action op) -> unreachable
        p_staged, t_staged, l_staged = self.rig(s.World({1: {"records": {}}}, creatures={44}, talks={44: 7}))
        ev = cases.evaluate_case(
            p_staged,
            {"name": "staged-steps", "steps": [["start", 1], ["settle"], ["talk", 44]], "expect": {"quest": 1, "state": 4}},
            t_staged, l_staged, self.clock.time,
        )
        self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"))
        self.assertIn("before player action", ev["why"])

        # State already matching AFTER give setup (before first action op) -> unreachable
        p_give, t_give, l_give = self.rig(s.World({1: one(s.leaf(2020, 5, 1, 2))}, creatures={44}, talks={44: 7}))
        ev_give = cases.evaluate_case(
            p_give,
            {"name": "give-before-act", "steps": [["start", 1], ["give", 5, 1], ["talk", 44]], "expect": {"quest": 1, "state": 4}},
            t_give, l_give, self.clock.time,
        )
        self.assertEqual((ev_give["verdict"], ev_give["result"]), (report.UNREACHABLE, "failed"))
        self.assertIn("before player action", ev_give["why"])

        # Log line printed ONLY during setup (including give) cannot satisfy expect.log
        w_log = s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
        orig = w_log.call

        def log_on_setup(method, **kw):
            if method == "quest.start":
                w_log.log += "\nSETUP_MARKER\n"
            elif method == "bag.give":
                w_log.log += "\nGIVE_MARKER\n"
            return orig(method, **kw)

        w_log.call = log_on_setup
        p_log, t_log, l_log = self.rig(w_log)
        orig_press = p_log.me.press

        def log_on_press(button, frames=6, settle=0.0):
            if button == "A":
                w_log.log += "\nACTION_MARKER\n"
            return orig_press(button, frames, settle)

        p_log.me.press = log_on_press
        for marker in ("SETUP_MARKER", "GIVE_MARKER"):
            ev_setup_log = cases.evaluate_case(
                p_log,
                {"name": f"setup-{marker}", "steps": [["start", 1], ["give", 5, 1], ["talk", 44]], "expect": {"log": marker}},
                t_log, l_log, self.clock.time,
            )
            self.assertEqual((ev_setup_log["verdict"], ev_setup_log["result"]), (report.FAILED, "failed"), marker)

        ev_act_log = cases.evaluate_case(
            p_log,
            {"name": "act-log", "steps": [["start", 1], ["give", 5, 1], ["talk", 44]], "expect": {"log": "ACTION_MARKER"}},
            t_log, l_log, self.clock.time,
        )
        self.assertEqual((ev_act_log["verdict"], ev_act_log["result"]), (report.OBSERVED, "observed"))
        self.assertIn(["press", "A", 6], p_log.steps)

    def test_alarms_and_stuck_are_failed(self):
        w = s.World({1: one(s.leaf(2020, 5, 1, 2))})
        orig_call = w.call

        def noisy_call(method, **kw):
            if method == "bag.give":
                w.log += "\nwrite-wall VIOLATION during bag.give\n"
            return orig_call(method, **kw)

        w.call = noisy_call
        p, t, limits = self.rig(w)
        ev = cases.evaluate_case(p, {"name": "alarm", "quest": 1}, t, limits, self.clock.time)
        self.assertEqual((ev["verdict"], ev["result"]), (report.FAILED, "failed"))
        self.assertIn("alarms", ev["why"])

        # Steps case with alarm fails
        w2 = s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
        p2, t2, limits2 = self.rig(w2)
        orig_press2 = p2.me.press

        def noisy_press2(button, frames=6, settle=0.0):
            if button == "A":
                w2.log += "\nSTATE ALARM during steps\n"
            return orig_press2(button, frames, settle)

        p2.me.press = noisy_press2
        ev2 = cases.evaluate_case(p2, {"name": "s-alarm", "steps": [["start", 1], ["talk", 44]], "expect": {"quest": 1, "state": 4}}, t2, limits2, self.clock.time)
        self.assertEqual((ev2["verdict"], ev2["result"]), (report.FAILED, "failed"))
        self.assertIn("alarms", ev2["why"])

        # Stuck quest is genuine failure
        w3 = s.World({1: one(s.group(AND, s.leaf(1020, 7)))}, creatures={44})
        p3, t3, limits3 = self.rig(w3, talk_scenes={7: {44}})
        ev3 = cases.evaluate_case(p3, {"name": "stuck", "quest": 1}, t3, limits3, self.clock.time)
        self.assertEqual((ev3["verdict"], ev3["result"]), (report.FAILED, "failed"))

    def test_tool_faults_and_game_gone(self):
        p, t, limits = self.rig(s.World({1: one(s.leaf(2020, 5, 1, 2))}))
        for bad_case in (
            {"name": "empty"},
            {"name": "both", "quest": 1, "steps": [["give", 5, 1]], "expect": {"quest": 1, "state": 4}},
            {"name": "no-steps", "steps": [], "expect": {"quest": 1, "state": 4}},
            {"name": "bad-op", "steps": [["teleport_now", 1]], "expect": {"quest": 1, "state": 4}},
            {"name": "no-expect", "steps": [["give", 5, 1]]},
            {"name": "bad-regex", "steps": [["give", 5, 1]], "expect": {"log": "["}},
            {"name": "both-expect", "steps": [["talk", 44]], "expect": {"log": "hi", "quest": 1, "state": 4}},
            {"name": "bad-arity", "steps": [["talk"]], "expect": {"quest": 1, "state": 4}},
            {"name": "bad-qid", "quest": True},
            {"name": "bad-told", "quest": 1, "told": "yes"},
            {"name": "told-no-mirror", "quest": 1, "told": True},
        ):
            ev = cases.evaluate_case(p, bad_case, t, limits, self.clock.time)
            self.assertEqual((ev["verdict"], ev["result"]), (report.TOOL_FAULT, "failed"), bad_case)

        # Runner internal exception surfaces as tool_fault, not unreachable
        saved_play = cases.runner.play
        self.addCleanup(lambda: setattr(cases.runner, "play", saved_play))
        cases.runner.play = lambda *a, **kw: ok_row(1, verdict=runner.STAGING, reason="the runner failed: ValueError: bad")
        ev = cases.evaluate_case(p, {"name": "runner-exc", "quest": 1}, t, limits, self.clock.time)
        self.assertEqual((ev["verdict"], ev["result"]), (report.TOOL_FAULT, "failed"))

        # GameGone propagates
        cases.runner.play = saved_play
        w_dead = s.World({1: one(s.leaf(2020, 5, 1, 2))})
        w_dead.dead = True
        p_dead, t_dead, l_dead = self.rig(w_dead)
        with self.assertRaises(port.GameGone):
            cases.evaluate_case(p_dead, {"name": "dead", "quest": 1}, t_dead, l_dead, self.clock.time)

    def test_past_record_tracks_per_record_ops_and_rejects_bag_only_record(self):
        # Record 10 uses player talk (press A); record 11 uses server bag grant (give) only.
        def multi_world():
            return s.World(
                {1: {"records": {10: s.group(AND, s.leaf(1020, 7)), 11: s.group(AND, s.leaf(1, 10), s.leaf(2020, 5, 1, 2))}}},
                creatures={44}, talks={44: 7},
            )

        p, t, limits = self.rig(multi_world())
        out = runner.play(p, 1, t, limits, self.clock.time)
        self.assertEqual(out["verdict"], runner.FINISHED)
        self.assertEqual(out["acted_records"], [10, 11])
        by_rec = {a["record"]: a["ops"] for a in out["completed_acts"]}
        self.assertIn("press", by_rec[10])
        self.assertEqual(by_rec[11], ["give", "settle"])

        # past_record=11 must NOT get credit from record 10's press A
        v11, d11 = report.classify_quest(out, past_record=11)
        self.assertEqual((v11, report.coop_result(v11)), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", d11)

        # past_record=10 genuinely ran press A -> observed; full quest ended on setup give -> unreachable
        self.assertEqual(report.classify_quest(out, past_record=10)[0], report.OBSERVED)
        v_full, d_full = report.classify_quest(out)
        self.assertEqual((v_full, report.coop_result(v_full)), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", d_full)

        # End-to-end through cases.evaluate_case
        p2, t2, l2 = self.rig(multi_world())
        ev11 = cases.evaluate_case(p2, {"name": "rec11-bag", "quest": 1, "past_record": 11}, t2, l2, self.clock.time)
        self.assertEqual((ev11["verdict"], ev11["result"]), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", ev11["why"])

        p3, t3, l3 = self.rig(multi_world())
        ev10 = cases.evaluate_case(p3, {"name": "rec10-talk", "quest": 1, "past_record": 10}, t3, l3, self.clock.time)
        self.assertEqual((ev10["verdict"], ev10["result"]), (report.OBSERVED, "observed"))

        p4, t4, l4 = self.rig(multi_world())
        ev_full = cases.evaluate_case(p4, {"name": "full-mixed-give", "quest": 1}, t4, l4, self.clock.time)
        self.assertEqual((ev_full["verdict"], ev_full["result"]), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", ev_full["why"])

        # Closing gate player talk must NOT credit a bag-only record 10
        w_gate = s.World({1: {"records": {10: s.leaf(2020, 5, 1, 2)}, "close": (2, 7)}}, creatures={44}, talks={44: 7})
        p_g, t_g, l_g = self.rig(w_gate)
        out_g = runner.play(p_g, 1, t_g, l_g, self.clock.time)
        self.assertEqual(report.classify_quest(out_g, past_record=10)[0], report.UNREACHABLE)
        self.assertEqual(report.classify_quest(out_g)[0], report.OBSERVED)

        # Queued scene (settle only, no talk/press) gets setup-only unreachable, never observed
        w_q = s.World({1: one(s.leaf(1020, 7))})
        p_q, t_q, l_q = self.rig(w_q, queued_scenes={7})
        orig_settle = p_q.settle
        settles = [0]

        def finish_on_driver_settle():
            settles[0] += 1
            if settles[0] >= 2:   # first settle is staging; second is scene.act()
                w_q.scenes.add(7)
            return orig_settle()

        p_q.settle = finish_on_driver_settle
        out_q = runner.play(p_q, 1, t_q, l_q, self.clock.time)
        self.assertEqual(out_q["passed_records"], [10])
        self.assertEqual(out_q["completed_acts"], [{"driver": "scene", "record": 10, "gate": None, "ops": ["settle"]}])
        self.assertEqual(report.classify_quest(out_q, past_record=10)[0], report.UNREACHABLE)
        self.assertEqual(report.classify_quest(out_q)[0], report.UNREACHABLE)

    def test_failed_driver_action_gets_no_credit(self):
        # Record 10 talk fails with ActError after emitting press A, then an external/bag change finishes the quest.
        w = s.World(
            {1: {"records": {10: s.group(AND, s.leaf(1020, 7)), 11: s.group(AND, s.leaf(2020, 5, 1, 2))}}},
            creatures={44},
        )
        p, t, limits = self.rig(w, talk_scenes={7: {44}})
        orig_give = p.give

        def give_also_unlocks_scene(item, count):
            w.scenes.add(7)
            return orig_give(item, count)

        p.give = give_also_unlocks_scene
        out = runner.play(p, 1, t, limits, self.clock.time)
        self.assertEqual(out["verdict"], runner.FINISHED)
        # press A was emitted during the failed talk, but completed_acts must contain ONLY the succeeded bag act
        self.assertIn(["press", "A", 6], out["steps"])
        self.assertEqual(out["acted_records"], [11])
        self.assertEqual([a["record"] for a in out["completed_acts"]], [11])
        self.assertTrue(report.is_bag_only_evidence(out))

        v_full, d_full = report.classify_quest(out)
        self.assertEqual((v_full, report.coop_result(v_full)), (report.UNREACHABLE, "failed"))
        self.assertIn("limited bag-condition evidence", d_full)
        self.assertEqual(report.classify_quest(out, past_record=10)[0], report.UNREACHABLE)
        self.assertEqual(report.classify_quest(out, past_record=11)[0], report.UNREACHABLE)

        # If every driver act fails with ActError and the quest still finishes externally, neither full nor past_record is observed
        w2 = s.World({1: one(s.leaf(1020, 7))}, creatures={44})
        p2, t2, l2 = self.rig(w2, talk_scenes={7: {44}})
        orig_talk = p2.talk

        def fail_talk_then_external(chara):
            try:
                orig_talk(chara)
            except port.ActError:
                w2.scenes.add(7)
                raise

        p2.talk = fail_talk_then_external
        out2 = runner.play(p2, 1, t2, l2, self.clock.time)
        self.assertEqual(out2["verdict"], runner.FINISHED)
        self.assertEqual(out2["completed_acts"], [])
        self.assertEqual(out2["acted_records"], [])
        self.assertIn(["press", "A", 6], out2["steps"])
        self.assertEqual(report.classify_quest(out2)[0], report.UNREACHABLE)
        self.assertEqual(report.classify_quest(out2, past_record=10)[0], report.UNREACHABLE)

        # A driver that fails once with ActError and then succeeds on retry DOES earn observed
        w3 = s.World({1: one(s.leaf(1020, 7))}, creatures={44})
        p3, t3, l3 = self.rig(w3, talk_scenes={7: {44}})
        calls = [0]
        orig_talk3 = p3.talk

        def flaky_talk(chara):
            calls[0] += 1
            if calls[0] == 2:
                w3.talks[44] = 7
            return orig_talk3(chara)

        p3.talk = flaky_talk
        out3 = runner.play(p3, 1, t3, l3, self.clock.time)
        self.assertEqual(out3["verdict"], runner.FINISHED)
        self.assertEqual(len(out3["completed_acts"]), 1)
        self.assertEqual(out3["completed_acts"][0]["record"], 10)
        self.assertEqual(report.classify_quest(out3)[0], report.OBSERVED)
        self.assertEqual(report.classify_quest(out3, past_record=10)[0], report.OBSERVED)

    def test_manual_steps_do_not_credit_subsequent_setup_after_unrelated_action(self):
        # 1. Unrelated press followed by start reaching expected state 3 -> unreachable
        p, t, limits = self.rig(s.World({1: one(s.leaf(1020, 7))}))
        ev = cases.evaluate_case(
            p, {"name": "press-then-start", "steps": [["press", "B"], ["start", 1]], "expect": {"quest": 1, "state": 3}},
            t, limits, self.clock.time,
        )
        self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"))

        # 2. Unrelated press followed by met reaching expected state 3 -> unreachable
        p_m, t_m, l_m = self.rig(s.World({1: {"state": 2, "list": "to_start", "records": {10: s.leaf(1020, 7)}}}))
        ev_m = cases.evaluate_case(
            p_m, {"name": "press-then-met", "steps": [["press", "B"], ["met", 1]], "expect": {"quest": 1, "state": 3}},
            t_m, l_m, self.clock.time,
        )
        self.assertEqual((ev_m["verdict"], ev_m["result"]), (report.UNREACHABLE, "failed"))

        # 3. Unrelated press or unrelated creature talk followed by bag give reaching state 4 -> unreachable
        for label, steps in (
            ("press-then-give", [["start", 1], ["press", "B"], ["give", 5, 1]]),
            ("unrelated-talk-then-give", [["start", 1], ["talk", 44], ["give", 5, 1]]),
            ("press-give-press", [["start", 1], ["press", "B"], ["give", 5, 1], ["press", "B"]]),
        ):
            p_g, t_g, l_g = self.rig(s.World({1: one(s.leaf(2020, 5, 1, 2))}, creatures={44}, talks={44: 99}))
            ev_g = cases.evaluate_case(
                p_g, {"name": label, "steps": steps, "expect": {"quest": 1, "state": 4}},
                t_g, l_g, self.clock.time,
            )
            self.assertEqual((ev_g["verdict"], ev_g["result"]), (report.UNREACHABLE, "failed"), label)

        # 3b. Earlier action progressing a different record followed by trailing setup give reaching state 4 -> unreachable
        w_prog_give = s.World(
            {1: {"records": {10: s.group(AND, s.leaf(1020, 7)), 11: s.group(AND, s.leaf(1, 10), s.leaf(2020, 5, 1, 2))}}},
            creatures={44}, talks={44: 7},
        )
        p_pg, t_pg, l_pg = self.rig(w_prog_give)
        ev_pg = cases.evaluate_case(
            p_pg, {"name": "prog-talk-then-give", "steps": [["start", 1], ["talk", 44], ["give", 5, 1]], "expect": {"quest": 1, "state": 4}},
            t_pg, l_pg, self.clock.time,
        )
        self.assertEqual(w_prog_give.quests[1]["state"], 4)
        self.assertEqual((ev_pg["verdict"], ev_pg["result"]), (report.UNREACHABLE, "failed"))
        self.assertIn("give", ev_pg["why"])

        # 4. Volatile why timestamps ("ms") or None->0 sampling noise must NOT count as action progress
        w_noise = s.World({1: one(s.leaf(2020, 5, 1, 2))})
        tick_n = [0]
        orig_why = w_noise.why

        def noisy_why(quest, q):
            row = orig_why(quest, q)
            tick_n[0] += 1
            for st in row.get("steps") or []:
                st["condition"]["ms"] = tick_n[0] * 100
                if tick_n[0] == 1:
                    st["condition"]["value"] = None
            return row

        w_noise.why = noisy_why
        p_n, t_n, l_n = self.rig(w_noise)
        ev_n = cases.evaluate_case(
            p_n, {"name": "noise-press-give", "steps": [["start", 1], ["press", "B"], ["give", 5, 1]], "expect": {"quest": 1, "state": 4}},
            t_n, l_n, self.clock.time,
        )
        self.assertEqual((ev_n["verdict"], ev_n["result"]), (report.UNREACHABLE, "failed"))

        # 5. tp setup directly completing a box condition after unrelated press (or even after advancing another record) -> unreachable
        p_tp1, t_tp1, l_tp1 = self.rig(s.World({1: one(s.leaf(3000, 1100, 0, 0, 1102, 1, 1))}))
        ev_tp1 = cases.evaluate_case(
            p_tp1, {"name": "press-then-tp", "steps": [["start", 1], ["press", "B"], ["tp", 7700, 0, 0]], "expect": {"quest": 1, "state": 4}},
            t_tp1, l_tp1, self.clock.time,
        )
        self.assertEqual((ev_tp1["verdict"], ev_tp1["result"]), (report.UNREACHABLE, "failed"))

        w_tp2 = s.World(
            {1: {"records": {10: s.leaf(1020, 7), 11: s.group(AND, s.leaf(1, 10), s.leaf(3000, 1100, 0, 0, 1102, 1, 1))}}},
            creatures={44}, talks={44: 7},
        )
        p_tp2, t_tp2, l_tp2 = self.rig(w_tp2)
        ev_tp2 = cases.evaluate_case(
            p_tp2, {"name": "talk-then-tp", "steps": [["start", 1], ["talk", 44], ["tp", 7700, 0, 0]], "expect": {"quest": 1, "state": 4}},
            t_tp2, l_tp2, self.clock.time,
        )
        self.assertEqual((ev_tp2["verdict"], ev_tp2["result"]), (report.UNREACHABLE, "failed"))

        # 6. Alarm during subsequent setup op after unrelated action still fails (never masked as unreachable)
        w_al = s.World({1: one(s.leaf(2020, 5, 1, 2))})
        orig_al = w_al.call

        def alarm_on_give(method, **kw):
            if method == "bag.give":
                w_al.log += "\nSTATE ALARM during trailing give\n"
            return orig_al(method, **kw)

        w_al.call = alarm_on_give
        p_al, t_al, l_al = self.rig(w_al)
        ev_al = cases.evaluate_case(
            p_al, {"name": "alarm-trailing-give", "steps": [["start", 1], ["press", "B"], ["give", 5, 1]], "expect": {"quest": 1, "state": 4}},
            t_al, l_al, self.clock.time,
        )
        self.assertEqual((ev_al["verdict"], ev_al["result"]), (report.FAILED, "failed"))
        self.assertIn("alarms", ev_al["why"])

        # 7. expect.log must NOT credit log lines emitted by subsequent setup ops or post-setup pause
        w_log = s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
        orig_log_call = w_log.call

        def mark_setup_logs(method, **kw):
            if method == "quest.start":
                w_log.log += "\nTRAIL_START_MARKER\n"
            elif method == "bag.give":
                w_log.log += "\nTRAIL_GIVE_MARKER\n"
            return orig_log_call(method, **kw)

        w_log.call = mark_setup_logs
        p_log, t_log, l_log = self.rig(w_log)
        for label, steps, marker in (
            ("press-then-start-log", [["press", "B"], ["start", 1]], "TRAIL_START_MARKER"),
            ("press-then-give-log", [["start", 1], ["press", "B"], ["give", 5, 1]], "TRAIL_GIVE_MARKER"),
            ("press-give-settle-log", [["start", 1], ["press", "B"], ["give", 5, 1], ["settle"]], "TRAIL_GIVE_MARKER"),
            ("press-give-press-log", [["start", 1], ["press", "B"], ["give", 5, 1], ["press", "B"]], "TRAIL_GIVE_MARKER"),
        ):
            ev_l = cases.evaluate_case(p_log, {"name": label, "steps": steps, "expect": {"log": marker}}, t_log, l_log, self.clock.time)
            self.assertEqual((ev_l["verdict"], ev_l["result"]), (report.FAILED, "failed"), label)

        # Delayed log during final pause after trailing setup op must NOT satisfy expect.log
        w_delay = s.World({1: one(s.leaf(1020, 7))})
        p_del, t_del, l_del = self.rig(w_delay)
        orig_sleep = p_del.sleep

        def delayed_give_log(sec):
            if sec == l_del.pause:
                w_delay.log += "\nDELAYED_SETUP_LOG\n"
            return orig_sleep(sec)

        p_del.sleep = delayed_give_log
        ev_del = cases.evaluate_case(
            p_del, {"name": "delayed-setup-log", "steps": [["start", 1], ["press", "B"], ["give", 5, 1]], "expect": {"log": "DELAYED_SETUP_LOG"}},
            t_del, l_del, self.clock.time,
        )
        self.assertEqual((ev_del["verdict"], ev_del["result"]), (report.FAILED, "failed"))

        # Delayed log during final pause after a real player action DOES satisfy expect.log
        ev_del_act = cases.evaluate_case(
            p_del, {"name": "delayed-act-log", "steps": [["start", 1], ["press", "A"]], "expect": {"log": "DELAYED_SETUP_LOG"}},
            t_del, l_del, self.clock.time,
        )
        self.assertEqual((ev_del_act["verdict"], ev_del_act["result"]), (report.OBSERVED, "observed"))


class ScenarioVerdictAndExitTests(BaseClockTest):
    def _run_scenario(self, world, census_records, census_quests, env_overrides, folder):
        reader = os.path.join(folder, "census.txt")
        with open(reader, "w", encoding="utf-8") as f:
            f.write(s.census_text(census_records, census_quests))
        old_env = dict(os.environ)
        saved_port, saved_play = scenario.CoopPort, scenario.play_all
        try:
            for key in [k for k in os.environ if k.startswith("QUEST_")]:
                del os.environ[key]
            os.environ.update(QUEST_CENSUS=reader, QUEST_OUT=folder)
            os.environ.update(env_overrides)
            scenario.CoopPort = lambda r: port.CoopPort(r, sleep=self.clock.sleep)
            scenario.play_all = lambda *a: saved_play(*a, self.clock.time)
            run = s.Run(world)
            out = scenario.run(run)
            return run, out
        finally:
            os.environ.clear()
            os.environ.update(old_env)
            scenario.CoopPort, scenario.play_all = saved_port, saved_play

    def test_no_driver_already_done_staged_only_fail_coop_exit(self):
        cases_to_check = [
            ("no_driver", s.World({2: one(s.group(AND, s.leaf(2900, 1, 2, 3, 4, 5)))}), report.UNREACHABLE),
            ("already_done", s.World({2: {"state": 4}}), report.UNREACHABLE),
            ("staged_only", s.World({2: {"records": {}}}), report.UNREACHABLE),
            ("bag_only", s.World({2: one(s.leaf(2020, 5, 1, 2))}), report.UNREACHABLE),
            ("stuck", s.World({2: one(s.group(AND, s.leaf(1020, 7)))}, creatures={44}), report.FAILED),
        ]
        for label, world, want_verdict in cases_to_check:
            with self.subTest(label), tempfile.TemporaryDirectory() as folder:
                run, out = self._run_scenario(
                    world, [(500, 10, (1020, 0, 7), [(2010, 44, 7)])], {2: 500},
                    {"QUEST_IDS": "2"}, folder,
                )
                item = run.items["quests"]
                self.assertEqual((item["verdict"], item["result"], out["verdict"]), (want_verdict, "failed", want_verdict))
                if label == "bag_only":
                    self.assertEqual(item["limited_bag_evidence"], [2])
                    self.assertNotIn("finished with player acts", item["why"])
                self.assertFalse(coop_run_ok(run))
                self.assertFalse(coop_run_raw_ok(run))

    def test_observed_batch_not_labelled_passed(self):
        with tempfile.TemporaryDirectory() as folder:
            w = s.World({2: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run, _ = self._run_scenario(w, [(500, 10, (1020, 0, 7), [(2010, 44, 7)])], {2: 500}, {"QUEST_IDS": "2"}, folder)
            item = run.items["quests"]
            self.assertEqual((item["verdict"], item["result"]), (report.OBSERVED, "observed"))
            self.assertEqual(item["limited_bag_evidence"], [])
            self.assertNotIn("calibrated", item)
            self.assertTrue(coop_run_ok(run))

    def test_resume_budget_incomplete_then_complete_then_stale_reused(self):
        with tempfile.TemporaryDirectory() as folder:
            recs = [(500, 10, (1020, 0, 7), [(2010, 44, 7)]), (501, 10, (1020, 0, 7), [(2010, 44, 7)])]
            qmap = {2: 500, 3: 501}

            # Budget smaller than QUEST_SECONDS -> tool_fault, 0 quests run, never green
            w0 = s.World({2: one(s.leaf(1020, 7)), 3: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run0, out0 = self._run_scenario(w0, recs, qmap, {"QUEST_IDS": "2,3", "QUEST_SECONDS": "300", "QUEST_BUDGET": "100"}, folder)
            self.assertEqual((run0.items["quests"]["verdict"], run0.items["quests"]["result"]), (report.TOOL_FAULT, "failed"))
            self.assertEqual((out0["left"], run0.items["quests"]["missing"]), (2, [2, 3]))
            self.assertFalse(coop_run_raw_ok(run0))

            # Budget fits quest 2, then remaining budget < 300s -> unreachable/failed
            w1 = s.World({2: one(s.leaf(1020, 7)), 3: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run1, out1 = self._run_scenario(w1, recs, qmap, {"QUEST_IDS": "2,3", "QUEST_SECONDS": "300", "QUEST_BUDGET": "305"}, folder)
            self.assertEqual((out1["left"], run1.items["quests"]["missing"]), (1, [3]))
            self.assertEqual((run1.items["quests"]["verdict"], run1.items["quests"]["result"]), (report.UNREACHABLE, "failed"))
            self.assertFalse(coop_run_raw_ok(run1))

            # Resume run 2: quest 2 from journal, quest 3 played now -> observed
            w2 = s.World({2: one(s.leaf(1020, 7)), 3: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run2, out2 = self._run_scenario(w2, recs, qmap, {"QUEST_IDS": "2,3", "QUEST_SECONDS": "300", "QUEST_BUDGET": "305"}, folder)
            self.assertEqual((out2["left"], run2.items["quests"]["missing"]), (0, []))
            self.assertEqual((run2.items["quests"]["played"], run2.items["quests"]["resumed"]), (1, 1))
            self.assertEqual((run2.items["quests"]["verdict"], run2.items["quests"]["result"]), (report.OBSERVED, "observed"))
            self.assertTrue(coop_run_ok(run2))

            # Run 3 without QUEST_FRESH=1: all requested IDs already in journal -> 0 played -> unreachable/failed
            w3 = s.World({2: one(s.leaf(1020, 7)), 3: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run3, _ = self._run_scenario(w3, recs, qmap, {"QUEST_IDS": "2,3"}, folder)
            self.assertEqual(run3.items["quests"]["played"], 0)
            self.assertEqual((run3.items["quests"]["verdict"], run3.items["quests"]["result"]), (report.UNREACHABLE, "failed"))
            self.assertFalse(coop_run_raw_ok(run3))

    def test_stale_unrelated_journal_entries_do_not_mask_or_poison(self):
        with tempfile.TemporaryDirectory() as folder:
            book = journal.Journal(folder)
            book.add(ok_row(99))
            book.add(ok_row(98, verdict=runner.STUCK))

            # Requesting quest 2 (ok) ignores stale stuck quest 98
            w = s.World({2: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run, _ = self._run_scenario(w, [(500, 10, (1020, 0, 7), [(2010, 44, 7)])], {2: 500}, {"QUEST_IDS": "2"}, folder)
            self.assertEqual((run.items["quests"]["verdict"], run.items["quests"]["result"]), (report.OBSERVED, "observed"))
            self.assertEqual(run.items["quests"]["counts"], {"finished": 1})
            self.assertEqual(run.items["quests"]["ignored_journal"], 2)

            # Requesting quest 3 (budget too small -> 0 played) is NOT masked by stale ok quest 99
            w2 = s.World({3: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7})
            run2, _ = self._run_scenario(
                w2, [(500, 10, (1020, 0, 7), [(2010, 44, 7)])], {3: 500},
                {"QUEST_IDS": "3", "QUEST_SECONDS": "300", "QUEST_BUDGET": "10"}, folder,
            )
            self.assertEqual((run2.items["quests"]["verdict"], run2.items["quests"]["result"]), (report.TOOL_FAULT, "failed"))
            self.assertEqual(run2.items["quests"]["missing"], [3])
            self.assertFalse(coop_run_raw_ok(run2))

    def test_invalid_ids_and_empty_or_duplicate_cases_are_tool_faults(self):
        with tempfile.TemporaryDirectory() as folder:
            w = s.World({2: one(s.leaf(2020, 5, 1, 2))})
            recs = [(500, 10, (2020, 0, 5, 1, 2), [])]

            for env_ov in (
                {"QUEST_IDS": "2,999"},
                {"QUEST_IDS": ""},
                {"QUEST_IDS": "2", "QUEST_AREA": "1"},
                {"QUEST_IDS": "2", "QUEST_BUDGET": "0"},
                {"QUEST_IDS": "2", "QUEST_SECONDS": "-5"},
            ):
                run, _ = self._run_scenario(w, recs, {2: 500}, env_ov, folder)
                self.assertEqual((run.items["quests"]["verdict"], run.items["quests"]["result"]), (report.TOOL_FAULT, "failed"), env_ov)
                self.assertFalse(coop_run_raw_ok(run))

            for label, payload, extra in (
                ("empty", [], {}),
                ("unmatched", [{"name": "c1", "quest": 2}], {"QUEST_CASE": "missing"}),
                ("dup", [{"name": "dup", "quest": 2}, {"name": "dup", "quest": 2}], {}),
            ):
                path = os.path.join(folder, f"{label}.json")
                with open(path, "w", encoding="utf-8") as f:
                    json.dump(payload, f)
                run, _ = self._run_scenario(w, recs, {2: 500}, {"QUEST_CASES": path, **extra}, folder)
                self.assertEqual((run.items["cases"]["verdict"], run.items["cases"]["result"]), (report.TOOL_FAULT, "failed"), label)
                self.assertFalse(coop_run_raw_ok(run))

    def test_cases_mode_observed_only_even_with_calibrated_and_mixed_failure(self):
        with tempfile.TemporaryDirectory() as folder:
            recs = [(500, 10, (1020, 0, 7), [(2010, 44, 7)])]
            cases_file = os.path.join(folder, "cases.json")

            # Even with calibrated: True in case JSON, result is observed only, never passed
            with open(cases_file, "w", encoding="utf-8") as f:
                json.dump([{"name": "c_cal", "quest": 2, "calibrated": True}], f)
            run, out = self._run_scenario(
                s.World({2: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7}),
                recs, {2: 500}, {"QUEST_CASES": cases_file}, folder,
            )
            self.assertEqual((run.items["c_cal"]["verdict"], run.items["c_cal"]["result"]), (report.OBSERVED, "observed"))
            self.assertEqual(out["verdict"], report.OBSERVED)
            self.assertTrue(coop_run_ok(run))

            # Mixed: one observed + one unreachable (already done) -> coop_run fails
            with open(cases_file, "w", encoding="utf-8") as f:
                json.dump([{"name": "c_ok", "quest": 2}, {"name": "c_done", "quest": 3}], f)
            w_mix = s.World({2: one(s.leaf(1020, 7)), 3: {"state": 4}}, creatures={44}, talks={44: 7})
            run, out = self._run_scenario(w_mix, recs, {2: 500, 3: 500}, {"QUEST_CASES": cases_file}, folder)
            self.assertEqual(run.items["c_ok"]["result"], "observed")
            self.assertEqual((run.items["c_done"]["verdict"], run.items["c_done"]["result"]), (report.UNREACHABLE, "failed"))
            self.assertEqual(out["verdict"], report.UNREACHABLE)
            self.assertFalse(coop_run_raw_ok(run))

    def test_game_gone_records_failed_and_missing_before_reraising(self):
        with tempfile.TemporaryDirectory() as folder:
            w = s.World({2: one(s.leaf(2020, 5, 1, 2)), 3: one(s.leaf(2020, 5, 1, 2))})
            w.dead = True
            recs = [(500, 10, (2020, 0, 5, 1, 2), [])]
            reader = os.path.join(folder, "census.txt")
            with open(reader, "w", encoding="utf-8") as f:
                f.write(s.census_text(recs, {2: 500, 3: 500}))
            old = dict(os.environ)
            self.addCleanup(lambda: (os.environ.clear(), os.environ.update(old)))
            for key in [k for k in os.environ if k.startswith("QUEST_")]:
                del os.environ[key]
            os.environ.update(QUEST_CENSUS=reader, QUEST_OUT=folder, QUEST_IDS="2,3")
            saved_port, saved_play = scenario.CoopPort, scenario.play_all
            self.addCleanup(lambda: (setattr(scenario, "CoopPort", saved_port), setattr(scenario, "play_all", saved_play)))
            scenario.CoopPort = lambda r: port.CoopPort(r, sleep=self.clock.sleep)
            scenario.play_all = lambda *a: saved_play(*a, self.clock.time)
            run = s.Run(w)
            with self.assertRaises(port.GameGone):
                scenario.run(run)
            self.assertEqual((run.items["quests"]["verdict"], run.items["quests"]["result"]), (report.FAILED, "failed"))
            self.assertEqual(run.items["quests"]["missing"], [3])
            self.assertFalse(coop_run_raw_ok(run))


if __name__ == "__main__":
    unittest.main()
