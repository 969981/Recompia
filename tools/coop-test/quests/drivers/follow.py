# SPDX-License-Identifier: GPL-3.0-or-later
"""A creature follows the player: it is put in front of them, then D-pad up is held."""
KINDS, GATES = (2170,), ()


def missing(leaf, tables):
    return None if 0 < leaf.args[0] < 1024 else "any follower: which creature may follow is not known"


def act(port, leaf, tables):
    port.follow(leaf.args[0])
    port.settle()
