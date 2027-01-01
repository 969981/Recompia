# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of the runner without a game: python -m unittest discover -s tools/coop-test/quests -t tools/coop-test"""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from quests import cases, census, drivers, journal, port, report, runner, scenario, stand_in as s, trace   # noqa: E402
from quests.tables import Tables   # noqa: E402

AND, OR = s.AND, s.OR


class Base(unittest.TestCase):
    @staticmethod
    def _stand_in_eat(run, p, slot, item):
        run.server.call("bag.give", slot=slot, item=item, count=2)
        p.bag(True)
        p.press("A")

    def setUp(self):
        self.clock = s.Clock()
        saved = port.common.time, port.meal_move.time, port.time, port.meal_move.eat
        port.common.time = port.meal_move.time = port.time = self.clock
        port.meal_move.eat = self._stand_in_eat
        self.addCleanup(
            lambda: (
                setattr(port.common, "time", saved[0]),
                setattr(port.meal_move, "time", saved[1]),
                setattr(port, "time", saved[2]),
                setattr(port.meal_move, "eat", saved[3]),
            )
        )

    def rig(self, world, **tables):
        t = Tables(talk_scenes={scene: {c} for c, scene in world.talks.items()})
        for k, v in tables.items():
            setattr(t, k, v)
        return port.CoopPort(s.Run(world), sleep=self.clock.sleep), t, runner.Limits()

    def play(self, world, quest=1, **tables):
        p, t, limits = self.rig(world, **tables)
        return runner.play(p, quest, t, limits, self.clock.time)


def one(tree, **more):
    return dict({"records": {10: tree}}, **more)


class Requests(unittest.TestCase):
    def leaf(self, gate, *args):
        return trace.Want(None, list(args), gate=gate)

    def test_which_requests_have_a_way(self):
        t = Tables(requests={1: {"kind": 1, "charas": [44], "item": 5, "count": 3}, 2: {"kind": 8, "charas": [44], "item": 0, "count": 1}})
        got = [drivers.missing(self.leaf(g, r), t) is None for g, r in ((19, 1), (1, 1), (19, 2), (1, 2), (1, 9))]
        self.assertEqual(got, [True, True, True, False, False])

    def test_reporting_has_the_items_first_and_talks_twice(self):
        done = []

        class Port:
            has = staticmethod(lambda c: c == 45)
            count = staticmethod(lambda item: 1)
            give = staticmethod(lambda item, n: done.append(("give", item, n)))
            talk = staticmethod(lambda c: done.append(("talk", c)))
            settle = staticmethod(lambda: True)

        t = Tables(requests={1: {"kind": 1, "charas": [44, 45], "item": 5, "count": 3}})
        drivers.find(self.leaf(1, 1)).act(Port, self.leaf(1, 1), t)
        self.assertEqual(done, [("give", 5, 2), ("talk", 45), ("talk", 45)])


