# SPDX-License-Identifier: GPL-3.0-or-later
"""One quest: stage it, do what each open condition asks of a player, and say how far it got.

The save is never written to get on: a condition without a driver stays open and the quest is reported as such."""
from __future__ import annotations

import time
from dataclasses import dataclass

from . import drivers, trace
from .port import ActError, GameGone, SetupError

FINISHED, DONE, STUCK, NO_DRIVER, STAGING, CRASHED = "finished", "already done", "stuck", "no driver", "staging failed", "crashed the run"
WAITS = "waits for a timer"


@dataclass
class Limits:
    stage: float = 20     # for the quest to open
    step: float = 25      # without any movement, after something was done
    idle: float = 8       # without any movement, when nothing could be done
    told: float = 3       # how long a player may differ from the server in the mirror bytes
    quest: float = 300    # in all
    tries: int = 2        # per condition
    acts: int = 40        # per quest
    pause: float = 2.2    # the server's trace is sampled every two seconds


class Quest:
    def __init__(self, port, quest, tables, limits, clock=time.time):
        self.port, self.id, self.tables, self.limits, self.clock = port, quest, tables, limits, clock
        self.seen, self.passed, self.tried, self.acts, self.notes = set(), [], {}, [], []
        self.completed_acts = []
        self.row, self.differing, self.untold = {}, {}, {}

    def mirror(self):
        """Watched all the time: a flag may be set and cleared again while the quest runs."""
        now = self.clock()
        names = self.port.differs(self.tables.mirror) if self.tables.mirror else []
        self.differing = {n: self.differing.get(n, now) for n in names}
        for name, since in self.differing.items():
            if now - since >= self.limits.told:
                open_now = [s["record"] for s in self.row.get("steps") or []]
                self.untold.setdefault(name, open_now[:8])

    def can(self, want):
        return drivers.missing(want, self.tables) is None

    def stage(self):
        """None when the quest is open, else (verdict, reason)."""
        q = self.port.quest(self.id)
        if q["state"] == 4:
            return DONE, "the seed world has it done"
        if not q["list"]:
            if q["state"] == 3:
                return STAGING, "open in the save, but the quest tick waits for no such quest"
            self.port.start(self.id)
        elif q["list"] in ("to_start", "timed"):
            self.port.met(self.id)
        end = self.clock() + self.limits.stage
        while self.port.quest(self.id)["state"] < 3:
            if self.clock() > end:
                return STAGING, f"it did not open within {self.limits.stage:.0f} s"
            self.port.sleep(1)
        return None

    def _see(self, row):
        now = {s["record"] for s in row.get("steps") or []}
        self.passed += sorted((self.seen - now) - set(self.passed))
        self.seen |= now

    def _next(self, records, gates):
        for want in records + gates:
            if self.can(want) and self.tried.get(want.key(), 0) < self.limits.tries:
                return want
        return None

    def play(self):
        end = self.clock() + self.limits.quest
        last, moved, records, gates = None, self.clock(), [], []
        while True:
            self.mirror()
            if set(self.differing) - set(self.untold):   # looked at again before the next act can put it right
                self.port.sleep(self.limits.told)
                self.mirror()
            state = self.port.quest(self.id)["state"]
            if state == 4:
                self.passed += sorted(self.seen - set(self.passed))
                note = "by staging alone: nothing was played" if not self.acts else ("no driver act completed" if not self.completed_acts else "")
                return self._result(FINISHED, note=note)
            row = self.row = self.port.why(self.id)
            self._see(row)
            records, gates = trace.open_wants(row, self.can)
            now = trace.signature(row)
            if now != last:
                last, moved = now, self.clock()
                self.tried = {}   # it moved: what was too early a moment ago may be due now
            unloaded = row.get("steps") is None and row.get("reason", "").startswith("content")
            want = self._next(records, gates) if len(self.acts) < self.limits.acts else None
            if want and self.clock() < end:
                self.tried[want.key()] = self.tried.get(want.key(), 0) + 1
                driver_name = drivers.name(want)
                self.acts.append(f"{driver_name} record={want.record} args={want.args}")
                step_start = len(self.port.steps)
                ok = False
                try:
                    drivers.find(want).act(self.port, want, self.tables)
                    ok = True
                except ActError as e:
                    self.notes.append(str(e))
                if ok:
                    raw_steps = self.port.steps[step_start:]
                    ops = [step[0] if isinstance(step, (list, tuple)) and step else step for step in raw_steps]
                    self.completed_acts.append({
                        "driver": driver_name,
                        "record": want.record,
                        "gate": want.gate,
                        "ops": ops,
                    })
                self.port.sleep(self.limits.pause)
                moved = self.clock()
                continue
            quiet = self.limits.step if self.acts else self.limits.idle
            wait = trace.timer(row)
            if wait:
                quiet = max(quiet, wait + self.limits.idle)
                if moved + quiet > end:
                    return self._result(WAITS, note=f"a record timer of {wait} s does not fit the time for one quest")
            if self.clock() - moved >= quiet or self.clock() >= end:
                if unloaded and not self.acts:
                    return self._result(STAGING, note="its story part is not loaded in this area")
                return self._give_up(records, gates)
            self.port.sleep(self.limits.pause)

    def _give_up(self, records, gates):
        for wanted in (records, gates):   # the records first: the row's own condition mostly waits for what they bring about
            tried = [w for w in wanted if w.key() in self.tried]
            if tried:   # done as a player does it, and the game still says no
                return self._result(STUCK, tried[0])
            lacking = [w for w in wanted if not self.can(w)]
            if lacking:
                why_not = sorted({drivers.missing(w, self.tables) for w in lacking})
                return self._result(NO_DRIVER, lacking[0], "; ".join(why_not)[:400])
        found = trace.first_false(self.row)
        if found:   # it waits for its own records, or for something to be undone
            record, node = found
            want = trace.Want(node["kind"], node.get("args", []), node.get("invert", 0), record, node=node)
            return self._result(STUCK, want, "nothing a player could do is open")
        return self._result(STUCK, note="no open condition is false and the quest does not move on")

    def _result(self, verdict, want=None, note=""):
        notes = [note] if note else []
        if want:
            notes.append(trace.reason(want))
        return {"quest": self.id, "verdict": verdict, "record": want.record if want else None,
                "kind": (want.kind if want.gate is None else f"row {want.gate}") if want else None,
                "reason": "; ".join(n for n in notes + self.notes if n)[:600], "passed_records": self.passed, "acts": self.acts,
                "acted_records": sorted({a["record"] for a in self.completed_acts if a["record"] is not None}),
                "completed_acts": list(self.completed_acts)}


def play(port, quest, tables, limits, clock=time.time):
    """The result of one quest. Only GameGone gets out, so one stuck or broken quest never stops the rest."""
    port.mark()
    q, t = Quest(port, quest, tables, limits, clock), clock()
    try:
        early = q.stage()
        out = q._result(early[0], note=early[1]) if early else None
        if out is None:
            port.settle()
            out = q.play()
    except GameGone:
        raise
    except SetupError as e:
        out = q._result(STAGING, note=str(e))
    except ActError as e:
        out = q._result(STUCK, note=str(e))
    except Exception as e:   # a fault of the runner is not a fault of the quest
        out = q._result(STAGING, note=f"the runner failed: {type(e).__name__}: {e}")
    out["seconds"] = round(clock() - t, 1)
    out["steps"] = port.steps
    try:
        q.mirror()
        if q.differing:
            port.sleep(limits.told)
            q.mirror()
        out["untold"], out["untold_at_records"] = sorted(q.untold), q.untold
        out["alarms"] = port.alarms()
        port.clear()
    except SetupError as e:
        out["reason"] = f"{out['reason']}; after it: {e}"[:600]
    return out
