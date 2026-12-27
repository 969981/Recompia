# SPDX-License-Identifier: GPL-3.0-or-later
"""The story hears of a find dug out on the dedicated server.

The game tells its story that something was dug out of a dig spot only when it plays offline. Online it only tells the other players.
The dedicated server is always online, so a quest that waits for the find never went on. The online arm now tells the story too, with
the game's own notice. The rest of the offline arm stays out: its creature talks to the local player, and the server has none.

2.0.1a needs no change here. Apply once to the server lift/main. The client lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x20f10, 0x20f10, None), (0x1487f4, 0x1487f4, None), (0xa51780, 0xa51b98, None)])
if lift.version == 300:
    arm = "x0 = c->x[0]; if (((x0 >> 0) & 1) == 0) goto L_7100a51944;"    # is this an online game
    # The notice the offline arm ends with: if it moves, this edit has to be looked at again.
    lift.once(0xa51780, "f_7100020f10(c);", arm, "f_71001487f4(c);")
    lift.change(0xa51780, arm, arm + "\n  pkp_server_dug_find(c);")
    lift.before(0xa51780, 'extern "C" void pkp_server_dug_find(Ctx*);\n')
lift.save()
