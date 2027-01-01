"""A trip that starts while a talk shows a card (crashed the client before the fix). The seed's own first talk opens the card about
10 s after the join; the pause lets that talk begin before the trip does. Then the way home, with its welcome scene."""
import time

from common import check, trip


def run(run):
    p = run.players[0]
    time.sleep(.8)

    def with_card():
        arrived = trip(run, p, 2)
        log = p.read_log()
        assert "talk ended (done) under command 0x25" in log, "the card was not up, so this run says nothing"
        assert "the figure of a card is asked to go" in log or "a screen still shows a figure" in log, "nothing took the card's figure away"
        assert "VIOLATION" not in log and "still here" not in log, "a wall report, or the figure stayed"
        return {"arrived": arrived}
    check(run, "trip while a card is up", with_card)
    check(run, "way home", lambda: {"arrived": trip(run, p, 1, press=True, seconds=150),
                                    "wall lines": [x[x.find("VIOLATION") - 11:][:200] for x in p.read_log().splitlines() if "-wall VIOLATION" in x]})
    def leaving():
        p.leave()
        time.sleep(15)
        assert run.server.alive() and "GUEST TRAP" not in run.server.read_log(), "the server crashed after the player left"
        return "the server lives"
    check(run, "leaving after the trips", leaving)
    return {}
