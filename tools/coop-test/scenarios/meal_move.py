"""A player eats the meal that teaches the stronger Leafage (#1605): the world learns the move and keeps it over a rejoin.
The test world must not have the move yet."""
import time

from common import bag_count, check, open_quest, settle, slot_of, wait
from quest_trace import LEARNING, learned_condition

MEAL, MOVE = 22, 20   # the simple salad (2645 is the number of its name)


def moves(run):
    since = len(run.server.read_log())
    run.server.console("abilities show")
    line = run.server.wait_log(r"moves learned:", 8, since)
    return [int(n) for n in line.split("moves learned:", 1)[1].split(";")[0].split() if n.isdigit()]


def eat(run, p, slot, item):
    """As a player does it: the food from the bag into the hand, then A."""
    run.server.call("bag.give", slot=slot, item=item, count=2)
    wait("the food in the own bag", 10, lambda: any(x["id"] == item for x in p.call("bag")["slots"]))
    p.bag(True)
    want = next(x["slot"] for x in p.call("bag")["slots"] if x["id"] == item)
    for _ in range(40):
        at = p.call("bag")["selected_slot"]
        if at == want:
            break
        p.press("DOWN" if want // 10 > at // 10 else "UP" if want // 10 < at // 10 else "RIGHT" if want > at else "LEFT", 4)
        time.sleep(.25)
    p.press("A", settle=2)
    had = bag_count(run, slot, item)
    for _ in range(2):
        p.press("A", settle=4)
        if bag_count(run, slot, item) < had:
            return
    raise AssertionError(f"item {item} was not eaten: the bag still has {had}")


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)
    assert MOVE not in moves(run), "the test world already has the move"
    open_quest(run, LEARNING)

    def learned():
        eat(run, p, slot, MEAL)
        run.server.wait_log(rf"learned move {MOVE} from a meal", 40)
        wait("the learned move", 40, lambda: MOVE in moves(run))
        return {"moves": moves(run), "condition": wait("the condition of quest 336 to be read as true", 15, lambda: learned_condition(run))}
    if check(run, "10: eating the meal teaches the world", learned):
        def rejoin():
            p.leave()
            run.rejoin()
            settle(p, at_least=8)
            assert MOVE in moves(run)
            return {"moves": moves(run)}
        check(run, "10: kept over a rejoin", rejoin)
    return {}
