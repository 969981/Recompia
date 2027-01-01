# SPDX-License-Identifier: GPL-3.0-or-later
"""What the live `quest.why` answer of the server says is still open."""
from __future__ import annotations

from dataclasses import dataclass

AND, OR = 99998, 99999
# These become true through the quest's own records (a record ran, its flag, timer or variables), never by an act of its own.
OWN = (1, 10, 20, 30, 31)
TIMER = 20


@dataclass
class Want:
    kind: int | None
    args: list
    invert: int = 0
    record: int | None = None
    gate: int | None = None
    node: dict | None = None

    def key(self):
        return (self.record, self.kind, self.gate, tuple(self.args))


def signed16(word):
    return word - 0x10000 if word & 0x8000 else word


def first_false(row):
    """(record, leaf) of the first open record that has a false condition, whatever kind it is."""
    for step in row.get("steps") or []:
        stack = [step.get("condition") or {}]
        while stack:
            node = stack.pop(0)
            if "children" in node:
                stack[:0] = node["children"]
            elif node and held(node) is False:
                return step["record"], node
    return None


def timer(row):
    """The longest time, in seconds, a false record timer of the open records asks for (kind 20: id, minutes, seconds, operator)."""
    longest = 0
    for step in row.get("steps") or []:
        stack = [step.get("condition") or {}]
        while stack:
            node = stack.pop()
            stack += node.get("children", [])
            if node.get("kind") == TIMER and held(node) is False:
                longest = max(longest, node["args"][1] * 60 + node["args"][2])
    return longest


def held(node):
    """True, False, or None when the game has not asked."""
    return None if node.get("value") is None else bool(node["value"])


def wants(node, record, can):
    """The leaves to act on to make `node` true, or None when the record is not ready: it waits for its own records, or one of
    its conditions would have to be undone. `can(want)` says whether a driver takes a leaf."""
    if held(node):
        return []
    if "children" not in node:
        want = Want(node["kind"], node.get("args", []), node.get("invert", 0), record, node=node)
        if held(node) is False and (node["kind"] in OWN or node.get("invert")):
            return None
        return [] if node["kind"] in OWN else [want]
    children = node["children"]
    if node["kind"] == OR:
        if any(held(c) for c in children):
            return []
        options = [w for w in (wants(c, record, can) for c in children) if w]
        if not options:
            return None if children and all(wants(c, record, can) is None for c in children) else []
        return next((o for o in options if all(can(w) for w in o)), options[0])
    false, unasked = [], []
    for child in children:
        found = wants(child, record, can)
        if found is None:
            return None
        (false if held(child) is False else unasked).extend(found)
    return false or unasked   # what was never asked only matters once nothing is false


def open_wants(row, can):
    """(wants of the open records, wants of the quest row's own condition)."""
    out = []
    for step in row.get("steps") or []:
        condition = step.get("condition")
        if not condition:
            continue
        if "error" in condition:
            out.append(Want(-1, [], record=step["record"], node=condition))
            continue
        out.extend(wants(condition, step["record"], can) or [])
    start = row.get("state") != 3
    gates = [Want(None, [signed16(a) for a in g["raw16"]], gate=g["type"], node=g) for g in row.get("gates", [])
             if g.get("type") and bool(g.get("start")) == start and not g.get("met")]
    return out, gates


def signature(row):
    """Changes exactly when the quest moved."""
    return (row.get("state"), row.get("flag"),
            tuple((s["record"], s.get("state"), s.get("phase"), s.get("runs")) for s in row.get("steps") or []))


def reason(want):
    """The trace's own words about one condition."""
    node = want.node or {}
    keys = ("value", "raw", "acting", "askedMask", "yesMask", "talk", "sceneEnd", "sceneRequest", "eventEnd", "met", "noticeOnly", "reason", "error")
    return ", ".join(f"{k}={node[k]}" for k in keys if k in node)
