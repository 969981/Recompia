# SPDX-License-Identifier: GPL-3.0-or-later
"""The player is within a distance of a creature: set down a little outside it, then walk there with the stick."""
KINDS, GATES = (3200, 3201), ()


def missing(leaf, tables):
    return None


def act(port, leaf, tables):
    creature, radius = leaf.args[0], max(leaf.args[1], 100)
    x, y, z = port.where_is(creature)
    port.tp(x + radius + 150, y, z)
    port.walk(x, z, radius * 0.7)
    port.settle()
