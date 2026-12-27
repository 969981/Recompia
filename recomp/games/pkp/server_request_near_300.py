# SPDX-License-Identifier: GPL-3.0-or-later
"""The creature requests ask whether the player is near: every player is asked about (world/server/pkp_world_story_players.cpp).

Three of the game's functions measure from the first player of the game's list, which on the server is a body nobody moves. The server asks
the same function again for each player, with that player as the first. Distances, creatures and conditions stay the game's.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

near = (0x68f6c0, 0x68f9c0, 0x68c214)     # in the order of kRequestNears
lift = Lift(__file__, sys.argv[1], [(f, f, None) for f in near])
if lift.version == 300:
    lift.top(near, """
extern "C" bool pkp_request_near(Ctx*, unsigned);
""")
    for i, f in enumerate(near):
        lift.enter(f, "\n  if (pkp_request_near(c, %d)) return;" % i)
lift.save()
