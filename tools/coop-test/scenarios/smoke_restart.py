"""Smoke: one player joins, moves and leaves; the server stops with its save, starts again and the player finds what it had."""
from common import bag_count, check, settle, slot_of, trip_and_leave, wait
from coop_run import smoke

ITEM, COUNT = 1, 3


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    check(run, "join, move, one ability", lambda: smoke(run))
    slot = slot_of(p)
    had = bag_count(run, slot, ITEM)

    def give():
        run.server.call("bag.give", slot=slot, item=ITEM, count=COUNT)
        return wait("the items in the player's bag", 8, lambda: bag_count(run, slot, ITEM) == had + COUNT and had + COUNT)
    check(run, "item given", give)

    def restart():
        run.restart()
        me = run.rejoin()
        settle(me, at_least=8)
        now = bag_count(run, slot_of(me), ITEM)
        assert now == had + COUNT, f"after the restart the bag has {now}, before it had {had + COUNT}"
        return {"bag": now, "violations": me.status()["violations"]}
    check(run, "restart loads the save", restart)
    run.players[0].leave()
    return {}
