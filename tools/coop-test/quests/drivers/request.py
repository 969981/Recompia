# SPDX-License-Identifier: GPL-3.0-or-later
"""A creature's request: talk to the creature to take it on; to report it, have what it asks for first.

The request's kind, creature, item and count come from the person's own table (QUEST_REQUESTS). Taking a request on is
the same talk for every kind. Reporting is driven for the kinds the game settles by progress or by what the bag holds:
give items, show one, make some, give a bunch. The items are granted by the server, so this does not prove that picking them up works."""
KINDS, GATES = (2500,), (1, 19)

BY_ITEMS = (1, 13, 51, 57)   # the request table's kind numbers: give, show, make, bunch
ACCEPTED, DONE = 3, 5


def wanted(leaf):
    """(request, ACCEPTED or DONE)."""
    if leaf.gate is not None:
        return leaf.args[0], DONE if leaf.gate == 1 else ACCEPTED
    return leaf.args[0], leaf.args[1]


def missing(leaf, tables):
    request, state = wanted(leaf)
    row = tables.requests.get(request)
    if not row:
        return f"request {request} is not in the request table"
    if state not in (ACCEPTED, DONE):
        return f"request {request}: nothing is known to bring state {state} about"
    if state == DONE and row["kind"] not in BY_ITEMS:
        return f"request {request} is kind {row['kind']}: no way to meet it yet"
    return None


def act(port, leaf, tables):
    request, state = wanted(leaf)
    row = tables.requests[request]
    here = [c for c in row["charas"] if port.has(c)]
    creature = here[0] if here else row["charas"][0]   # the talk reports that it is not here
    if state == DONE:
        have = port.count(row["item"])
        if have < row["count"]:
            port.give(row["item"], row["count"] - have)
    port.talk(creature)
    if state == DONE:   # the first talk may only take it on
        port.settle()
        port.talk(creature)
