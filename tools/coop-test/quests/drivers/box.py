# SPDX-License-Identifier: GPL-3.0-or-later
"""The player stands inside a box of cells: set down two cells beside it, then walk in. A negative bound means any."""
KINDS, GATES = (3000,), (5,)
CELL, ORIGIN = 100, -102400   # a cell is 100 units; x and z start at -102400 (scenarios/common.py)


def missing(leaf, tables):
    return None


def middle(low, high, here, origin):
    return here if low < 0 or high < 0 else (low + high) / 2 * CELL + origin   # the upper bound is outside the box


def act(port, leaf, tables):
    x0, y0, z0, x1, y1, z1 = leaf.args[:6]
    px, py, pz = port.position()
    x, z = middle(x0, x1, px, ORIGIN), middle(z0, z1, pz, ORIGIN)
    y = py if y0 < 0 else y0 * CELL
    start = (x0 - 2) * CELL + ORIGIN + CELL / 2 if x0 >= 0 else x
    port.tp(start, y, z)
    port.walk(x, z, CELL / 2)
    port.settle()
