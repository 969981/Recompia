# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: server-owned inline save-root stores on the native ResponseResourceUse paths (D0 / D1).

Apply once to the client lift/main, after client_bag_remove_stores.py.
The server lift is not transformed.

On a native visitor receiving ResponseResourceUse, native functions run to update the client's in-memory
online working bag, play the native pickup/placement animation/visuals, and enqueue the native HUD pickup toast
into off-R actor+0x7a80, while also performing inline writes to server-owned history/counter/flag fields in R:
  0x313bb0: 3 inline stores to R+0x6f3859 / R+0x1013a6e (item discovery history). Skipping only these
            three stores lets 0x313bb0 run natively and enqueue the native HUD pickup toast itself.
  0x3132e0: 7 inline stores to R+0x6ed4b8 / R+0x6ed4bc (first-time item hint/event flags).
  0x40d93c: 4 inline stores to R+0x866360+slot*0x330 (placed-part history ring written on kind 0x01 response).
  0x5fc0c0: 1 inline store to R+0x6ed4b8 |= 4 (first-time part-place tip flag on visitor part placement).
  0xaac460: 3 inline stores to R+0x75f79a / R+0x75f7c7 (pickup save counters on forced & manual paths).
  0x3dcf64: 2 inline stores to a box slot (materials a workbench order takes out of nearby boxes). The number still missing
            is worked out from registers, so the bag removal that follows stays right.
  0x7d5c00: 1 inline store to R+0x75f798 (total craft count; the server raises it once per accepted order).
  0x629d4c: 1 inline store to R+0x6ed4d0+recipe*6 bit 4 (recipe made once, set by the workbench screen).
  0x63f5c4: 2 inline stores to R+0x75822a+piece bit 0 (memory pieces collected; the server records them for the world).

A scene that ended is counted as watched. These are "looked at" marks (layout::kListMarks): see below.
  0x4d05c0: 3 inline stores to R+0x758fd0+piece bit 0, R+0x75aba6+scene (how often), and R+0x6ed4b8 bit 8 (one scene's flag; no
            mark, the server's).

Starting to use furniture marks it as used. These are "looked at" marks (layout::kListMarks): the client's copy changes and the server
makes the same change for the whole world.
  0x7d8080, 0x7e0918: 1 inline store each to R+0x6f5e4c+kind bit 1 (a kind of workbench was used).
  0x7df0a0: 2 inline stores to R+0x6ef7f4+dish bits 0 and 1 (a dish was cooked).
  0x873ff4: 1 inline store to R+0x6ed4b8 bits 15..18 (a kind of machine was used).
  0x88c520: 1 inline store to R+0x6ed4b8 bit 28 (the printer was used).
  0x8bd440: 1 inline store to R+0x6ed4bc bit 0 (a first-time hint).

Each server-owned store statement is replaced by a call to pkp_terminal_ui_store (world/terminal/pkp_terminal_ui_stores.cpp),
which makes a mark, or else writes nothing and logs fn, target address, and value. Every read, animation,
and off-R toast queue write remains untouched.

One record is kept by the game itself instead of by a cut store:
  0xa2ee40: when a finished building's part is placed, a visitor lets go of the building site's room and also clears the
            building's saved record, because the host's event brings the record again. Here the record is the server's and
            arrives with the shared state, which sends only what changed on the server, so a cleared cell stayed empty.
            The game's release function has a flag that leaves the record alone; the visitor's call now sets it.
            It has another flag that leaves the inside of the house alone. The server's rows bring the inside, and may bring it
            before the part is taken, so the call sets that one too, but only when a part is placed. The same call is made
            when a part is taken away (the function's fourth argument): then the inside is emptied as before.
  0xa37380: the release function of a house. Its flag did not cover the furnishings it takes out of the record; now it does.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1])


def window(offset):
    """The line between a hint's flag and its store, which takes the place of the hint's window on the stack."""
    return "  x31 = c->x[31]; x2 = (uint64_t)(x31 + %dULL);\n" % offset


