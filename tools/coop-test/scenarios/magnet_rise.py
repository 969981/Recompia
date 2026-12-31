"""Magnet Rise (#1704): a visitor's Break and Hold to Retrieve on blocks the game's cell writer put ahead of it.

Before the fix the player's game stopped each of the two before it asked the server: its log said stop=impact, the blocks stayed."""
import time

from common import around, block, check, choose, settle, slot_of, stand

MAGNET_RISE = 13
BLOCK = 20                     # a plain block that Rock Smash breaks too
OPEN_SPOT = (1013, 37, 1132)   # a cell of flat open ground in the test world


def bag_total(run, slot):
    return sum(s.get("count", 0) for s in run.server.call("player", slot=slot)["slots"])


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)
    run.server.console(f"abilities learn {MAGNET_RISE}")   # a test world may not have learned it yet
    time.sleep(3)
    cx, cy, cz = OPEN_SPOT

    def wall():
        """Two blocks high, so that the hovering form has one ahead at its own height as well."""
        for dx in (-1, 0, 1):
            for up in (0, 1):
                for ahead in (1, 2):
                    if block(run, cx + dx, cy + up, cz + ahead) == 0:
                        run.server.console(f"setblock {cx + dx} {cy + up} {cz + ahead} {BLOCK}")
        time.sleep(3)

    def act(frames):
        stand(run, slot, OPEN_SPOT)
        wall()
        choose(p, MAGNET_RISE)
        p.press("ZR", 6)       # into the form
        time.sleep(4)
        since, before, bag = len(p.read_log()), around(run, OPEN_SPOT), bag_total(run, slot)
        try:
            p.press("Y", frames)
            time.sleep(frames / 30 + 4)
            after = around(run, OPEN_SPOT)
            stops = [line.rsplit("stop=", 1)[1].strip() for line in p.read_log()[since:].splitlines() if "ChangeBlock impact" in line]
            read = {"gone": sum(before[k] == BLOCK and after[k] == 0 for k in before), "bag": bag_total(run, slot) - bag, "stops": stops}
        finally:
            p.press("B", 6)    # out of the form
            time.sleep(3)
        assert stops, f"the press never reached a block, so this says nothing about the fix: {read}"
        assert read["gone"], f"no block went away: {read}"
        return read

    check(run, "break: a framed block goes away on the server", lambda: act(6))

    def retrieve():
        read = act(60)
        assert read["bag"] > 0, f"nothing came into the bag: {read}"
        return read
    check(run, "hold to retrieve: the block goes away and into the bag", retrieve)

    def walls():
        got = p.call("wall.violations")
        assert got["total"] == 0, got
        return got["total"]
    check(run, "no wall report", walls)
    return {}
