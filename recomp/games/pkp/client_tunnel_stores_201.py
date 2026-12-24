# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: server-owned inline save-root stores on the native ResponseResourceUse paths (D0 / D1).

Apply once to the client lift/main, after client_bag_remove_stores_201.py.
The server lift is not transformed.

On a native visitor receiving ResponseResourceUse, native functions run to update the client's in-memory
online working bag, play the native pickup/placement animation/visuals, and enqueue the native HUD pickup toast
into off-R actor+0x7a80, while also performing inline writes to server-owned history/counter/flag fields in R:
  0x2e51d8: 3 inline stores to R+0x6d6179 / R+0xfe85a6 (item discovery history). Skipping only these
            three stores lets 0x2e51d8 run natively and enqueue the native HUD pickup toast itself.
  0x2e49c0: 7 inline stores to R+0x6cfdd8 / R+0x6cfddc (first-time item hint/event flags).
  0x3ca614: 4 inline stores to R+0x846170+slot*0x330 (placed-part history ring written on kind 0x01 response).
  0x594da0: 1 inline store to R+0x6cfdd8 |= 4 (first-time part-place tip flag on visitor part placement).
  0x9cdba0: 3 inline stores to R+0x7416b2 / R+0x7416df (pickup save counters on forced & manual paths).
  0x3a5e1c: 2 inline stores to a box slot (materials a workbench order takes out of nearby boxes). The number still missing
            is worked out from registers, so the bag removal that follows stays right.
  0x74df80: 1 inline store to R+0x7416b0 (total craft count; the server raises it once per accepted order).
  0x5c0458: 1 inline store to R+0x6cfdf0+recipe*6 bit 4 (recipe made once, set by the workbench screen).
  0x5d1264: 2 inline stores to R+0x73a552+piece bit 0 (memory pieces collected; the server records them for the world).

A scene that ended is counted as watched. These are "looked at" marks (layout::kListMarks): see below.
  0x47e140: 3 inline stores to R+0x73b2f8+piece bit 0, R+0x73ce62+scene (how often), and R+0x6cfdd8 bit 8 (one scene's flag; no
            mark, the server's).

Starting to use furniture marks it as used. These are "looked at" marks (layout::kListMarks): the client's copy changes and the server
makes the same change for the whole world.
  0x7503e0, 0x758b18: 1 inline store each to R+0x6d81f4+kind bit 1 (a kind of workbench was used).
  0x7572e0: 2 inline stores to R+0x6d2114+dish bits 0 and 1 (a dish was cooked).
  0x7e4354: 1 inline store to R+0x6cfdd8 bits 15..18 (a kind of machine was used).
  0x7f8fe0: 1 inline store to R+0x6cfdd8 bit 28 (the printer was used).
  0x824e40: 1 inline store to R+0x6cfddc bit 0 (a first-time hint).

Each server-owned store statement is replaced by a call to pkp_terminal_ui_store (world/terminal/pkp_terminal_ui_stores.cpp),
which makes a mark, or else writes nothing and logs fn, target address, and value. Every read, animation,
and off-R toast queue write remains untouched.

One record is kept by the game itself instead of by a cut store:
  0x964a00: when a finished building's part is placed, a visitor lets go of the building site's room and also clears the
            building's saved record, because the host's event brings the record again. Here the record is the server's and
            arrives with the shared state, which sends only what changed on the server, so a cleared cell stayed empty.
            The game's release function has a flag that leaves the record alone; the visitor's call now sets it.
            It has another flag that leaves the inside of the house alone. The server's rows bring the inside, and may bring it
            before the part is taken, so the call sets that one too, but only when a part is placed. The same call is made
            when a part is taken away (the function's fourth argument): then the inside is emptied as before.
  0x96d3c0: the release function of a house. Its flag did not cover the furnishings it takes out of the record; now it does.

The addresses in this text are those of 2.0.1a; the code below has those of 3.0.0.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x313bb0, 0x313cc4, 0x2e51d8),
    (0x3132e0, 0x3132e0, 0x2e49c0),
    (0x3dcf64, 0x3dcff0, 0x3a5e1c),
    (0x40d93c, 0x40d93c, 0x3ca614),
    (0x5fc0c0, 0x5fc0c0, 0x594da0),
    (0x629d4c, 0x629d4c, 0x5c0458),
    (0x7d5c00, 0x7d5c00, 0x74df80),
    (0x7d8080, 0x7d8080, 0x7503e0),
    (0x7df0a0, 0x7df0a0, 0x7572e0),
    (0x7e0918, 0x7e0918, 0x758b18),
    (0x873ff4, 0x873ff4, 0x7e4354),
    (0x88c520, 0x88c520, 0x7f8fe0),
    (0x8bd440, 0x8bd440, 0x824e40),
    (0x4d05c0, 0x4d05c0, 0x47e140),
    (0x63f5c4, 0x63f5fc, 0x5d1264),
    (0xaac460, 0xaac460, 0x9cdba0),
    (0xa2ee40, 0xa2f544, 0x964a00),
    (0xa37380, 0xa37668, 0x96d3c0),
])


