#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Without a game: which quests the drivers can open, and what changed between two result files.

  python tools/coop-test/quests/report.py coverage --census <reader or its output> --rows <file> [--tables file.json]
  python tools/coop-test/quests/report.py compare before/results.json after/results.json
  python tools/coop-test/quests/report.py table results.json"""
from __future__ import annotations

import argparse
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from quests import census, drivers, journal, trace   # noqa: E402
from quests.tables import Tables                     # noqa: E402


def options(node, tables):
    """The sets of drivers that would open a condition tree of the data: a list of frozensets, empty when none can.
    What the quest's own records bring about needs none."""
    if isinstance(node, tuple):
        how, children = node
        if how == "or":
            return [o for c in children for o in options(c, tables)]
        out = [frozenset()]
        for c in children:
            out = list({a | b for a in out for b in options(c, tables)})[:32]
        return out
    if node.kind in trace.OWN or node.invert:
        return [frozenset()]
    want = trace.Want(node.kind, node.args)
    return [] if drivers.missing(want, tables) else [frozenset([drivers.name(want)])]


def coverage(data, tables):
    """Per quest: the cheapest set of drivers for all its records and its closing condition, or None; and the drivers it touches."""
    need, touch = {}, {}
    for quest in sorted(data.quests):
        parts = [r.condition for r in data.of(quest)]
        kind, args = data.gates.get(quest, {}).get("close", (0, []))
        total, used = frozenset(), set()
        for part in parts:
            found = options(part, tables)
            total = None if total is None or not found else total | min(found, key=len)
            used |= set().union(*found) if found else set()
        if kind:
            want = trace.Want(None, args, gate=kind)
            if drivers.missing(want, tables):
                # a closing condition without a driver may still close through the records (a request they carry)
                total = None
            else:
                used.add(drivers.name(want))
                total = None if total is None else total | {drivers.name(want)}
        need[quest], touch[quest] = total, used
    return need, touch


def coverage_text(data, tables):
    need, touch = coverage(data, tables)
    lines = [f"{len(need)} quests, {sum(1 for q in data.quests if not data.of(q))} without records",
             f"{sum(1 for s in need.values() if s is not None and not s)} need no act of a player",
             "", "driver, quests that use it, quests whose records and closing condition all have a driver (with those above it)"]
    have = set()
    left = sorted({d for s in touch.values() for d in s})

    def open_with(s):
        return sum(1 for n in need.values() if n is not None and n <= s)
    while left:
        best = max(left, key=lambda d: (open_with(have | {d}), sum(1 for t in touch.values() if d in t)))
        left.remove(best)
        have.add(best)
        lines.append(f"{best}, {sum(1 for t in touch.values() if best in t)}, {open_with(have)}")
    blocked = {}
    for quest, total in need.items():
        if total is not None:
            continue
        reasons = set()
        kind, args = data.gates.get(quest, {}).get("close", (0, []))
        if kind and drivers.missing(trace.Want(None, args, gate=kind), tables):
            reasons.add(f"row {kind}")
        stack = [r.condition for r in data.of(quest)]
        while stack:
            node = stack.pop()
            if isinstance(node, tuple):
                stack += node[1]
            elif node.kind not in trace.OWN and not node.invert and drivers.missing(trace.Want(node.kind, node.args), tables):
                reasons.add(str(node.kind))
        for r in reasons:
            blocked[r] = blocked.get(r, 0) + 1
    lines += ["", "what keeps quests closed (condition or row type: quests)",
              ", ".join(f"{k}: {v}" for k, v in sorted(blocked.items(), key=lambda kv: -kv[1])[:20])]
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description="The quest runner's reports that need no game.")
    sub = ap.add_subparsers(dest="command", required=True)
    c = sub.add_parser("coverage")
    c.add_argument("--census", default=os.environ.get("QUEST_CENSUS"), required=not os.environ.get("QUEST_CENSUS"))
    c.add_argument("--rows", default=os.environ.get("QUEST_ROWS"))
    c.add_argument("--tables", default=os.environ.get("QUEST_TABLES"))
    c.add_argument("--requests", default=os.environ.get("QUEST_REQUESTS"))
    c = sub.add_parser("compare")
    c.add_argument("before")
    c.add_argument("after")
    sub.add_parser("table").add_argument("results")
    a = ap.parse_args()

    def read(path):
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    if a.command == "coverage":
        data = census.load(a.census, a.rows)
        print(coverage_text(data, Tables.load(data, a.tables, a.requests)))
    elif a.command == "compare":
        print("\n".join(journal.compare(read(a.before), read(a.after))) or "no changes")
    else:
        print(journal.table(read(a.results)), end="")


if __name__ == "__main__":
    main()
