# SPDX-License-Identifier: GPL-3.0-or-later
"""The story's warps tell the server where they put their player (world/server/pkp_world_story_moves.cpp).

The game has two warps of the story, to a cell and to a named place. Both work out the place and the facing and then call the body of the
player of this game. Right before that call the server takes the same destination for the player it concerns. The call itself and its
result are left as they are.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

cell, point = 0x13d1c0, 0x13d3c8
lift = Lift(__file__, sys.argv[1], [(cell, 0x13d518, None)])
if lift.version == 300:
    lift.top((cell, point), 'extern "C" void pkp_story_warp(const Ctx*);\n')
    for function, back in ((cell, "13d3a0"), (point, "13d518")):
        lift.change(function, "call_indirect(c, t);", "pkp_story_warp(c); call_indirect(c, t);", line=f"x30 = 0x7100{back}ULL;")
lift.save()
