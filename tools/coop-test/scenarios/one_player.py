"""Every one-player check in one run, since starting takes most of it. The meal comes first: it needs a world without the move."""
import abilities
import meal_move
import quest_trace
from common import check, trip_and_leave


def run(run):
    for part in (meal_move, abilities, quest_trace):
        part.run(run)
    check(run, "leaving after a trip", lambda: trip_and_leave(run))
    return {}
