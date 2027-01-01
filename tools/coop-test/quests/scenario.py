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

from quests import cases, census, journal, report, runner   # noqa: E402
from quests.port import CoopPort, GameGone, common          # noqa: E402
from quests.tables import Tables                            # noqa: E402


class _ToolFault(Exception):
    pass


def pick(text, data):
    """"all", or numbers and ranges: "15,75,330-340". Quests the data does not have are left out."""
    cleaned = str(text).strip()
    if cleaned == "all":
        return sorted(data.quests)
    return [q for q in report.parse_ids(cleaned) if q in data.quests] if cleaned else []


def play_all(port, ids, tables, book, limits, budget, clock=None):
    """Plays what the journal does not have yet while a whole quest still fits the budget. Returns how many are left."""
    clock = clock or time.time
    todo, end = [q for q in dict.fromkeys(ids) if q not in book.results], clock() + budget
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


def _load_cases(env):
    try:
        with open(env["QUEST_CASES"], encoding="utf-8") as f:
            loaded = json.load(f)
    except (OSError, ValueError) as e:
        raise _ToolFault(f"could not read QUEST_CASES: {e}") from e
    if not isinstance(loaded, list):
        raise _ToolFault("QUEST_CASES must be a JSON list")

    names, dupes = set(), []
    for i, c in enumerate(loaded):
        if not isinstance(c, dict) or not isinstance(c.get("name"), str) or not c["name"].strip():
            raise _ToolFault(f"QUEST_CASES entry #{i} is missing a non-empty string 'name'")
        if c["name"] in names and c["name"] not in dupes:
            dupes.append(c["name"])
        names.add(c["name"])
    if dupes:
        raise _ToolFault(f"duplicate case names in QUEST_CASES: {dupes}")

    wanted = [c for c in loaded if c["name"] == env["QUEST_CASE"]] if "QUEST_CASE" in env else loaded
    if not wanted:
        raise _ToolFault(f"QUEST_CASE {env['QUEST_CASE']!r} matched no case" if "QUEST_CASE" in env else "QUEST_CASES contains 0 cases")
    return wanted


def _run_cases(run, env, tables, limits):
    try:
        wanted = _load_cases(env)
    except _ToolFault as e:
        run.items["cases"] = report.outcome(report.TOOL_FAULT, str(e))
        return {"verdict": report.TOOL_FAULT, "cases": 0}

    port = CoopPort(run)
    common.settle(run.players[0])   # the talks of a join start late
    verdicts, counts = [], {}
    for case in wanted:
        try:
            ev = cases.evaluate_case(port, case, tables, limits)
        except GameGone as e:
            run.items[case["name"]] = report.outcome(report.FAILED, f"crashed the run: {e}")
            raise
        run.items[case["name"]] = ev
        verdicts.append(ev["verdict"])
        counts[ev["verdict"]] = counts.get(ev["verdict"], 0) + 1
        print(case["name"], ev, flush=True)
    return {"verdict": report.worst_verdict(verdicts), "verdict_counts": counts, "cases": len(wanted)}


def _pos_float(env, key, default):
    try:
        value = float(env.get(key, default))
    except ValueError as e:
        raise _ToolFault(f"invalid {key}: {e}") from e
    if value <= 0:
        raise _ToolFault(f"{key} must be positive")
    return value


def run(run):
    env = os.environ
    try:
        if not getattr(run, "players", None):
            raise _ToolFault("no joined player in run")
        data = census.load(env["QUEST_CENSUS"], env.get("QUEST_ROWS"))
        tables = Tables.load(data, env.get("QUEST_TABLES"), env.get("QUEST_REQUESTS"))
        limits = runner.Limits(quest=_pos_float(env, "QUEST_SECONDS", 300), step=_pos_float(env, "QUEST_STEP_SECONDS", 25))
        if env.get("QUEST_CASES"):
            return _run_cases(run, env, tables, limits)

        ids_text = env.get("QUEST_IDS", "all")
        try:
            ids = pick(ids_text, data)
        except ValueError as e:
            raise _ToolFault(f"invalid QUEST_IDS {ids_text!r}: {e}") from e
        unknown = list(dict.fromkeys(
            int(p) for p in (s.strip() for s in str(ids_text).split(","))
            if p and p != "all" and "-" not in p and int(p) not in data.quests
        ))
        if env.get("QUEST_AREA"):   # the quest row's area byte; 10: the added content, which has no area of its own
            try:
                area = int(env["QUEST_AREA"])
            except ValueError as e:
                raise _ToolFault(f"invalid QUEST_AREA {env['QUEST_AREA']!r}: {e}") from e
            if not data.areas:
                raise _ToolFault("QUEST_AREA requires QUEST_ROWS")
            ids = [i for i in ids if data.areas.get(i) == area]
        if unknown:
            raise _ToolFault(f"unknown requested quest IDs: {unknown}")
        if not ids:
            raise _ToolFault(f"no requested quests in area {env['QUEST_AREA']}" if env.get("QUEST_AREA") else "QUEST_IDS names no quest of the data")
        budget = _pos_float(env, "QUEST_BUDGET", 1650)
    except _ToolFault as e:
        run.items["quests"] = report.outcome(report.TOOL_FAULT, str(e))
        return {"left": 0, "changes": [], "verdict": report.TOOL_FAULT}

    port = CoopPort(run)
    common.settle(run.players[0])   # the talks of a join start late
    out = env.get("QUEST_OUT") or os.path.join(_here, "..", "..", "..", "work", "quest-run")
    book = journal.Journal(out, fresh=env.get("QUEST_FRESH") == "1")
    already, todo_before = [q for q in ids if q in book.results], [q for q in ids if q not in book.results]
    budget_too_small = bool(todo_before) and budget < limits.quest
    left = None
    try:   # coop_run ends the game's programs after NXRT_BOOT_MAX_SECONDS (1800), so stop before that and go on next time
        left = play_all(port, ids, tables, book, limits, budget)
    finally:
        rows = [book.results[q] for q in ids if q in book.results]
        played = [q for q in todo_before if q in book.results]
        missing_count = sum(1 for q in ids if q not in book.results)
        effective_left = missing_count if left is None else max(left, missing_count)
        summary = report.summarize_quests(
            list(book.results.values()), requested=ids, played=played, resumed=already,
            left=effective_left, budget_too_small=budget_too_small,
        )
        summary["results"] = book.folder
        run.items["quests"] = summary
    previous = os.path.join(book.folder, "previous.json")
    changes = []
    if os.path.exists(previous):
        with open(previous, encoding="utf-8") as f:
            changes = journal.compare(json.load(f), rows)
        print("\n".join(["changes since the last run:", *changes]), flush=True)
    return {"left": effective_left, "changes": changes, "verdict": summary["verdict"]}