class Data(unittest.TestCase):
    def test_reader_output(self):
        words = (AND, 0, 2, 15, OR, 0, 1, 3, 1020, 0, 7, 3000, 0, 4294967295, 0, 0, 5, 1, 1)
        data = census.parse(s.census_text([(500, 3, words, [(2010, 44, 7)]), (500, 4, (), [(2000, 9)])], {1: 500}))
        how, (either, box) = data.of(1)[0].condition
        self.assertEqual((how, either[0], either[1][0].args), ("and", "or", [7]))
        self.assertEqual(box.args, [-1, 0, 0, 5, 1, 1])
        self.assertEqual(data.scene_sources(), ({7: {44}}, {9}))
        census.parse_rows("quest,ready,r0,r1,r2,r3,r4,r5,r6,close,c0,c1,c2,c3,c4,c5,c6\n1,0,0,0,0,0,0,0,0,2,7,0,0,0,0,0,0\n", data)
        self.assertEqual(data.gates[1]["close"], (2, [7, 0, 0, 0, 0, 0, 0]))
        need, touch = report.coverage(data, Tables.load(data))
        self.assertEqual((need[1], touch[1]), (frozenset({"scene", "box"}), {"scene", "box"}))

    def test_wants(self):
        def n(kind, value, *a, **k):
            return dict(s.leaf(kind, *a, **k), value=value)
        all_of = lambda *c: {"kind": AND, "value": 0, "children": list(c)}
        any_of = lambda *c: {"kind": OR, "value": 0, "children": list(c)}
        can = lambda w: w.kind != 999
        got = lambda node: trace.wants(node, 1, can)
        self.assertIsNone(got(all_of(n(1, 0, 3), n(1020, 0, 7))), "waits for its own record")
        self.assertIsNone(got(all_of(n(2200, 0, 20, invert=1), n(1020, 0, 7))), "would have to be undone")
        self.assertEqual([w.kind for w in got(all_of(n(1, 1, 3), n(1020, 0, 7), n(2020, None, 1, 1, 2)))], [1020])
        self.assertEqual([w.kind for w in got(any_of(n(999, 0), n(1020, 0, 7)))], [1020], "the alternative a driver takes")
        self.assertEqual(got(any_of(n(999, 0), n(1020, 1, 7))), [])

    def test_compare_lists_only_changes(self):
        a = [{"quest": 1, "verdict": "finished"}, {"quest": 2, "verdict": "stuck", "record": 3, "kind": 1020}, {"quest": 3, "verdict": "finished"}]
        b = [{"quest": 1, "verdict": "finished", "seconds": 9}, {"quest": 2, "verdict": "finished"}]
        self.assertEqual(journal.compare(a, b), ["quest 2: stuck (record 3, kind 1020) -> finished", "(1 quests are in one of the two only)"])


