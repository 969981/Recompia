# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: moving a creature at once leaves its walking plan in the save alone.

Apply once to the 201 client lift/main copy (c_014.cpp). The server lift stays pristine.

When the game sets a creature down somewhere else at once (0x275760), it also clears that creature's row in the list of
walking plans in the save (R+0x7aa3a8, 0x20 bytes per creature). The save is server-owned, so the client leaves out only
these four stores. The plan kept on the body is still cleared, and players have no such row.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x29bf80, 0x29bf80, 0x275760)])
# The four stores in their order; the body's own copy between them stays.
stores = (
    "  {  uint64_t a = x8 + 12ULL; wr32(a, 0U);  }\n",
    "  {  uint64_t a = x9 + 24ULL; wr8(a, 0U);  }\n",
    "  {  uint64_t a = x8 + 8ULL; wr8(a, 0U);  }\n",
    "  {  uint64_t a = x8 + 25ULL; wr8(a, 0U);  }\n",
)
lift.once(0x29bf80, *stores)
if sorted(stores, key=lift.body(0x29bf80).index) != list(stores):
    lift.stop("the four stores are not in their order")
for store in stores:
    lift.change(0x29bf80, store, "  /* client_creature_plan_201 */\n")
lift.save()
