# SPDX-License-Identifier: GPL-3.0-or-later
"""What can go wrong with one quest, and with the run."""


class SetupError(Exception):
    """The situation could not be made; nothing is said about the quest."""


class ActError(Exception):
    """The player did it and the game did not take it."""


class GameGone(Exception):
    """The server or the player's game ended: the run cannot go on."""