class Play(Base):
    def test_finishes_by_play(self):
        w = s.World({1: {"records": {10: s.group(AND, s.leaf(1020, 7)), 11: s.group(AND, s.leaf(1, 10), s.leaf(2020, 5, 3, 2)),
                                     12: s.group(AND, s.leaf(1, 11), s.leaf(3000, 1100, 0, 0, 1102, 1, 1))}, "close": (2, 7)}},
                    creatures={44}, talks={44: 7})
        out = self.play(w)
        self.assertEqual((out["verdict"], out["passed_records"][:2]), ("finished", [10, 11]), out)
        self.assertEqual([x[0] for x in out["steps"] if x[0] in ("bring", "give", "walk")], ["bring", "give", "walk"])

    def test_no_driver_is_never_passed(self):
        w = s.World({1: one(s.group(AND, s.leaf(2900, 1, 2, 3, 4, 5)))})
        out = self.play(w)
        self.assertEqual((out["verdict"], out["record"], out["kind"]), ("no driver", 10, 2900), out)
        self.assertEqual(w.quests[1]["state"], 3)

    def test_stuck_when_the_game_does_not_take_it(self):
        w = s.World({1: one(s.group(AND, s.leaf(1020, 7)))}, creatures={44})   # the talk gives nothing
        out = self.play(w, talk_scenes={7: {44}})
        self.assertEqual((out["verdict"], out["record"], out["kind"]), ("stuck", 10, 1020), out)
        self.assertIn("brought up nothing", out["reason"])

    def test_meal_move_the_server_does_not_learn(self):
        quest = {1: one(s.group(AND, s.leaf(2200, 20)))}
        out = self.play(s.World(quest))
        self.assertEqual((out["verdict"], out["record"], out["kind"]), ("stuck", 10, 2200), out)
        out = self.play(s.World({1: one(s.group(AND, s.leaf(2200, 20)))}, learns={22: 20}))
        self.assertEqual(out["verdict"], "finished", out)

    def test_staging(self):
        self.assertEqual(self.play(s.World({1: {"state": 4}}))["verdict"], "already done")
        self.assertEqual(self.play(s.World({}))["verdict"], "staging failed")
        out = self.play(s.World({1: one(s.leaf(1020, 7))}, area_quests=set()))
        self.assertEqual(out["verdict"], "staging failed", out)
        out = self.play(s.World({1: one(s.group(AND, s.leaf(3200, 9, 400)))}))   # the creature is elsewhere
        self.assertEqual(out["verdict"], "staging failed", out)

    def test_a_flag_set_and_cleared_within_the_quest_is_seen(self):
        # the server's byte is set while the quest is open and cleared by the very scene that ends it
        w = s.World({1: one(s.group(AND, s.leaf(1020, 7)))}, creatures={44})
        w.flags[4096] = 7
        p, t, limits = self.rig(w, mirror=[{"name": "story flags", "offset": 4096, "count": 1}], talk_scenes={7: {44}})
        passed, why = cases.run_case(p, {"name": "f", "quest": 1, "told": True}, t, limits, self.clock.time)
        self.assertEqual((passed, "story flags" in why), (False, True), why)

    def test_the_steps_of_a_result_replay(self):
        # Mixed run ending in setup give: replay reaches state 4 in the world, but case verdict is unreachable
        def world():
            return s.World({1: {"records": {10: s.group(AND, s.leaf(1020, 7)), 11: s.group(AND, s.leaf(1, 10), s.leaf(2020, 5, 1, 2))}}},
                           creatures={44}, talks={44: 7})
        out = self.play(world())
        w_replay = world()
        p, t, limits = self.rig(w_replay)
        case = {"name": "r", "steps": out["steps"], "expect": {"quest": 1, "state": 4}}
        ev = cases.evaluate_case(p, case, t, limits, self.clock.time)
        self.assertEqual(w_replay.quests[1]["state"], 4)
        self.assertEqual((ev["verdict"], ev["result"]), (report.UNREACHABLE, "failed"), ev)
        self.assertIn("give", ev["why"])

        # Positive replay ending in a real player action: reaches state 4 and earns observed
        def action_world():
            return s.World({1: {"records": {10: s.group(AND, s.leaf(2020, 5, 1, 2)), 11: s.group(AND, s.leaf(1, 10), s.leaf(1020, 7))}}},
                           creatures={44}, talks={44: 7})
        out2 = self.play(action_world())
        w_act = action_world()
        p2, t2, limits2 = self.rig(w_act)
        case2 = {"name": "r-act", "steps": out2["steps"], "expect": {"quest": 1, "state": 4}}
        passed, why = cases.run_case(p2, case2, t2, limits2, self.clock.time)
        self.assertEqual(w_act.quests[1]["state"], 4)
        self.assertTrue(passed, why)

    def test_a_record_that_needed_no_act_proves_nothing(self):
        # the record runs on its own after the first look, as with a seed that already has what it asks
        w = s.World({1: {"records": {10: s.group(AND, s.leaf(1, 11)), 11: s.group(AND, s.leaf(1020, 7))}}}, creatures={44}, talks={44: 7})
        p, t, limits = self.rig(w)
        passed, why = cases.run_case(p, {"name": "v", "quest": 1, "past_record": 10}, t, limits, self.clock.time)
        self.assertEqual((passed, why.startswith("says nothing")), (False, True), why)

    def test_stuck_names_a_record_and_a_timer_is_waited_out(self):
        out = self.play(s.World({1: one(s.group(AND, s.leaf(1, 99), s.leaf(1020, 7)))}))
        self.assertEqual((out["verdict"], out["record"], out["kind"]), ("stuck", 10, 1), out)
        out = self.play(s.World({1: one(s.group(AND, s.leaf(20, 1, 60, 0, 1)))}))
        self.assertEqual(out["verdict"], "waits for a timer", out)

    def test_case_says_nothing_without_a_driver(self):
        p, t, limits = self.rig(s.World({1: one(s.group(AND, s.leaf(2900, 1, 2, 3, 4, 5)))}))
        passed, why = cases.run_case(p, {"name": "n", "quest": 1, "past_record": 10}, t, limits, self.clock.time)
        self.assertEqual((passed, why.startswith("says nothing")), (False, True), why)

    def test_case_record_must_run(self):
        p, t, limits = self.rig(s.World({1: one(s.leaf(2200, 20))}, learns={22: 20}))
        passed, why = cases.run_case(p, {"name": "n", "quest": 1, "past_record": 10}, t, limits, self.clock.time)
        self.assertTrue(passed, why)

    def test_player_not_told_and_case(self):
        w = s.World({1: one(s.leaf(2020, 5, 1, 2))})
        w.save[4096] = "10"
        p, t, limits = self.rig(w, mirror=[{"name": "story flags", "offset": 4096, "count": 1}])
        passed, why = cases.run_case(p, {"name": "m", "quest": 1, "told": True}, t, limits, self.clock.time)
        self.assertEqual((passed, "story flags" in why), (False, True), why)
        ev = cases.evaluate_case(p, {"name": "s", "steps": [["give", 9, 1]], "expect": {"quest": 1, "state": 4}}, t, limits, self.clock.time)
        self.assertEqual((ev["verdict"], ev["why"].startswith("says nothing")), (report.UNREACHABLE, True), ev)
        passed, why = cases.run_case(p, {"name": "s", "steps": [["give", 9, 1]], "expect": {"quest": 1, "state": 4}}, t, limits, self.clock.time)
        self.assertEqual((passed, why.startswith("says nothing")), (False, True), why)
        p2, t2, limits2 = self.rig(s.World({1: one(s.leaf(1020, 7))}, creatures={44}, talks={44: 7}))
        passed, why = cases.run_case(p2, {"name": "s", "steps": [["start", 1], ["talk", 44]], "expect": {"quest": 1, "state": 4}}, t2, limits2, self.clock.time)
        self.assertTrue(passed, why)
        self.assertIn(["press", "A", 6], p2.steps)


