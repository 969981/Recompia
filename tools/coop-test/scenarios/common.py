"""Shared by the scenarios: waiting for talks to be over, a player's bag, and keeping one result per check."""
import time
import traceback


def check(run, name, act):
    """One check: its result or its failure goes into run.items, and the next check still runs."""
    t = time.time()
    try:
        out = {"result": "passed", "read": act()}
    except Exception as e:   # a failure of one check must not end the run
        out = {"result": "failed", "why": str(e) or traceback.format_exc()[-600:]}
    out["seconds"] = round(time.time() - t, 1)
    run.items[name] = out
    print(name, out, flush=True)
    return out["result"] == "passed"


def settle(p, at_least=15, quiet=5, most=90):
    """Presses A through whatever talk or card comes up, until no screen was open for a while. The seed's own talk starts late."""
    t0, open_at, seen = time.time(), time.time(), []
    while time.time() - t0 < most:
        kind = p.call("ui.screen")["kind"]
        if kind != "none":
            if kind not in seen:
                seen.append(kind)
            open_at = time.time()
            p.press("B" if kind == "dex" else "A")   # A does not close the dex page
        elif time.time() - t0 > at_least and time.time() - open_at > quiet:
            return seen
        time.sleep(.6)
    raise AssertionError(f"a screen stayed open for {most} s (seen: {seen})")


def open_quest(run, quest):
    """Opens a quest no list has yet; one that is open already stays as it is."""
    if run.server.call("quest.get", quest=quest)["state"] != 3:
        run.server.call("quest.start", quest=quest, state=3)
        time.sleep(3)


def slot_of(p):
    return p.status()["member"]


def bag_count(run, slot, item):
    """How many of an item the server has in a player's bag."""
    return sum(s.get("count", 0) for s in run.server.call("player", slot=slot)["slots"] if s.get("item") == item)


def wait(what, seconds, test):
    end = time.time() + seconds
    while True:
        v = test()
        if v:
            return v
        if time.time() > end:
            raise AssertionError(f"gave up after {seconds} s waiting for {what}")
        time.sleep(.3)


# ---- the test player's surroundings, in cells (a cell is 100 units; x and z start at -102400) ----

def cell_of(pos):
    return int((pos["x"] + 102400) // 100), int(pos["y"] // 100), int((pos["z"] + 102400) // 100)


def block(run, x, y, z):
    return run.server.call("cell", x=x, y=y, z=z)["block"]


def around(run, spot, reach=2):
    """The blocks around a spot (ground level one below the feet), to compare before and after an action."""
    cx, cy, cz = spot
    return {(x - cx, y - cy, z - cz): block(run, x, y, z)
            for x in range(cx - reach, cx + reach + 1) for y in (cy - 1, cy, cy + 1) for z in range(cz - reach, cz + reach + 1)}


def stand(run, slot, spot):
    """Stands the player in the middle of a cell. Turned this way it faces larger z, so 'ahead' is z + 1."""
    cx, cy, cz = spot
    run.server.call("tp", slot=slot, x=cx * 100 - 102350, y=cy * 100, z=cz * 100 - 102350, yaw=3.14)
    time.sleep(3)


def lay(run, spot, kind, rows=(1, 2)):
    """Fills the free cells ahead of a standing player with one block kind, with the game's cell writer.

    Only free cells: writing over a cell of a larger object leaves server and client different."""
    cx, cy, cz = spot
    for dx in (-1, 0, 1):
        for k in rows:
            if block(run, cx + dx, cy, cz + k) == 0:
                run.server.console(f"setblock {cx + dx} {cy} {cz + k} {kind}")
    time.sleep(3)


def choose(p, ability):
    for _ in range(30):
        if p.call("ability")["current"] == ability:
            time.sleep(1.5)   # the wheel has to close before the button uses the move
            return
        p.press("RIGHT", 4)
        time.sleep(.35)
    raise AssertionError(f"ability {ability} is not on the wheel")


def strike(run, p, target, wait_s=2.5):
    """One quick press of the use button. Returns when it was pressed, what the target cell holds after it, and the credits the server gave.

    Reads one cell only: swing() reads 75 of them twice and takes over 8 s, and the game forgets a crack after 6 s."""
    since, at = len(run.server.read_log()), time.time()
    p.press("ZR", 6)
    time.sleep(wait_s)
    return {"at": at, "block": block(run, *target), "credits": run.server.read_log()[since:].count("AbilityCredit")}


def swing(run, p, spot, frames=6, wait_s=4):
    """One press of the use button. Returns what changed around the spot, the points before and after, and the credits the server gave."""
    slot = slot_of(p)
    since = len(run.server.read_log())
    before, pp = around(run, spot), run.server.call("player", slot=slot)["pp"]
    p.press("ZR", frames)
    time.sleep(wait_s)
    after = around(run, spot)
    log = run.server.read_log()[since:]
    return {"changed": {str(k): [before[k], after[k]] for k in before if before[k] != after[k]},
            "pp": [pp, run.server.call("player", slot=slot)["pp"]], "credits": log.count("AbilityCredit")}


# ---- trips ----

def trip(run, p, area, press=False, seconds=90):
    """The server takes everybody to an area; returns how long it took until this player stood in it."""
    run.server.console(f"travel {area}")
    t = time.time()
    while time.time() - t < seconds:
        assert p.running(), "the client died"
        time.sleep(.5)
        try:
            a, b = run.server.call("status"), p.status()
        except Exception:
            continue   # nobody answers for a moment while the area changes
        if a["area"] == b["area"] == area and a["stage_up"] and b["stage_up"] and b["placed"]:
            arrived = round(time.time() - t, 1)
            time.sleep(4)
            assert p.running(), "the client died after the arrival"
            return arrived
        if press:
            p.press("A")
    raise AssertionError(f"the player did not arrive in area {area}")


def trip_and_leave(run, i=0, away=2, home=1):
    """There and back, then the player leaves: the server has to live through it."""
    p = run.players[i]
    trip(run, p, away, press=True, seconds=150)
    trip(run, p, home, press=True, seconds=150)
    p.leave()
    time.sleep(15)
    assert run.server.alive() and "GUEST TRAP" not in run.server.read_log(), "the server crashed after the player left"
    return "the server lives"
