# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: omit CharacterStatus/AIState save-record teardown in Resident::OnDestroy.

Apply once to the 201 client lift/main copy (c_015.cpp). The server lift stays pristine.

On the server, Resident::OnDestroy (f_71002974a0, resident vtable 0x322f7f8 slot +0x50) runs
actor-local teardown (party, event runner/queue, talk/interact struct, base actor body free,
field unregister), then checks AIState[actor+0x283c]+8 == 0 and branches to L_7100297798 to
run 0x2984a0 (save-table furniture reservation cleanup), zero CharacterStatus[chara]+0x10..+0x29
(R+0x835af0), zero AIState[chara]+8..+11 (R+0x7b26e8), and mark host DataSync 0xb.

On the co-op client, CharacterStatus and AIState are server-owned and resident display
transforms live on the actor (+0x20c0/+0x2404). Removing the save-record teardown check and
L_7100297798 block in place prevents Resident::OnDestroy from ever writing R on the client
while preserving all actor-local teardown.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x2c1140, 0x2c1380, 0x2974a0),
    (0x2c1450, 0x2c1450, 0x297798),
    (0x2c2160, 0x2c2160, 0x2984a0),
])
note = "  /* client_resident_destroy_201: save-record teardown omitted on client */\n"
# The two tables: the reservations of furniture and the creature's plan.
reserved, plan = lift.v(("8736768ULL", "8200192ULL"), ("8605696ULL", "8069120ULL"))
destroy = 0x2c1140
lift.cut(destroy, "L_71002c1450:", "  goto L_71002c1380;\n", ("f_71002c2160(c);", reserved, plan), note)
lift.change(destroy, "  goto L_71002c1380;\n", "")
lift.cut(destroy, "  x24 = (uint64_t)(%s);\n" % lift.v("0x71035fa000ULL", "0x7103483000ULL"), "L_71002c1380:",
         ("x9 = (uint64_t)(rd32(a));", plan, "x8 = (uint64_t)(rd8(a));", "  if ((uint32_t)x8 == 0) goto L_71002c1450;\n"), note)
if lift.t("L_71002c1450") in lift.body(destroy):
    lift.stop("something else still leads to the part that was left out")
lift.save()
