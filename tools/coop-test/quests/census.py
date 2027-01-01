# SPDX-License-Identifier: GPL-3.0-or-later
"""The quest data, read at run time from the player's own dump by a reader outside this repository (README.md, QUEST_CENSUS).

The reader prints the widths of the condition kinds, one line per record, and which content file each quest has. Only that
text is parsed here; where the game keeps the data is the reader's business."""
from __future__ import annotations

import ast
import csv
import io
import os
import subprocess
import sys
from dataclasses import dataclass, field

AND, OR = 99998, 99999
CMD_SCENE_QUEUED, CMD_TALK_SET = 2000, 2010


@dataclass
class Leaf:
    kind: int
    args: list
    invert: int = 0


@dataclass
class Record:
    file: int
    id: int
    condition: object   # Leaf, or ("and" | "or", [children])
    commands: list


@dataclass
class Census:
    quests: dict = field(default_factory=dict)    # quest -> content file
    records: dict = field(default_factory=dict)   # content file -> [Record]
    gates: dict = field(default_factory=dict)     # quest -> {"ready": (type, args), "close": (type, args)}
    areas: dict = field(default_factory=dict)     # quest -> the area byte of its row

    def of(self, quest):
        return self.records.get(self.quests.get(quest), [])

    def scene_sources(self):
        """scene -> creatures a command hands it to; and the scenes a command starts by itself."""
        talk, queued = {}, set()
        for records in self.records.values():
            for r in records:
                for c in r.commands:
                    if c[0] == CMD_TALK_SET and len(c) >= 3:
                        talk.setdefault(c[2], set()).add(c[1])
                    elif c[0] == CMD_SCENE_QUEUED and len(c) >= 2:
                        queued.add(c[1])
        return talk, queued


def signed16(word):
    return word - 0x10000 if word & 0x8000 else word


def signed(word):
    return word - 0x100000000 if word & 0x80000000 else word


def tree(words, widths, at=0):
    """One condition of the word list from `at`: (node, next)."""
    kind, invert = words[at], words[at + 1]
    if kind in (AND, OR):
        count, size = words[at + 2], words[at + 3]
        p, children = at + 4, []
        for _ in range(count):
            child, p = tree(words, widths, p)
            children.append(child)
        if p != at + 4 + size:
            raise ValueError(f"group of {size} words ends at {p - at - 4}")
        return ("and" if kind == AND else "or", children), p
    end = at + 2 + widths[kind]
    if end > len(words):
        raise ValueError(f"condition {kind} is cut short")
    return Leaf(kind, [signed(w) for w in words[at + 2:end]], invert), end


def parse(text):
    """The reader's output with --map --records."""
    out, widths, mapping, want_widths = Census(), {}, False, False
    for line in text.splitlines():
        if want_widths:
            widths = {int(k): int(v) for k, v in (p.split(":") for p in line.split())}
            want_widths = False
        elif line.startswith("conditions native id:argument_count"):
            want_widths = True
        elif line.startswith("quest,content,file,records"):
            mapping = True
        elif mapping and line.count(",") == 3 and line.split(",")[0].isdigit():
            quest, _, file, _ = map(int, line.split(","))
            out.quests[quest] = file
        elif " condition tree " in line:
            mapping = False
            head, rest = line.split(" condition tree ", 1)
            cond, commands = rest.split(" commands ", 1)
            file, record = map(int, head.split())
            words = ast.literal_eval(cond)
            node = tree(words, widths)[0] if words else ("and", [])
            out.records.setdefault(file, []).append(Record(file, record, node, ast.literal_eval(commands)))
    if not out.quests or not out.records:
        raise ValueError("the quest reader printed no quest map or no records")
    return out


def parse_rows(text, census):
    """CSV: quest,ready,r0..r6,close,c0..c6[,area]: the conditions of the quest's own row."""
    for row in csv.DictReader(io.StringIO(text)):
        if row.get("area"):
            census.areas[int(row["quest"])] = int(row["area"])
        census.gates[int(row["quest"])] = {
            "ready": (int(row["ready"]), [signed16(int(row[f"r{i}"])) for i in range(7)]),
            "close": (int(row["close"]), [signed16(int(row[f"c{i}"])) for i in range(7)])}


def _text(path, *options):
    path = os.path.abspath(path)
    if not path.endswith(".py"):
        with open(path, encoding="utf-8") as f:
            return f.read()
    done = subprocess.run([sys.executable, "-B", path, *options], cwd=os.path.dirname(os.path.dirname(path)),
                          capture_output=True, text=True, encoding="utf-8", errors="replace")
    if done.returncode:
        raise RuntimeError(f"{os.path.basename(path)} failed: {done.stderr[-600:]}")
    return done.stdout


def load(census_path, rows_path=None):
    """census_path: the reader (a .py, run) or its saved output; rows_path likewise, optional (coverage only)."""
    census = parse(_text(census_path, "--map", "--records"))
    if rows_path:
        parse_rows(_text(rows_path), census)
    return census