# function -> its stores: (the line or lines in front of the store, the store)
STORES = {
    0x313bb0: (
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x40ULL);\n",
         "L_7100313c5c: {  uint64_t a = x8 + ((uint64_t)x9); wr8(a, (uint32_t)x10);  }\n"),
        ("L_7100313ca4: x10 = (uint32_t)((uint32_t)x9 | 0x1ULL);\n",
         "  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x10);  }\n"),
        ("L_7100313cc4: x9 = (uint32_t)((uint32_t)x10 | 0x2ULL);\n"
         "  x0 = (uint32_t)(0x3ULL);\n",
         "  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x9);  }\n"),
    ),
    0x3132e0: (
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x4000ULL);\n" +
         window(68),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x200000ULL);\n" +
         window(64),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x80000000ULL);\n" +
         window(60),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x2ULL);\n" +
         window(56),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x800000ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr32(a, (uint32_t)x10);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x8ULL);\n" +
         window(52),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x200000ULL);\n" +
         window(48),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
    ),
    0x3dcf64: (
        ("L_71003dcff0: x10 = (uint32_t)((uint32_t)x10 & 0x1fffULL);\n",
         "  {  uint64_t a = x22 + 12ULL; wr8(a, (uint32_t)x11);  }\n"),
        ("  x11 = (uint32_t)(0U | 0U);\n",
         "  {  uint64_t a = x22 + 8ULL; wr32(a, (uint32_t)x12);  }\n"),
    ),
    0x40d93c: (
        ("  x23 = c->x[23]; x10 = (uint32_t)((uint32_t)x23 & 0xfffULL);\n"
         "  x9 = (uint64_t)(x8 + (x9 << 3));\n",
         "  x20 = c->x[20]; {  uint64_t a = x9 + 12ULL; wr16(a, (uint32_t)x20);  }\n"),
        ("  x22 = c->x[22]; { uint32_t s = (uint32_t)x22; uint32_t bot = ((uint32_t)x10 & ~0xff000ULL) | (ror32(s, 20) & 0xff000ULL); uint32_t top = (uint32_t)x10; x10 = (uint32_t)((top & ~0xfffffULL) | (bot & 0xfffffULL)); }\n",
         "  x19 = c->x[19]; {  uint64_t a = x9 + 14ULL; wr8(a, (uint32_t)x19);  }\n"),
        ("  x21 = c->x[21]; x10 = (uint32_t)((uint32_t)x10 | ((uint32_t)x21 << 20));\n",
         "  {  uint64_t a = x9 + 8ULL; wr32(a, (uint32_t)x10);  }\n"),
        ("  x9 = (uint32_t)(fx_cc_sub32(F, 8) ? 0U : (uint32_t)x9 + 1);\n",
         "  {  uint64_t a = x8 + 808ULL; wr8(a, (uint32_t)x9);  }\n"),
    ),
    0x5fc0c0: (
        ("  x8 = (uint32_t)(0xd4b8ULL);\n" +
         "  x8 = (uint32_t)(((uint32_t)x8 & ~0xffff0000ULL) | 0x6e0000ULL);\n" +
         "  {  uint64_t a = x23 + ((uint64_t)x8); x9 = (uint64_t)(rd32(a));  }\n" +
         "  x9 = (uint32_t)((uint32_t)x9 | 0x4ULL);\n",
         "  {  uint64_t a = x23 + ((uint64_t)x8); wr32(a, (uint32_t)x9);  }\n"),
    ),
    0x629d4c: (
        ("  x10 = (uint32_t)((uint32_t)x10 | (uint32_t)x11);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr8(a, (uint32_t)x10);  }\n"),
    ),
    0x7d5c00: (
        ("  x9 = (uint32_t)(fx_cc_sub32(F, 11) ? (uint32_t)x10 : (uint32_t)x9);\n",
         "  {  uint64_t a = x23 + ((uint64_t)x8); wr16(a, (uint32_t)x9);  }\n"),
    ),
    0x7d8080: (
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x2ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr8(a, (uint32_t)x10);  }\n"),
    ),
    0x7df0a0: (
        ("  x8 = (uint32_t)((uint32_t)x26 | 0x1ULL);\n",
         "  {  uint64_t a = x23 + 0ULL; wr8(a, (uint32_t)x8);  }\n"),
        ("  x8 = (uint32_t)((uint32_t)x8 | 0x2ULL);\n",
         "  {  uint64_t a = x23 + 0ULL; wr8(a, (uint32_t)x8);  }\n"),
    ),
    0x7e0918: (
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x2ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr8(a, (uint32_t)x10);  }\n"),
    ),
    0x873ff4: (
        ("  x8 = (uint32_t)((uint32_t)x11 | (uint32_t)x8);\n",
         "  {  uint64_t a = x9 + ((uint64_t)x10); wr32(a, (uint32_t)x8);  }\n"),
    ),
    0x88c520: (
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x10000000ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr32(a, (uint32_t)x10);  }\n"),
    ),
    0x8bd440: (
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x1ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr32(a, (uint32_t)x10);  }\n"),
    ),
    0x4d05c0: (
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x100ULL);\n",
         "  {  uint64_t a = x24 + ((uint64_t)x8); wr32(a, (uint32_t)x9);  }\n"),
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x1ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr8(a, (uint32_t)x10);  }\n"),
        ("  x8 = (uint32_t)((uint32_t)x8 + 1ULL);\n",
         "  {  uint64_t a = x23 + ((uint64_t)x20); wr8(a, (uint32_t)x8);  }\n"),
    ),
    0x63f5c4: (
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x1ULL);\n"
         "  x1 = (uint32_t)((uint32_t)x1 & 0xffffULL);\n",
         "  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x9);  }\n"),
        ("L_710063f5fc: x9 = (uint32_t)((uint32_t)x9 & 0xfeULL);\n",
         "  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x9);  }\n"),
    ),
    0xaac460: (
        ("  x8 = (uint64_t)(x8 + 7729152ULL);\n" +
         "  x8 = (uint64_t)(x8 + 1946ULL);\n" +
         "  {  uint64_t a = x8 + 0ULL; x9 = (uint64_t)(rd8(a));  }\n" +
         "  x9 = (uint32_t)((uint32_t)x9 + 1ULL);\n",
         "  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x9);  }\n"),
        ("  {  uint64_t a = x8 + 45ULL; x9 = (uint64_t)(rd8(a));  }\n"
         "  x9 = (uint32_t)((uint32_t)x9 + 1ULL);\n",
         "  {  uint64_t a = x8 + 45ULL; wr8(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)(0xf7c7ULL);\n" +
         "  {  uint64_t a = x8 + 1384ULL; x8 = (uint64_t)(rd64(a));  }\n" +
         "  x9 = (uint32_t)(((uint32_t)x9 & ~0xffff0000ULL) | 0x750000ULL);\n" +
         "  {  uint64_t a = x8 + 0ULL; x8 = (uint64_t)(rd64(a));  }\n" +
         "  {  uint64_t a = x8 + ((uint64_t)x9); x10 = (uint64_t)(rd8(a));  }\n" +
         "  x10 = (uint32_t)((uint32_t)x10 + 1ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr8(a, (uint32_t)x10);  }\n"),
    ),
}
STORE = re.compile(r"\{  uint64_t a = (.+?); wr(?:8|16|32)\(a, (\(uint32_t\)x\d+)\);  \}")


