# SPDX-License-Identifier: GPL-3.0-or-later
"""Results on disk, so a run can stop or die and the next one goes on: journal.jsonl (appended), results.json and table.txt
(rewritten after every quest), previous.json (the last complete run, to compare with)."""
from __future__ import annotations

import json
import os

from .runner import CRASHED

KEYS = ("verdict", "record", "kind", "untold")   # what makes two results different


class Journal:
    def __init__(self, folder, fresh=False):
        self.folder = os.path.abspath(folder)
        os.makedirs(self.folder, exist_ok=True)
        self.path = os.path.join(self.folder, "journal.jsonl")
        if fresh and os.path.exists(self.path):
            results = os.path.join(self.folder, "results.json")
            if os.path.exists(results):
                os.replace(results, os.path.join(self.folder, "previous.json"))
            os.remove(self.path)
        self.results, started = {}, set()
        if os.path.exists(self.path):
            with open(self.path, encoding="utf-8") as f:
                for line in f:
                    try:
                        e = json.loads(line)
                    except ValueError:   # cut off by the crash
                        continue
                    if "started" in e:
                        started.add(e["started"])
                    else:
                        self.results[e["quest"]] = e
        for quest in sorted(started - set(self.results)):
            self.add({"quest": quest, "verdict": CRASHED, "record": None, "kind": None, "reason": "the run ended in this quest"})

    def _append(self, entry):
        with open(self.path, "a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(entry) + "\n")

    def starting(self, quest):
        self._append({"started": quest})

    def add(self, result):
        self.results[result["quest"]] = result
        self._append(result)
        rows = [self.results[q] for q in sorted(self.results)]
        _write(os.path.join(self.folder, "results.json"), json.dumps(rows, indent=1))
        _write(os.path.join(self.folder, "table.txt"), table(rows))


def _write(path, text):
    with open(path + ".new", "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    os.replace(path + ".new", path)


def counts(rows):
    out = {}
    for r in rows:
        out[r["verdict"]] = out.get(r["verdict"], 0) + 1
    return out


def table(rows):
    lines = [", ".join(f"{k}: {v}" for k, v in sorted(counts(rows).items())), "", f"{'quest':>5}  {'verdict':<15} {'record':>6} {'kind':>7}  reason"]
    for r in rows:
        extra = f" [player not told: {', '.join(r['untold'])}]" if r.get("untold") else ""
        extra += f" [{len(r['alarms'])} alarm lines]" if r.get("alarms") else ""
        lines.append(f"{r['quest']:>5}  {r['verdict']:<15} {str(r.get('record') or ''):>6} {str(r.get('kind') or ''):>7}  {r.get('reason', '')[:110]}{extra}")
    return "\n".join(lines) + "\n"


def compare(before, after):
    """Only what changed, one line each. Quests only one side played are left out, and counted."""
    old, new = {r["quest"]: r for r in before}, {r["quest"]: r for r in after}

    def say(r):
        out = r["verdict"]
        if r.get("record") is not None or r.get("kind") is not None:
            out += f" (record {r.get('record')}, kind {r.get('kind')})"
        return out + (f", player not told: {r['untold']}" if r.get("untold") else "")
    lines = [f"quest {q}: {say(old[q])} -> {say(new[q])}" for q in sorted(old.keys() & new.keys())
             if any(old[q].get(k) != new[q].get(k) for k in KEYS)]
    alone = len(old.keys() ^ new.keys())
    return lines + ([f"({alone} quests are in one of the two only)"] if alone else [])
