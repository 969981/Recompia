# SPDX-License-Identifier: GPL-3.0-or-later
"""The dedicated server hears when a creature shows something once (world/server/pkp_world_moments.cpp): a hook point at the start of each
of the game's functions that do it. What the game does stays the same.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

HEARD = (0x42ceec,                  # a mark on a creature's bubble: the heart (layout::kBubbleMark)
         0x2cbae0)                  # a creature puts on what its row says (layout::kLooksRefresh)
lift = Lift(__file__, sys.argv[1], [(f, f, None) for f in HEARD])
if lift.version == 300:
    for f in HEARD:
        lift.change(f, lift.head(f), lift.head(f) + "\n  if (nx_hook_entry(c, 0x71%08xULL)) return;" % f)
lift.save()
