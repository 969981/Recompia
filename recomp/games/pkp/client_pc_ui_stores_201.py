# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: the PC screens' inline stores of presentation state into the save root.

Apply once to the client lift/main.

Three UI functions store into the save root inline, with no function of their own to cut:
  0xf046a0  Challenges open state machine: R+0x6cfdd8 |= 0x40 (tip flags)
  0xf0ede0  Shop open state machine:       R+0x6cfdd8 |= 0x80 (tip flags)
  0xefe640  PC top menu:                   R+0x6d77a4 + slot * 0x34 = the remembered cursor
Each store statement is replaced by a call to pkp_terminal_ui_store (world/terminal/pkp_terminal_ui_stores.cpp), which writes nothing and
logs. The client's save root is a read-only render buffer (only apply writes it). The preceding read and every other statement stay.
The server lift is not transformed.

The addresses in this text are those of 2.0.1a; the code below has those of 3.0.0.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift, Only    # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x316eac, 0x316eac, 0x2e8220),
    (0x317340, 0x317340, 0x2e8678),
    (0x31aef8, 0x31af78, 0x2ec198),
    (0x486d60, 0x486d60, 0x43aadc),
    (0x49885c, 0x49885c, 0x44c55c),
    (0x4e4b28, 0x4e4b28, 0x48f628),
    (0x7d7820, 0x7d7820, 0x74fb80),
    (0x863f10, 0x864030, 0x7d440c),
    (0xffa540, 0xffa540, 0xefe640),
    (0x10008e0, 0x10008e0, 0xf046a0),
    (0x100b720, 0x100b720, 0xf0ede0),
    (0x113a7ac, 0x113a7ac, 0),
    (0x1145e88, 0x1145e88, 0),
])
# function -> (the line in front of the store, the address, the register that is stored)
SITES = {
    0x10008e0: ("  x10 = (uint32_t)((uint32_t)x10 | 0x40ULL);\n", "x8 + ((uint64_t)x9)", "x10"),
    0x100b720: ("  x10 = (uint32_t)((uint32_t)x10 | 0x80ULL);\n", "x8 + ((uint64_t)x9)", "x10"),
    0xffa540: ("  x9 = (uint32_t)(((uint32_t)x9 & ~0xffff0000ULL) | %sULL);\n" % lift.v("0x6f0000", "0x6d0000"), "x20 + ((uint64_t)x9)", "x8"),
}
for function, (before, address, value) in SITES.items():
    lift.change(function, before + "  {  uint64_t a = %s; wr32(a, (uint32_t)%s);  }\n" % (address, value),
                before + "  { uint64_t a = %s; pkp_terminal_ui_store(0x%xULL, a, (uint64_t)(uint32_t)%s); }\n"
                % (address, 0x7100000000 + function, value))
    lift.before(function, 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')

# 3.0.0 item-search UI inline stores (guidance bit 0x04 on m_itemHistory; tutorial 484 bit 0x200 on R+0x6ed4bc)
if lift.version == 300:
    lift.change(Only(0x113a7ac),
                "  x9 = (uint32_t)((uint32_t)x10 | (uint32_t)x9);\n  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x9);  }\n",
                "  x9 = (uint32_t)((uint32_t)x10 | (uint32_t)x9);\n  { uint64_t a = x8 + 0ULL; pkp_terminal_ui_store(0x710113a7acULL, a, (uint64_t)(uint32_t)x9); }\n")
    lift.before(Only(0x113a7ac), 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')
    lift.change(Only(0x1145e88),
                "  x8 = (uint32_t)((uint32_t)x8 | 0x200ULL);\n  {  uint64_t a = x20 + 0ULL; wr32(a, (uint32_t)x8);  }\n",
                "  x8 = (uint32_t)((uint32_t)x8 | 0x200ULL);\n  { uint64_t a = x20 + 0ULL; pkp_terminal_ui_store(0x7101145e88ULL, a, (uint64_t)(uint32_t)x8); }\n")
    lift.before(Only(0x1145e88), 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')

# PC close must still clear the object and release the interaction lock. Only the host owns the subsequent tutorial flags and event.
lift.once(0x863f10, "f_71007d7820(c);")
if lift.body(0x863f10).index(lift.t("f_71007d7820(c);")) > lift.body(0x863f10).find(lift.t("L_7100863f7c: x20 =")):
    lift.stop("closing the PC is not in the expected order")
lift.cut(0x863f10, "L_7100863f7c: x20 =", "L_7100864030:", ("0xbc5ULL",), "L_7100863f7c:\n")

# Preserve native pad choice, validation and cursor conversion at every inlined setter. Only exact cursor aliases can use the protected
# UI store. function -> (the cursor's register, how many stores)
CURSORS = {0x316eac: (21, 4), 0x317340: (20, 4), 0x31aef8: (19, 3), 0x31af78: (20, 5), 0x486d60: (21, 5), 0x49885c: (24, 2), 0x4e4b28: (24, 4)}
for function, (register, count) in CURSORS.items():
    store = r"(uint64_t a = x%d \+ [02]ULL; )(wr16\(a, \(uint32_t\)(x\d+)\);)" % register
    body, found = re.subn(store, r"\1if (!pkp_client_cursor_store(a, (uint16_t)\3)) \2", lift.body(function))
    if found != count or "pkp_client_cursor_store" in lift.body(function):
        lift.stop("the function %x has %d cursor stores instead of %d" % (lift.address(function), found, count))
    lift.set(function, body)
    lift.before(function, 'extern "C" bool pkp_client_cursor_store(uint64_t, uint16_t);\n')
lift.save()
