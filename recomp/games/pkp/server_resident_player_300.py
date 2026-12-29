# SPDX-License-Identifier: GPL-3.0-or-later
"""A creature's AI looks for the one player of a solo game and runs after that one. On the dedicated server that is the server's own body,
which stands still: creatures noticed nobody and brought no thank-you gift (#1711). Both places take the player nearest to the creature
(world/server/pkp_world_story_players.cpp). The AI has its own thread, so the choice is made right where the game reads its player and
nothing shared changes.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

SENSE, ACTION = 0x34f214, 0x363d18
lift = Lift(__file__, sys.argv[1], [(SENSE, SENSE, None), (ACTION, 0x364370, None)])
if lift.version == 300:
    lift.top((SENSE, ACTION), 'extern "C" uint64_t pkp_resident_player(uint64_t own, uint64_t creature);\n')
    own = "  {  uint64_t a = x8 + 56ULL; x20 = (uint64_t)(rd64(a));  }"
    lift.change(SENSE, own, own + "\n  x20 = pkp_resident_player(x20, x21);")
    own = "  if (x8 == 0) goto L_7100363e70;\n  {  uint64_t a = x8 + 56ULL; x8 = (uint64_t)(rd64(a));  }"
    lift.change(ACTION, own, own + "\n  x8 = pkp_resident_player(x8, rd64(x19 + 8ULL));")
lift.save()
