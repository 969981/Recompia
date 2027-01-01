"""One player's abilities against blocks the game's cell writer put there: points once, credit once, one swing one block."""
import time

from common import around, block, check, choose, lay, settle, slot_of, stand, strike, swing, wait

LEAFAGE, ROCK_SMASH, CUT = 1, 4, 5
BREAKABLE = 20   # a block that takes two Rock Smash hits
CRACK_S = 6      # the game forgets a crack this long after the last hit on it
OPEN_SPOT = (1013, 37, 1132)   # a cell of flat open ground in the test world


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)
    open_spot = OPEN_SPOT

    def clear_ahead():
        choose(p, CUT)
        cx, cy, cz = open_spot
        for _ in range(3):
            if block(run, cx, cy, cz + 1) == 0:
                return
            swing(run, p, open_spot, wait_s=4)
        assert block(run, cx, cy, cz + 1) == 0, "the cell ahead could not be cleared"

    def leafage():
        stand(run, slot, open_spot)
        clear_ahead()
        choose(p, LEAFAGE)
        first = swing(run, p, open_spot, frames=10, wait_s=5)
        again = swing(run, p, open_spot, frames=10, wait_s=5)
        assert len(first["changed"]) == 1 and first["credits"] == 1 and first["pp"][0] > first["pp"][1], f"first cast: {first}"
        assert not again["changed"] and not again["credits"] and again["pp"][0] == again["pp"][1], f"cast on a planted cell: {again}"
        assert "the use counts" in p.read_log(), "the client did not say the use counts"
        return {"cast": first, "on the planted cell": again}
    check(run, "leafage: plants once, points once, credit once", leafage)

    def cut():
        choose(p, CUT)
        first = swing(run, p, open_spot, wait_s=5)
        again = swing(run, p, open_spot, wait_s=5)
        assert len(first["changed"]) == 1 and first["credits"] == 1, f"first swing: {first}"
        assert not again["changed"] and not again["credits"], f"swing at nothing: {again}"
        return {"swing": first, "at nothing": again}
    check(run, "cut: removes the grass, credit once", cut)

    def smash(pauses, breaks_at):
        """Hits a fresh block until it breaks, with an extra pause after each hit, and says at which hit it broke."""
        cx, cy, cz = open_spot
        target = (cx, cy, cz + 1)
        stand(run, slot, open_spot)
        if block(run, *target) != BREAKABLE:   # one left by a check that failed is as good
            clear_ahead()
        choose(p, ROCK_SMASH)
        lay(run, open_spot, BREAKABLE)
        time.sleep(CRACK_S + 1)   # the game keeps a crack by cell: one from an earlier hit there must be gone
        before = around(run, open_spot)
        assert before[(0, 0, 1)] == BREAKABLE, f"the cell ahead holds {before[(0, 0, 1)]}"
        hits, since = [], len(run.server.read_log())
        for pause in (*pauses, 0):
            hits.append(strike(run, p, target))
            if hits[-1]["block"] != BREAKABLE:
                break
            time.sleep(pause)
        gaps = [round(b["at"] - a["at"], 1) for a, b in zip(hits, hits[1:])]
        after = around(run, open_spot)
        changed = {str(k): [before[k], after[k]] for k in before if before[k] != after[k]}
        read = {"hits": len(hits), "seconds between": gaps, "changed": changed}
        for gap, pause in zip(gaps, pauses):
            assert pause or gap < CRACK_S - 1, f"the test was too slow to say anything: {read}"
        assert changed, f"no block broke: {read}"
        assert len(hits) == breaks_at, f"it broke at another hit than {breaks_at}: {read}"
        assert len(changed) == 1, f"more than one block broke: {read}"
        # Counted over all hits: the server's log file trails, so a credit may show only after the next hit.
        credited = lambda: run.server.read_log()[since:].count("AbilityCredit")
        wait("a credit for each hit", 10, lambda: credited() >= len(hits))
        time.sleep(2)
        read["credits"] = credited()
        assert read["credits"] == len(hits), f"not one credit for each hit: {read}"
        return read

    def rock():
        return smash(pauses=(0,), breaks_at=2)
    check(run, "rock smash: the second hit breaks one block, credit once each", rock)

    def crack_fades():
        return smash(pauses=(CRACK_S, 0), breaks_at=3)
    check(run, "rock smash: a crack is forgotten after a pause, as in single-player", crack_fades)

    def walls():
        got = p.call("wall.violations")
        assert got["total"] == 0, got
        return got["total"]
    check(run, "no wall report", walls)
    return {}
