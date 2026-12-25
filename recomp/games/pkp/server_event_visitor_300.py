# SPDX-License-Identifier: GPL-3.0-or-later
"""The visitor of a timed event comes out on the dedicated server, and its first meeting plays.

The game's calendar starts an event on the server as in solo play, and its creature is made. A creature nobody has met yet the game then
keeps out of sight while the game is online: the first meeting is a scene for the player whose world it is, and in an online session that
player may have guests. The dedicated server is always online, so the creature never came out. The end of a talk asks the same question
before it starts the scene of the first meeting, which also records that the creature was met.

Both places now take the arm of a game that is offline. Every other condition stays: the event's dates, the area, its finished Pokemon
Center, and that the creature was not met before. No event and no creature is named here, the rules are the same for all of them.

2.0.1a needs no change here. Apply once to the server lift/main. The client lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x20f10, 0x20f10, 0x207b0), (0x51880, 0x5194c, None), (0x4d4b6c, 0x4d51f4, None)])
if lift.version == 300:
    # Does the event's visitor stay hidden? The last question: is this an online game.
    lift.change(0x51880, "  if (((x8 >> 0) & 1) != 0) goto L_710005194c;\n", "  /* server_event_visitor_300: online or not, it comes out */\n")
    # The end of a talk. The generated code has this stretch in three functions: the whole one and two that enter it further on.
    for function in (0x4d4b6c, 0x4d4f58, 0x4d509c):
        lift.change(function, "f_7100020f10(c);", "c->x[0] = 0; /* server_event_visitor_300: not online */", line="x30 = 0x71004d51f4ULL;")
lift.save()
