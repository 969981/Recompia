# SPDX-License-Identifier: GPL-3.0-or-later
"""The player uses a placed object. The seed world has to hold one; where it is comes from the person's own table."""
KINDS, GATES = (1300, 1310), ()


def missing(leaf, tables):
    return None if leaf.args[0] in tables.spots else f"no placed object of kind {leaf.args[0]} known (tables: spots)"


def act(port, leaf, tables):
    x, y, z, yaw = tables.spots[leaf.args[0]]
    port.tp(x, y, z, yaw)
    port.press("A")
    port.settle()
