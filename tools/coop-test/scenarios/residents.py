"""Residents in a player's game (#1749, #1742): every one the server has in the area exists there too, a talk with one never holds the game
up, and it ends. Take an area with more than 25 residents (--area); the count is in the result."""
import time

from common import check, settle, slot_of

STALL_S = 1.5    # the longest a player's game may take to answer: a talk that held it up took about five seconds
TALKS = 3


def charas(side):
    return {n["chara"]: n for n in side.call("npcs")["npcs"]}


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)

    def all_exist():
        end = time.time() + 60
        while True:
            there, here = charas(run.server), charas(p)
            missing = sorted(set(there) - set(here))
            if not missing or time.time() > end:
                break
            time.sleep(1)
        assert there, "the server has no resident in this area"
        assert not missing, f"{len(missing)} of {len(there)} residents do not exist in the player's game: {missing}"
        return {"server": len(there), "player": len(here), "drawn": sum(n["drawn"] for n in here.values())}
    check(run, "every resident exists in the player's game", all_exist)

    def answer_s():
        since = time.time()
        p.call("status")
        return time.time() - since

    def talks():
        x, z = p.here()
        near = sorted(charas(run.server).values(), key=lambda n: (n["x"] - x) ** 2 + (n["z"] - z) ** 2)
        done, tried = [], 0
        for n in near[:12]:
            if len(done) == TALKS:
                break
            tried += 1
            now = charas(run.server).get(n["chara"])
            if not now:
                continue
            run.server.call("tp", slot=slot, x=now["x"], y=now["y"], z=now["z"] - 85, yaw=0)
            time.sleep(1.5)
            since, worst, opened = len(p.read_log()), 0.0, False
            p.press("A")
            end = time.time() + 6
            while time.time() < end:
                worst = max(worst, answer_s())
                opened = opened or "talk" in p.read_log()[since:].lower() and p.screen() != "world"
                time.sleep(0.05)
            if not opened:
                continue
            settle(p, at_least=2, quiet=3)
            done.append({"chara": n["chara"], "longest_answer_s": round(worst, 2)})
        assert done, f"none of {tried} residents could be talked to, so this says nothing"
        slow = [d for d in done if d["longest_answer_s"] > STALL_S]
        assert not slow, f"the player's game stood still in a talk: {slow}"
        return {"talks": done}
    check(run, "a talk does not hold the game up and ends", talks)
    return {}
