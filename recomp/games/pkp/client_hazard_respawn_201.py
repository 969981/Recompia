# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: remove the save-root fall-count write in hazard-respawn FSM (kHazardRespawnTick).

Apply once to the 201 client lift/main copy (c_029.cpp). The server lift stays pristine.

When reason == 1 (void/pit fall), the hazard-respawn FSM increments an unserialized
runtime-only u8 counter inside the stage save block (save root + 0x741a20). That byte
is guarded by the client write wall and has no other reader or writer in 2.0.1a.
Removing the increment in place prevents a client write-wall abort on void/pit falls
while keeping the rest of the hazard-respawn FSM (wipe, shore search, warp, unhide,
mode-6 pop, and HUD tips) intact.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x5474cc, 0x547ddc, 0x4e4a4c)])
lift.cut(0x5474cc, "  if (x0 == 0) goto L_7100547ddc;\n", "L_7100547ddc:",
         ("x9 = (uint64_t)(x9 + %s);" % lift.v("7729152ULL", "7606272ULL"), "x10 = (uint32_t)((uint32_t)x10 + 1ULL);",
          "wr8(a, (uint32_t)x10);"),
         "  /* client_hazard_respawn_201: save-root fall counter omitted on client */\n")
lift.save()
