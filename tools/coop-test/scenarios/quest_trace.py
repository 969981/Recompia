"""The quest trace (`why`): one unmet condition, one quest that becomes satisfied, what a notice came to, and what the trace takes."""
import json
import re
import time

from common import check, open_quest, settle

LEARNING, MOVE, SATISFIED = 336, 20, 15   # a quest that waits for a learned move; a quest whose end needs nothing but its condition


def why(run, quest):
    line = run.server.console(f"why {quest}", "why")[0]
    return json.loads(line.split("why ", 1)[1])


def leaves(node):
    if "children" in node:
        for child in node["children"]:
            yield from leaves(child)
    else:
        yield node


def learned_condition(run):
    """The value the game's last test of 'move learned' had in quest 336, or None."""
    for step in why(run, LEARNING).get("steps") or []:
        for leaf in leaves(step["condition"]):
            if leaf["kind"] == 2200 and leaf.get("args") == [MOVE]:
                return leaf.get("value")
    return None


def checks(run):
    p = run.players[0]

    def unmet():
        open_quest(run, LEARNING)
        value = learned_condition(run)
        assert value == 0, f"the learned condition reads {value}"
        return {"quest": LEARNING, "move": MOVE, "condition": value}
    check(run, "why: unmet condition", unmet)

    def satisfied():
        before = why(run, SATISFIED)["state"]
        run.server.call("quest.met", quest=SATISFIED)
        time.sleep(4)
        after = why(run, SATISFIED)["state"]
        assert before == 3 and after == 4, f"state {before} then {after}"
        return {"quest": SATISFIED, "state": [before, after]}
    check(run, "why: satisfied quest", satisfied)

    def notices():
        lines = [x.split("story trace ", 1)[1] for x in run.server.read_log().splitlines() if "story trace " in x]
        dropped = [x for x in lines if "use no record started" in x]
        accepted = [x for x in lines if re.search(r"use (records|move learned|scene queued)", x)]
        assert dropped, "no dropped notice in the server's log"
        return {"dropped": len(dropped), "first_dropped": dropped[0][-60:], "accepted": accepted[:2]}
    check(run, "why: notice trace", notices)
    check(run, "why: cost", lambda: run.server.console("why cost", "why cost"))


def run(run):
    check(run, "talks at join", lambda: settle(run.players[0]))
    checks(run)
    return {}
