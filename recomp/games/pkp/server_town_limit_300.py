# SPDX-License-Identifier: GPL-3.0-or-later
"""How many creatures an area holds: the server gets the number an online host gets.

As an area starts, the game takes its larger limit for an online session, and otherwise only in some areas or once the save is far
enough. The server's session opens after the area is up, so every area but the first one after a start missed that choice and stayed at the
smaller limit (#1630). The server always hosts, so this one test is answered yes. The session's mark itself does not move: other steps of
the same load read it too. The game makes the choice in two places: one for the area a save starts in, one for an area travelled to.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

start, travelled = 0xbd3e0, 0xbe240
lift = Lift(__file__, sys.argv[1], [(start, 0xbd6b4, None), (travelled, 0xbe3ac, None)])
if lift.version == 300:
    lift.change(start, "if (((x8 >> 0) & 1) != 0) goto L_71000bd6b4;", "goto L_71000bd6b4;   // online: always, here")
    lift.change(travelled, "if (((x8 >> 0) & 1) != 0) goto L_71000be3ac;", "goto L_71000be3ac;   // the same")
lift.save()
