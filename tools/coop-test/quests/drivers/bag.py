# SPDX-License-Identifier: GPL-3.0-or-later
"""The bag holds a number of an item. The items are granted by the server, so this proves that the story reads the player's
bag, not that picking them up works."""
from ..errors import SetupError

KINDS, GATES = (2010, 2020), (17,)
MOST = 99


def need(leaf):
    """(item, how many to grant), or (item, None). Record: item, value, operator (1 >, 2 >=, 3 ==, 4 <=, 5 <)."""
    if leaf.gate is not None:
        return leaf.args[0], max(leaf.args[1], 1)
    item, value, op = leaf.args[:3]
    return item, value + 1 if op == 1 else value if op in (2, 3) else None


def missing(leaf, tables):
    item, count = need(leaf)
    if count is None or not 0 < count <= MOST:
        return f"item {item} cannot be granted up to the wanted amount"
    return None


def act(port, leaf, tables):
    item, count = need(leaf)
    have = port.count(item)
    exact = leaf.gate is None and leaf.args[2] == 3
    if exact and have > count:
        raise SetupError(f"the bag already has {have} of item {item}, the condition wants exactly {count}")
    if count > have:
        port.give(item, count - have)
    port.settle()
