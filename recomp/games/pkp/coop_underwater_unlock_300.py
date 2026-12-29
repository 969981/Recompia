# SPDX-License-Identifier: GPL-3.0-or-later
"""Smearguru (data_id 206) and Tinkmaster (data_id 215) underwater unlock and follow work in co-op (#1699).

0x3ebc70 gates both the server's talk-offer for Smearguru's event 0x10a8 (4264) and Tinkmaster's event 0x10a9 (4265) ("can now follow you
underwater") and the underwater-follow check 0x50f3b8. At 0x3ebd3c it calls IsOnline() (0x20f10) and returns 0 whenever online and
!(GameState+0x11 & 1) (kStateOwnBag, always 0 in co-op). Every other check (ability 0x94 Dive, 0x4b384, !0x4d148, !0x43bde0, kOwnCreature)
stays intact.

2.0.1a needs no change here. Apply once to the server and client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x20f10, 0x20f10, 0x207b0), (0x3ebc70, 0x3ebd40, None)])
if lift.version == 300:
    lift.change(0x3ebc70, "f_7100020f10(c);", "c->x[0] = 0; /* coop_underwater_unlock_300: not online */", line="x30 = 0x71003ebd40ULL;")
lift.save()
