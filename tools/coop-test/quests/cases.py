# SPDX-License-Identifier: GPL-3.0-or-later
"""Named checks for one fault each: a quest that must get past a record, or hand-written steps and what must be true after.

A case file (JSON): [{"name", "quest"?, "past_record"? (else the quest must finish), "told"? (the player must have the mirror
bytes), "steps"?: [[op, args...]], "expect"?: {"log"} | {"quest", "state"}}]
"quest" plays the quest (a "past_record" counts only when the runner acted for that record); "steps" are the port's own ops, for what no quest record describes."""
from __future__ import annotations

import re
import time

from . import runner
from .port import ActError, SetupError

OPS = ("tp", "walk", "press", "give", "eat", "bring", "talk", "follow", "settle", "start", "met")


def run_case(port, case, tables, limits, clock=time.time):
    """(passed, why)."""
    try:
        if "quest" in case:
            out = runner.play(port, case["quest"], tables, limits, clock)
            if case.get("told") and out.get("untold"):
                return False, f"the player was not told: {out['untold_at_records']}"
            past = case.get("past_record")
            ran = past in out["passed_records"]
            if not ran and out["verdict"] in (runner.STAGING, runner.DONE, runner.NO_DRIVER):
                return False, f"says nothing: {out['verdict']}: {out['reason']}"
            if past is not None and not ran:
                return False, f"record {past} did not run ({out['verdict']} at {out['record']}, kind {out['kind']}: {out['reason']})"
            if past is not None and past not in out["acted_records"]:
                return False, f"says nothing: record {past} ran without any act for it (the seed may already have what it asks)"
            if past is None and out["verdict"] != runner.FINISHED:
                return False, f"{out['verdict']} at record {out['record']}: {out['reason']}"
            return True, out["verdict"]
        port.mark()
        for op, *args in case["steps"]:
            if op not in OPS:
                return False, f"unknown step '{op}'"
            getattr(port, op)(*args)
        want = case["expect"]
        port.sleep(limits.pause)
        if "log" in want:
            found = re.search(want["log"], port.server.read_log()[port.at:])
            return bool(found), "the server's log has it" if found else f"no '{want['log']}' in the server's log"
        state = port.quest(want["quest"])["state"]
        return state == want["state"], f"quest {want['quest']} is at {state}"
    except (SetupError, ActError) as e:
        return False, str(e)
