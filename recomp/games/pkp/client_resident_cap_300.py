# SPDX-License-Identifier: GPL-3.0-or-later
"""A co-op client's creature list follows the server, never its own local resident cap (#1749).

When the replica spawns a resident via kSpawnResident, f_71002b5180 checks whether the local active
resident count reached the local town limit (25 or 50, from kArrivalLargeTown) or the 53-creature
cap, and deletes excess residents on the next tick. On a co-op client the server owns which
creatures exist in the area, so both client-side eviction paths are disabled here.

2.0.1a needs no change here. Apply once to the client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

CHECK = 0x2b5180
lift = Lift(__file__, sys.argv[1], [(CHECK, 0x2b53c0, None)])
if lift.version == 300:
    lift.change(
        CHECK,
        "  if (fx_cc_sub32(F, 10)) goto L_71002b52d0;",
        "  if (0 && fx_cc_sub32(F, 10)) goto L_71002b52d0;   // client follows server resident count (#1749)",
    )
    lift.change(
        CHECK,
        "  if (fx_cc_sub32(F, 11)) goto L_71002b53c0;",
        "  goto L_71002b53c0;   // the same",
    )
lift.save()
