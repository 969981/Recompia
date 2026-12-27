# SPDX-License-Identifier: GPL-3.0-or-later
"""The story asks whether a player looks at something: the players' own cameras answer (world/server/pkp_world_story_players.cpp).

The game's test takes the eye and the line of sight of its own camera, which on the server nobody moves. The server asks the whole test
again for a player and puts that player's camera in where the test has just worked out its line of sight. Target, lengths and the angle
test stay the game's.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

test = 0x13c7d4
lift = Lift(__file__, sys.argv[1], [(test, 0x13c870, None)])
if lift.version == 300:
    lift.top((test,), """
extern "C" bool pkp_story_camera(Ctx*);
extern "C" void pkp_story_camera_vectors(Ctx*);
""")
    lift.enter(test, "\n  if (pkp_story_camera(c)) return;")
    lift.after(test, "v_f3v(&c->v[0], &c->v[0], &c->v[3], F_SUB, 0, 4);", "\n  pkp_story_camera_vectors(c);")
lift.save()