class Batch(Base):
    def world(self):
        return s.World({1: one(s.group(AND, s.leaf(2900, 1, 2, 3, 4, 5))), 2: one(s.leaf(2020, 5, 1, 2))})

    def test_a_stuck_quest_does_not_stop_the_rest_and_a_run_resumes(self):
        with tempfile.TemporaryDirectory() as folder:
            p, t, limits = self.rig(self.world())
            book = journal.Journal(folder)
            scenario.play_all(p, [1, 2], t, book, limits, 1e6, self.clock.time)
            self.assertEqual([book.results[q]["verdict"] for q in (1, 2)], ["no driver", "finished"])
            with open(os.path.join(folder, "table.txt"), encoding="utf-8") as f:
                self.assertIn("no driver: 1", f.read())
            book.starting(3)   # the game dies in quest 3
            book = journal.Journal(folder)
            self.assertEqual(book.results[3]["verdict"], "crashed the run")
            self.assertEqual(scenario.play_all(p, [1, 2, 3], t, book, limits, 1e6, self.clock.time), 0)
            fresh = journal.Journal(folder, fresh=True)
            self.assertEqual(fresh.results, {})
            self.assertTrue(os.path.exists(os.path.join(folder, "previous.json")))

    def test_the_game_going_ends_the_run_and_is_written_down(self):
        with tempfile.TemporaryDirectory() as folder:
            w = self.world()
            p, t, limits = self.rig(w)
            w.dead = True
            book = journal.Journal(folder)
            with self.assertRaises(port.GameGone):
                scenario.play_all(p, [2], t, book, limits, 1e6, self.clock.time)
            self.assertEqual(book.results[2]["verdict"], "crashed the run")

    def test_scenario_entry(self):
        with tempfile.TemporaryDirectory() as folder:
            reader = os.path.join(folder, "census.txt")
            with open(reader, "w", encoding="utf-8") as f:
                f.write(s.census_text([(500, 10, (2020, 0, 5, 1, 2), [])], {2: 500}))
            old = dict(os.environ)
            self.addCleanup(lambda: (os.environ.clear(), os.environ.update(old)))
            for key in [k for k in os.environ if k.startswith("QUEST_")]:
                del os.environ[key]
            os.environ.update(QUEST_CENSUS=reader, QUEST_OUT=folder, QUEST_IDS="1-9")
            saved_port, saved_play = scenario.CoopPort, scenario.play_all
            self.addCleanup(lambda: (setattr(scenario, "CoopPort", saved_port), setattr(scenario, "play_all", saved_play)))
            scenario.CoopPort = lambda run: port.CoopPort(run, sleep=self.clock.sleep)
            scenario.play_all = lambda *a: saved_play(*a, self.clock.time)
            run = s.Run(self.world())
            out = scenario.run(run)
            self.assertEqual(out["left"], 0)
            self.assertEqual(run.items["quests"]["counts"], {"finished": 1})
            with open(os.path.join(folder, "results.json"), encoding="utf-8") as f:
                self.assertEqual(json.load(f)[0]["quest"], 2)


if __name__ == "__main__":
    unittest.main()