def window(v300, v201):
    """The line between a hint's flag and its store, which takes the place of the hint's window on the stack."""
    return "  x31 = c->x[31]; x2 = (uint64_t)(x31 + %dULL);\n" % lift.v(v300, v201)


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
         window(68, 52),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x200000ULL);\n" +
         window(64, 48),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x80000000ULL);\n" +
         window(60, 44),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x2ULL);\n" +
         window(56, 40),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x10 = (uint32_t)((uint32_t)x10 | 0x800000ULL);\n",
         "  {  uint64_t a = x8 + ((uint64_t)x9); wr32(a, (uint32_t)x10);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x8ULL);\n" +
         window(52, 36),
         "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)((uint32_t)x9 | 0x200000ULL);\n" +
         window(48, 32),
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
        ("  x8 = (uint32_t)(%s);\n" % lift.v("0xd4b8ULL", "0xfdd8ULL") +
         "  x8 = (uint32_t)(((uint32_t)x8 & ~0xffff0000ULL) | %s);\n" % lift.v("0x6e0000ULL", "0x6c0000ULL") +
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
        ("  x8 = (uint64_t)(x8 + %s);\n" % lift.v("7729152ULL", "7606272ULL") +
         "  x8 = (uint64_t)(%s);\n" % lift.v("x8 + 1946ULL", "x8 + 1714ULL") +
         "  {  uint64_t a = x8 + 0ULL; x9 = (uint64_t)(rd8(a));  }\n" +
         "  x9 = (uint32_t)((uint32_t)x9 + 1ULL);\n",
         "  {  uint64_t a = x8 + 0ULL; wr8(a, (uint32_t)x9);  }\n"),
        ("  {  uint64_t a = x8 + 45ULL; x9 = (uint64_t)(rd8(a));  }\n"
         "  x9 = (uint32_t)((uint32_t)x9 + 1ULL);\n",
         "  {  uint64_t a = x8 + 45ULL; wr8(a, (uint32_t)x9);  }\n"),
        ("  x9 = (uint32_t)(%s);\n" % lift.v("0xf7c7ULL", "0x16dfULL") +
         "  {  uint64_t a = x8 + %s; x8 = (uint64_t)(rd64(a));  }\n" % lift.v("1384ULL", "2912ULL") +
         "  x9 = (uint32_t)(((uint32_t)x9 & ~0xffff0000ULL) | %s);\n" % lift.v("0x750000ULL", "0x740000ULL") +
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
    at = body.index(lift.t(call))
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
        lift.stop("the stores of the function %x are already changed" % lift.address(function))
    for context, store in stores:
        call = STORE.sub(r"{ uint64_t a = \1; pkp_terminal_ui_store(0x%xULL, a, (uint64_t)\2); }" % (0x7100000000 + function), store)
        lift.change(function, context + store, context + call)
    lift.before(function, 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')
lift.save()
