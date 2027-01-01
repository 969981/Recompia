# SPDX-License-Identifier: GPL-3.0-or-later
"""A move is learned: eat the meal that teaches it, as a player does. Never the console: that would skip what co-op must carry."""
KINDS, GATES = (2200,), ()


def missing(leaf, tables):
    return None if leaf.args[0] in tables.meals else f"no meal known that teaches move {leaf.args[0]}"


def act(port, leaf, tables):
    port.eat(tables.meals[leaf.args[0]])
    port.settle()
