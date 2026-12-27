# SPDX-License-Identifier: GPL-3.0-or-later
"""The game's condition test tells the server what it answered (world/server/pkp_world_why.cpp, the console's `why`).

Three places of the one test are watched and nothing is changed: where it first reads a condition, the answer before an inversion, and the
answer as it is written. The generated code has the last two twice: in the whole function and in one that enters it further on, where
the registers are still the caller's.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

test, inner = 0x1368fc, 0x1369b0
lift = Lift(__file__, sys.argv[1], [(test, 0x1369c4, None)])
if lift.version == 300:
    lift.top((test, inner), """
extern "C" void pkp_why_begin(const Ctx*);
extern "C" void pkp_why_raw(const Ctx*);
extern "C" void pkp_why_answer(const Ctx*);
""")
    lift.after(test, "{  uint64_t a = x2 + 0ULL; x8 = (uint64_t)(rd32(a));  }", "\n  c->x[2] = x2; pkp_why_begin(c);")
    label = "L_71001369b0:"
    lift.change(test, label, label + " c->x[19] = x19; pkp_why_raw(c);\n ")
    lift.change(inner, label, label + " pkp_why_raw(c);\n ")
    label = "L_71001369c4:"
    lift.change(test, label, label + " c->x[19] = x19; c->x[20] = x20; c->x[22] = x22; pkp_why_answer(c);\n ")
    lift.change(inner, label, label + " pkp_why_answer(c);\n ")
lift.save()
