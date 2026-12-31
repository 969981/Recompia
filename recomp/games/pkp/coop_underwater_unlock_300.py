# SPDX-License-Identifier: GPL-3.0-or-later
"""Smearguru (data_id 206) and Tinkmaster (data_id 215) underwater unlock, Smearguru's Signature Jam (event 0x15cd / 5581),
and other resident offers in 0x3ea214 work in co-op (#1699).

Both 0x3ea214 (the offer-gate caller at 0x3ea2cc, 0x3ea320, 0x3ea334) and 0x3ebc70 (at 0x3ebd3c) call IsOnline() (0x20f10) and
suppress the offer whenever online and !(GameState+0x11 & 1) (kStateOwnBag, always 0 in co-op). Patch 174 stubbed 0x3ebc70, leaving
0x3ea214's w23 gate at 0 so neither 0x10a8 (4264, Dive follow) nor 0x15cd (5581, Smearguru's Signature Jam) could ever be offered.
Every other check (ability 0x94 Dive, 0x4b384, !0x4d148, !0x43bde0, kOwnCreature) stays intact.

2.0.1a needs no change here. Apply once to the server and client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x20f10, 0x20f10, 0x207b0), (0x3ea214, 0x3ea338, None), (0x3ebc70, 0x3ebd40, None)])
if lift.version == 300:
    stub = "c->x[0] = 0; /* coop_underwater_unlock_300: not online */"
    lift.change(0x3ea214, "f_7100020f10(c);", stub, line="x30 = 0x71003ea2d0ULL;")
    lift.change(0x3ea214, "f_7100020f10(c);", stub, line="x30 = 0x71003ea324ULL;")
    lift.change(0x3ea214, "f_7100020f10(c);", stub, line="x30 = 0x71003ea338ULL;")
    lift.change(0x3ebc70, "f_7100020f10(c);", stub, line="x30 = 0x71003ebd40ULL;")
lift.save()
