# SPDX-License-Identifier: GPL-3.0-or-later
"""One driver per way a player meets a condition. A driver is a module with
    KINDS   the record condition kinds it takes
    GATES   the quest row condition types it takes
    missing(leaf, tables) -> why it cannot do this one, or None
    act(port, leaf, tables)
`leaf` has .kind (None for a row condition), .gate (the row type, or None) and .args. Drivers speak only to the port, so the
same steps can run against another game than the co-op one."""
from __future__ import annotations

from . import bag, box, follow, meal, near, request, scene, talked, use

DRIVERS = (scene, near, box, bag, talked, meal, follow, use, request)


def find(leaf):
    for d in DRIVERS:
        if (leaf.gate in d.GATES) if leaf.gate is not None else (leaf.kind in d.KINDS):
            return d
    return None


def missing(leaf, tables):
    """None when a driver can act on this leaf, else the reason."""
    what = f"row condition type {leaf.gate}" if leaf.gate is not None else f"condition {leaf.kind}"
    if getattr(leaf, "invert", 0):
        return f"{what} is inverted: it holds until something is undone"
    d = find(leaf)
    if not d:
        return f"no driver for {what}"
    reason = d.missing(leaf, tables)
    return f"{what}: {reason}" if reason else None


def name(leaf):
    d = find(leaf)
    return d.__name__.rsplit(".", 1)[-1] if d else None
