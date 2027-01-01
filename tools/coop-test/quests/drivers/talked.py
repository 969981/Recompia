# SPDX-License-Identifier: GPL-3.0-or-later
"""The player has talked to a creature."""
KINDS, GATES = (1010,), ()


def missing(leaf, tables):
    return None


def act(port, leaf, tables):
    port.talk(leaf.args[0])
