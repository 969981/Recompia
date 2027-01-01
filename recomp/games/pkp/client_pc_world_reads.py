# SPDX-License-Identifier: GPL-3.0-or-later
"""Show every player the world's challenges, shop and requests in the PC.

The PC's own getters look at the save when the game hosts or plays alone, and at a copy received from the host when it visits. A co-op
client keeps the server's records in its save (the shared regions), and nothing fills the other copy, so the lists came up empty or
closed. These getters now always take the save's side. They only read. One of them says when a row of the shop's daily rotation may be
shown: its answer from the empty copy was "no such row", and the list left out the whole rotation.

The table of open areas those getters use is built when an area loads. A client builds it the same way, from the server's records; the
two bits that builder also puts into the save stay the server's.

Two more questions get solo's answer. Goods of an add-on are listed when this player's own game has the add-on: a visitor would look for it
in a record of the host that nothing fills. And the shop's pages leave out the notice that a visitor's purchases are put aside: here they
go into the bag.

The Requests screen and the PC's top menu write "looked at" marks and the area's name into the save while drawing. Those stores go to
pkp_terminal_ui_store (world/terminal/pkp_terminal_ui_stores.cpp). The server owns what they would change. So do the shop's pages.

The challenge lists and the shop's pages keep one set of marks for the host and one per visitor. All players share the host's: a visitor's
question for its own set is answered from there, and its marks go there.

After a purchase the shop screen tells the story lines about it, which is what an upgrade does, and marks a hint's habitat as found. The
server does both when it runs the purchase, so the screen no longer does.

The PC's top page keeps the area level it showed last, the highest level it showed, and what it told already. Those are marks as well. It
also puts the area's level back where it just read it; the level is the server's, so that store is left out.

The stamp card is the world's own, so the questions whether this is the player's own card and whether it can be exchanged here are answered
as for the host.

The recipe list's favourites and looked-at recipes, the read tips, the camera's looked-at frames, stickers and photos and the creature
list's looked-at creatures are marks too. So is what a player has looked at on a creature's Pokedex page and of the habitat hints, the
"new" badges of the requests and of the menu's photo mode, and what the PC's top page told about the challenges. That last one
also had a set per visitor; all players share the host's.

The game keeps a fourth set of those marks since 3.0.0 and numbers the sets anew: an online visitor's own is 2 everywhere. Its creature pages
mark one creature more, and its stamp check asks one of its questions in a function of its own.

The Get Items page (orders and things put aside) is open to every player as in solo: the questions whether this game hosts are answered with
solo's answer in its tile, its marks, its notice, its press and its two rows. Its five buttons ask pkp_take_out (world/terminal/
pkp_terminal_menu.cpp) in the place of the game's take functions, which only the server runs.

After client_pc_ui_stores.py: both edit the PC's top page.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift    # noqa: E402

lift = Lift(__file__, sys.argv[1])


def replace(function, old, new, count):
    """`old` has to be in the function that many times."""
    body = lift.body(function)
    if body.count(old) != count:
        lift.stop("in the function %x this is there %d times instead of %d: %s" % (function, body.count(old), count, old))
    lift.set(function, body.replace(old, new))


def route(function, pattern, count, lead=""):
    """The stores with that address go to the C++ side; each is one into the save."""
    body, found = re.subn(r"(%s)uint64_t a = (%s); wr(?:8|16|32)\(a, (\(uint32_t\)x\d+)\);" % (lead, pattern),
                          r"\1uint64_t a = \2; pkp_terminal_ui_store(0x%xULL, a, (uint64_t)\3);" % (0x7100000000 + function), lift.body(function))
    if found != count:
        lift.stop("%d stores of the form %s in the function %x instead of %d" % (found, pattern, function, count))
    lift.set(function, body)


# function: how many times it asks whether this game visits
READERS = {
    0x3fa1ac: 1, 0x5e7410: 1, 0x5e75c0: 1, 0x62ab04: 1, 0x62ae90: 1, 0x6a8ee0: 1, 0x6aa160: 2, 0x6aa324: 1, 0x6aa6b0: 1,
    0x6aef84: 1, 0x6af16c: 3, 0x6af3ec: 1, 0x6af48c: 1, 0x6b17f8: 2, 0x6b207c: 1, 0x6b21dc: 2, 0x6b22cc: 2, 0x6b25e0: 2,
    0x6b3114: 4, 0x6b44d0: 1, 0x6b6164: 2, 0x6b85d8: 1, 0x6b8c84: 1, 0x6b8d68: 1, 0x6bff60: 1, 0x6c0a84: 3, 0x6c2af4: 1, 0x6c2bd8: 1,
    0x6c2cbc: 1, 0x6c2f10: 2, 0x6c451c: 1, 0x6c8618: 2, 0x6ca874: 1, 0x6ca8cc: 1, 0x6cb5d4: 2, 0x6cc530: 1, 0xf46ef4: 1,
    0xf7b5f0: 2, 0xf7bd14: 1, 0x10091e0: 1, 0x100c4b4: 1, 0x1010060: 1, 0x10154b4: 1,
}
READERS[0x6c9e0c] = 1   # was this stamped today
for function, count in READERS.items():
    replace(function, "f_7100039f44(c);", "c->x[0] = 0;", count)
replace(0xba1c08, "f_7100020f10(c);", "c->x[0] = 0;", 1)   # is this an online game: goods of an add-on

# function: the register that says whose set (2 is a visitor's own)
MARKS = {
    0x676fe0: 3,
    0x678400: 3,
    0x67855c: 2,
    0x6786d0: 2,
    0x67883c: 2,
    0x678d28: 3,
    0x678ed0: 2,
    0x6790a0: 2,
    0x6793f8: 2,
    0x6795b8: 3,
    0x67adb8: 3,
    0x67afa4: 4,
}
for function, register in MARKS.items():
    lift.enter(function, "\n  if ((uint32_t)c->x[%d] == 2) c->x[%d] = 0;" % (register, register))

# function: (the store's address, how many)
PAIR = r"x\d+ \+ \(\(uint64_t\)x\d+\)"   # a record's offset held in a register; the screens' own fields use constant offsets
SEEN = r"x\d+ \+ 1ULL"                   # the friendship record's "looked at" level, an area's "looked at" flags
FLAG = r"x8 \+ 0ULL"
STORES = {
    0x3fa1ac: ((PAIR, 1), (r"x8 \+ 378ULL", 1)),
    0x6271d0: ((PAIR, 1),),
    0x627208: ((PAIR, 1),),
    0x627240: ((PAIR, 1),),
    0x627278: ((PAIR, 1),),
    0x678400: ((r"x8 \+ 1226ULL", 1),),
    0x67883c: ((r"x8 \+ 2262ULL", 1),),
    0x678d28: ((r"x8 \+ 2413ULL", 1),),
    0x6795b8: ((r"x8 \+ 2414ULL", 1),),
    0x67afa4: ((PAIR, 1),),
    0x6a8ee0: ((r"x1[58] \+ 0ULL", 2),),
    0x6c8618: ((r"x19 \+ 0ULL", 1),),
    0xb6e7e4: ((PAIR, 1),),
    0xb7b544: ((PAIR, 1),),
    0xb9e500: ((PAIR, 1),),
    0xf84784: ((PAIR, 1),),
    0xf84a70: ((SEEN, 1),),
    0xf84d10: ((PAIR, 1),),
    0xfea884: ((PAIR, 1),),
    0xfeb858: ((FLAG, 1),),
    0x10154b4: ((r"x\d+ \+ (?:0ULL|\(\(uint64_t\)x\d+\))", 4),),   # it only marks
    0x1052440: ((PAIR + r"(?=; wr32)", 1),),
    0x1088ff0: ((PAIR, 1),),
    0x108e5f4: ((PAIR, 1),),
    0x109b080: ((FLAG + r"(?=; wr8)", 1),),
    0x109b4a8: ((FLAG, 1),),
    0x109cd20: ((FLAG, 1),),
    0x10bb120: ((PAIR, 3),),
    0x10beadc: ((PAIR, 2), (SEEN, 1)),
    0x10bf3f0: ((PAIR, 3), (SEEN, 2)),
    0x10c0d20: ((PAIR, 3), (SEEN, 2)),
    0x10c1120: ((PAIR, 3), (SEEN, 2)),
    0x10c38c0: ((PAIR, 2), (SEEN, 1)),
    0x10c47bc: ((PAIR, 1),),
    0x113cc0c: ((PAIR, 1),),
}
for function, forms in STORES.items():
    for pattern, count in forms:
        route(function, pattern, count)
route(0xffcd30, PAIR, 3, r" \| 0x1(?:00)?ULL\);\n\s*\{\s*")   # flags, each with an "or" right before the store
lift.top([*STORES, 0xffcd30], 'extern "C" void pkp_terminal_ui_store(uint64_t, uint64_t, uint64_t);\n')

# calls the server makes instead
for function, call in ((0xff9ed0, "f_71005e7668(c);"), (0x1012240, "f_710011bbe0(c);"), (0x1012240, "f_7100b7acbc(c);")):
    lift.change(function, call, "/* the server does this */")
# The area's name into the save, next to its number, which client_pc_ui_stores.py routes.
if "pkp_terminal_ui_store(" not in lift.body(0xffa540):
    lift.stop("client_pc_ui_stores.py has to come first")
lift.change(0xffa540, "f_71012689d0(c);", "/* the server keeps the area's name */")

# The Get Items page. Is this an online game: no, so its tile, marks, notice and rows ask nothing about a host.
for function in (0xffb09c, 0xffb620, 0xffb944, 0xffc8fc):
    replace(function, "f_7100020f10(c);", "c->x[0] = 0;", 1)
for back in ("0x7101023014ULL;", "0x7101023048ULL;"):   # the question between the two is another row's
    lift.change(0x1022fec, "f_7100020f10(c);", "c->x[0] = 0;", line=back)
# The press asks without that question first: this game hosts, and may use the bag.
replace(0xffbba0, "f_71000aca5c(c);", "c->x[0] = 1;", 1)
replace(0xffbba0, "f_71000c5a80(c);", "c->x[0] = 1;", 1)
# button (in the order of proto::TakeOut): its take function, where it ends
BUTTONS = ((0x1054a00, "f_7100f83100(c);", "L_7101054cec"), (0x1054760, "f_7100f83380(c);", "L_71010549e0"),
           (0x10540a0, "f_7100f835e0(c);", "L_7101054284"), (0x10542a0, "f_7100f835e0(c);", "L_71010542e8"),
           (0x10544a0, "f_7100f835e0(c);", "L_71010544f8"))
for button, (function, take, end) in enumerate(BUTTONS):
    lift.once(function, end + ": x0 = (uint32_t)(0U | (uint32_t)x20);")   # x20 is what the button answers
    lift.change(function, take, "if (!pkp_take_out(c, %d)) { x20 = 0; goto %s; }" % (button, end))
lift.top([0x10540a0], 'extern "C" bool pkp_take_out(Ctx* c, uint32_t button);\n')
lift.save()
