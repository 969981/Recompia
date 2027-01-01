# SPDX-License-Identifier: GPL-3.0-or-later
"""Server lift transform: count mud removals online in Bleak Beach for Lapras's quest (#1764).

Both mud-removal writers (0x6cd36c for mud blocks, 0x6cdb10 for mud parts) call is_online (0x20f10) and, when online, require
GM+0x11 bit 0 (the leave window) before incrementing m_removeMudBlockNum (save root + 0x4b0d05). In a dedicated-server session
that bit is clear during normal play, so the counter stays at 0 and Lapras's request never completes.

Forcing the is_online answer to 0 at those two gates takes the game's own stage-2 check and increments R + 0x4b0d05 as in solo
play; R + 0x4b0d05 is already inside the shared story region so every player sees the updated count.

Apply once to the server lift/main. The client lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1])
for function, back in ((0x6cd36c, "x30 = 0x71006cd560ULL;"), (0x6cdb10, "x30 = 0x71006cdbb4ULL;")):
    lift.change(function, "f_7100020f10(c);", "f_7100020f10(c); c->x[0] = 0; /* server_mud_clean: count online */",
                line=back)
lift.save()
