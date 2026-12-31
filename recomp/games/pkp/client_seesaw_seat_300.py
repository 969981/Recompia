# SPDX-License-Identifier: GPL-3.0-or-later
"""When a seesaw reads its synced state (f_710087a7f0 -> f_710087b010), it passes the wire seat index (1 or 2) in w3.
For players it uses that seat index directly; for residents it ignores w3 and picks the nearest seat from the resident's
current local position (f_710081a6a0). Because replicated resident positions lag behind immediate object-state updates,
a resident who just boarded can resolve to seat 0 (unused) or the other rider's occupied seat, so the seesaw's tick
(f_710087819c) never moves that resident with the beam (#1754). Use the wire seat index for residents as well.

2.0.1a needs no change here. Apply once to the client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

SEAT = 0x87b010
lift = Lift(__file__, sys.argv[1], [(SEAT, 0x87b214, None)])
if lift.version == 300:
    lift.change(
        SEAT,
        "  if ((uint32_t)x0 == 0) goto L_710087b214;",
        "  /* wire seat index in x21 applies to residents as well as players */",
    )
lift.save()
