# SPDX-License-Identifier: GPL-3.0-or-later
"""The quest runner as a scenario of coop_run.py. It is set up through the environment (README.md):
  python tools/coop-test/coop_run.py --quick --scenario tools/coop-test/quests/scenario.py"""
from __future__ import annotations

import json
import os
import sys
import time

_here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(_here, ".."))

from quests import cases, census, journal, runner   # noqa: E402
from quests.port import CoopPort, GameGone, common  # noqa: E402
from quests.tables import Tables                    # noqa: E402


def pick(text, data):
    """"all", or numbers and ranges: "15,75,330-340". Quests the data does not have are left out."""
    if text == "all":
        return sorted(data.quests)
    out = []
    for part in text.split(","):
        low, _, high = part.partition("-")
        out += [q for q in range(int(low), int(high or low) + 1) if q in data.quests]
    return out


def play_all(port, ids, tables, book, limits, budget, clock=time.time):
    """Plays what the journal does not have yet while a whole quest still fits the budget. Returns how many are left."""
    todo, end = [q for q in ids if q not in book.results], clock() + budget
    for n, quest in enumerate(todo):
        if clock() + limits.quest > end:
            return len(todo) - n
        book.starting(quest)
        try:
            out = runner.play(port, quest, tables, limits, clock)
        except GameGone as e:
            book.add({"quest": quest, "verdict": runner.CRASHED, "record": None, "kind": None, "reason": str(e)[:600]})
            raise
        book.add(out)
        print(f"quest {quest}: {out['verdict']} record={out['record']} kind={out['kind']} ({out['seconds']} s, {len(todo) - n - 1} left)", flush=True)
    return 0


def run(run):
    env = os.environ
    data = census.load(env["QUEST_CENSUS"], env.get("QUEST_ROWS"))
    tables = Tables.load(data, env.get("QUEST_TABLES"), env.get("QUEST_REQUESTS"))
    limits = runner.Limits(quest=float(env.get("QUEST_SECONDS", 300)), step=float(env.get("QUEST_STEP_SECONDS", 25)))
    port = CoopPort(run)
    common.settle(run.players[0])   # the talks of a join start late
    if env.get("QUEST_CASES"):
        with open(env["QUEST_CASES"], encoding="utf-8") as f:
            wanted = [c for c in json.load(f) if env.get("QUEST_CASE") in (None, c["name"])]
        for case in wanted:
            passed, why = cases.run_case(port, case, tables, limits)
            run.items[case["name"]] = {"result": "passed" if passed else "failed", "why": why}
            print(case["name"], run.items[case["name"]], flush=True)
        return {}
    out = env.get("QUEST_OUT") or os.path.join(_here, "..", "..", "..", "work", "quest-run")
    book = journal.Journal(out, fresh=env.get("QUEST_FRESH") == "1")
    ids = pick(env.get("QUEST_IDS", "all"), data)
    if env.get("QUEST_AREA"):   # the quest row's area byte; 10: the added content, which has no area of its own
        ids = [i for i in ids if data.areas.get(i) == int(env["QUEST_AREA"])]
    if not ids:
        raise ValueError("QUEST_IDS names no quest of the data")
    try:   # coop_run ends the game's programs after NXRT_BOOT_MAX_SECONDS (1800), so stop before that and go on next time
        left = play_all(port, ids, tables, book, limits, float(env.get("QUEST_BUDGET", 1650)))
    finally:
        rows = list(book.results.values())
        bad = [r for r in rows if r["verdict"] in (runner.STUCK, runner.CRASHED) or r.get("untold")]
        run.items["quests"] = {"result": "failed" if bad else "passed", "counts": journal.counts(rows), "results": book.folder}
    previous = os.path.join(book.folder, "previous.json")
    changes = []
    if os.path.exists(previous):
        with open(previous, encoding="utf-8") as f:
            changes = journal.compare(json.load(f), rows)
        print("\n".join(["changes since the last run:", *changes]), flush=True)
    return {"left": left, "changes": changes}
