"""Two players: the running-event state at join and for a late joiner, a portrait with default colours, what a Rock Smash and a Cut
take from grass, water on dry ground, the Drifloon doll, then trips and a leave."""
import re
import time

import abilities
from common import around, block, check, choose, settle, slot_of, stand, strike, swing, trip_and_leave, wait

LEAFAGE, WATER_GUN, ROCK_SMASH, CUT = 1, 3, 4, 5
DRY_GROUND, DOLL = 81, 2497
SPOT = (1013, 37, 1132)


def since_of(p):
    n = len(p.read_log())
    return lambda: p.read_log()[n:]


def run(run):
    first, second = run.players
    check(run, "talks at join", lambda: [settle(p) for p in run.players])
    slot = slot_of(first)

    def events(p, who):
        got = re.findall(r"state: change \d+ of running events row 0: (.*)", p.read_log())
        assert len(got) == 1, f"{who}: running events changed {len(got)} times: {got}"
        return got[0]
    check(run, "89: running events reach both players, once", lambda: [events(first, "first"), events(second, "second")])

    def late():
        second.leave()
        who = run._starts[1].player
        look = who["look"]
        run._starts[1].player = dict(who, look=look[:34] + "0000" + look[38:])   # as a player who never chose skin or hair colour
        run.rejoin(1)
        settle(second, at_least=8)
        return events(second, "late joiner")
    check(run, "89: and a player who joins later", late)

    def portrait():
        line = re.search(r"the portrait has the default skin.*", second.read_log())
        assert line, "no portrait line in the second player's log"
        return line.group(0)
    check(run, "88: a portrait with default colours is packed with real ones", portrait)

    def center():
        got = re.findall(r"Center looks like event \d+", run.server.read_log())
        return sorted(set(got))
    check(run, "87: what the server's Center looks like (read only)", center)

    abilities.run(run)

    def grass():
        stand(run, slot, SPOT)
        ahead = (SPOT[0], SPOT[1], SPOT[2] + 1)
        if block(run, *ahead) == 20:
            choose(first, ROCK_SMASH)
            strike(run, first, ahead)
            strike(run, first, ahead)
        if block(run, *ahead) == 0:
            choose(first, LEAFAGE)
            swing(run, first, SPOT, frames=10, wait_s=5)
        assert block(run, *ahead) == 2047, f"no grass ahead: {block(run, *ahead)}"
        out = {}
        new = since_of(first)
        choose(first, ROCK_SMASH)
        out["rock smash on grass"] = swing(run, first, SPOT, wait_s=4)
        out["its lines"] = re.findall(r"(?:RemoveParts|ChangeBlock) impact .*?stop=\S+", new())
        assert block(run, *ahead) == 0, f"the grass stayed: {out}"
        assert any(x.startswith("RemoveParts") and "sent=1" in x for x in out["its lines"]), out
        log = first.read_log()
        for bad in ("stop=scratch", "part-scratch", "part-online"):
            assert bad not in log, f"'{bad}' in the player's log"
        return {"changed": out["rock smash on grass"]["changed"], "credits": out["rock smash on grass"]["credits"], "lines": out["its lines"][:3]}
    check(run, "94: rock smash takes grass as an object", grass)

    def water():
        stand(run, slot, SPOT)
        cx, cy, cz = SPOT
        cells = [(cx + dx, cy - 1, cz + dz) for dx in (-1, 0, 1) for dz in (1, 2)]
        for c in cells:
            if block(run, *c) not in (0, 2047):
                run.server.console(f"setblock {c[0]} {c[1]} {c[2]} {DRY_GROUND}")
        time.sleep(3)
        was = {c: block(run, *c) for c in cells}
        assert DRY_GROUND in was.values(), f"no dry ground could be laid: {was}"
        choose(first, WATER_GUN)
        since, new = len(run.server.read_log()), since_of(first)
        first.press("ZR", 60)
        time.sleep(6)
        now = {c: block(run, *c) for c in cells}
        wet = {str((c[0] - cx, c[2] - cz)): [was[c], now[c]] for c in cells if was[c] != now[c]}
        lines = [x for x in run.server.read_log()[since:].splitlines() if "server tunnel: water" in x]
        asked = re.findall(r"cell \((\d+,\d+,\d+)\)", "\n".join(lines))
        assert wet, f"nothing changed; server water lines: {len(lines)}"
        assert "sprays without a cast" not in new(), "the ordinary Water Gun took the way without a cast"
        assert len(asked) == len(set(asked)), f"a cell was asked more than once: {asked}"
        return {"wet": wet, "server water lines": len(lines), "cells asked": len(asked)}
    check(run, "86: water gun wets dry ground, asks once per cell", water)

    def doll():
        stand(run, slot, SPOT)
        first.call("ability")
        run.server.call("bag.give", slot=slot, item=DOLL, count=2)
        wait(f"item {DOLL} in the own bag", 10, lambda: any(x["id"] == DOLL and x.get("count", 1) > 0 for x in first.call("bag")["slots"]))
        picked = None
        held = None
        seen = []
        since = len(run.server.read_log())
        try:
            first.bag(True)
            picked = first.select_bag_item(DOLL)
            first.press("A")
            held = first.confirm_held_item(DOLL, picked)
            since = len(run.server.read_log())
            for button in ("ZR", "A", "A"):
                first.press(button, 6, settle=4)
                seen.append((button, first.status()["mode"], first.screen()))
                if "talks: doll" in run.server.read_log()[since:]:
                    break
        finally:
            first.close()
        log = run.server.read_log()[since:]
        line = re.search(r"talks: doll.*", log)
        if not line:
            raise AssertionError(f"the doll could not be placed and inspected over the pad (picked={picked}, held={held}): {seen}")
        return line.group(0)
    check(run, "85: the Drifloon doll asks the server", doll)

    def events_server():
        dropped = re.findall(r"story habitat drop event=(?:33|23|24|25|15|34|37) .*", run.server.read_log())
        assert not dropped, dropped[:3]
        return "none dropped"
    check(run, "89: no state event dropped as unlisted", events_server)

    check(run, "leaving after a trip", lambda: trip_and_leave(run))

    def no_screen_trips():
        lines = re.findall(r"client trip: .*(?:look editor|figure).*", first.read_log())
        assert not lines, lines[:3]
        return "no editor or figure line"
    check(run, "92: trips with no screen open close nothing", no_screen_trips)
    return {}
