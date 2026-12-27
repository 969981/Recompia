# SPDX-License-Identifier: GPL-3.0-or-later
"""A talk names Palette Town or a Cloud Island: the server reads the name where it keeps it, in the save.

For these two areas a text's town name comes, while the game is online, from the copy the session got from its host. The server is the
host: nothing ever fills that copy there, so "Is this name OK?" went out without the name (#1616). The getter of that copy hands out the
save's own entry of Palette Town instead, the entry the co-op client fills its session copy from as well. Same layout, and all three
readers only read.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

name = 0x597834
lift = Lift(__file__, sys.argv[1], [(name, 0x597844, None)])
if lift.version == 300:
    lift.change(name, "x8 = (uint64_t)(x8 + 3944ULL);", "x8 = (uint64_t)(x8 + 3704ULL);")           # the save, not the session
    lift.change(name, "x8 = (uint64_t)(x8 + 745472ULL);", "x8 = (uint64_t)(x8 + 7296576ULL);")      # layout::kAreaNames, area 12
    lift.change(name, "x0 = (uint64_t)(x8 + 1596ULL);", "x0 = (uint64_t)(x8 + 0ULL);")
lift.save()
