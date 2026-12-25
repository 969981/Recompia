# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: the bag slot removal's inline stores into the save root (placing a block).

Apply once to the 201 client lift/main copy (c_017.cpp), after the chain documented in client_pc_ui_stores_201.py (it edits other
functions in c_017 and shares no statement with them). The server lift is not transformed.

The native placement tail takes the placed item out of the bag with the bag slot removal (0x2e8994 and its twin 0x2e8b40: the
twin reads the offline/online bag base the other way round). Each one reads the slot, clamps its count and writes two fields back
into the save root: the u32 at slot + 8 (flags only, when the stack is used up) and the u8 at slot + 12 (the new count). The
dedicated server owns the bag and commits the removal when it runs the placement; the client's save root is a read-only render
buffer, so on the client those two stores are replaced by calls to pkp_terminal_ui_store (world/terminal/pkp_terminal_ui_stores.cpp),
which writes nothing and logs fn, target address and value. The reads and the returned remaining count stay as the game has them.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x317698, 0x317844, 0x2e8994)])
for function in (0x317698, 0x317844):
    for target, store, value in (("x8 + 8ULL", "wr32", "(uint32_t)x13"), ("x8 + 12ULL", "wr8", "(uint32_t)x10")):
        lift.change(function, "  {  uint64_t a = %s; %s(a, %s);  }\n" % (target, store, value),
                    "  { uint64_t a = %s; pkp_terminal_ui_store(0x7100%06xULL, a, (uint64_t)%s); }\n" % (target, function, value))
    lift.before(function, 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')
lift.save()
