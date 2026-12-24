# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: gate the native mode enter's save mirror store on the client.

It takes part in the client only and does not depend on the other scripts.

The native mode enter (0x3ee8fc) stores the requested mode into a per-character byte of the save root, then runs the mode's enter
handler. On the client that byte is a write the wall stops. This script inserts two things and removes no line (the store is guarded): a copy of the entry
return address taken in the prologue, and one by-value call to an extern "C" bool function just before the store, which now runs only
when the call returns true. The function (world/terminal/pkp_terminal_mode.cpp) reads guest memory and logs, and returns false only
for the own actor outside replicated apply (the client has no save; the three native readers of the byte restore only modes 42..50
when an object is built). Every other actor, and every call inside apply, keeps the store, so the wall still names any other writer.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x43306c, 0x43306c, 0x3ee8fc)])
# x19 is the actor (arg 1), x20 the mode machine (actor + 0x1eb0), x21 the requested mode, x8 + 8 the save byte about to be written.
prologue = "  x29 = c->x[29]; x30 = c->x[30]; {  uint64_t a = x31 + (uint64_t)144LL; wr64(a, x29); wr64(a + 8, x30);  }"
lift.change(0x43306c, prologue, prologue + "\n  const uint64_t pkp_mode_caller = x30;")
store = "{  uint64_t a = x8 + 8ULL; wr8(a, (uint32_t)x21);  }"
lift.change(0x43306c, store, "if (pkp_diag_mode_store(x19, x20, (uint32_t)x21, x8 + 8ULL, pkp_mode_caller))\n  " + store)
lift.before(0x43306c, 'extern "C" bool pkp_diag_mode_store(uint64_t, uint64_t, uint32_t, uint64_t, uint64_t);\n')
lift.save()