def keep_room_record():
    release, call = 0xa2ee40, "  { uint64_t t = x8; x30 = 0x7100a2f544ULL;"
    flags = "  x1 = (uint32_t)(0U | 0U);\n  x2 = (uint32_t)(0U | 0U);\n  x3 = (uint32_t)(0x1ULL);\n"
    lift.once(release, call)
    body = lift.body(release)
    at = body.index(call)
    setup = body.rfind("\nL_", 0, at)      # the call and its arguments are one block
    block = body[setup:at]
    if setup < 0 or block.count(flags) != 1:
        lift.stop("the room release does not have its flags as expected")
    block = block.replace(flags, "  x1 = (uint32_t)(pkp_taken_away ^ 1U);\n  x2 = (uint32_t)(0x1ULL);\n  x3 = (uint32_t)(0x1ULL);\n")
    lift.set(release, body[:setup] + block + "  pkp_terminal_room_released(x0, (uint32_t)x1);\n" + body[at:])
    # The function's fourth argument, kept at its start because the visitor's branch uses the register again: a part is taken away,
    # not placed.
    lift.enter(release, "\n  const uint32_t pkp_taken_away = (uint32_t)c->x[3] & 1U;")
    lift.before(release, 'extern "C" void pkp_terminal_room_released(uint64_t, uint32_t);\n')
    # The question before the furnishings are taken out of the record.
    lift.change(0xa37380, "if (((x20 >> 0) & 1) == 0) goto L_7100a37668;",
                "if (((x20 >> 0) & 1) == 0 || ((x21 >> 0) & 1) != 0) goto L_7100a37668;")


keep_room_record()
for function, stores in STORES.items():
    if "pkp_terminal_ui_store" in lift.body(function):
        lift.stop("the stores of the function %x are already changed" % function)
    for context, store in stores:
        call = STORE.sub(r"{ uint64_t a = \1; pkp_terminal_ui_store(0x%xULL, a, (uint64_t)\2); }" % (0x7100000000 + function), store)
        lift.change(function, context + store, context + call)
    lift.before(function, 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')
lift.save()
