# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the visitor's fruit-tree tick and actor slots off the host save.

The own player's hit on a tree is told to the server, whose tree drops the fruit.

Apply once to the client main lift. Normal rows have a one-shot flag at +64.
Kind 462 uses a separate packed layout and never enters this tick branch.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

# One atomic actor identity per native row. No guest pointer survives as a dereferenceable reference. Rebinding the same address starts a
# new lifetime. Once the server reports completion, discard the local mark so a subsequent server clear can start another cycle. No
# payload is published between workers. The functions are in more than one file and share the marks: hence inline, not static.
VISITOR = """#include <cstdint>
extern "C" void pkp_visitor_tree_hit(uint64_t, uint64_t, uint32_t);
extern "C" void pkp_visitor_fruit_note(const char*, uint32_t, uint32_t);
namespace pkp_fruit {
inline constexpr unsigned kFruitRows = 266;
inline uint64_t fruitPresented[kFruitRows]{};

inline void resetFruitPresentation(uint32_t row, uint64_t actor) {
    if (row < kFruitRows)
        __atomic_compare_exchange_n(&fruitPresented[row], &actor, 0, false,
                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}

inline bool fruitAlreadyPresented(uint32_t row, uint64_t actor, uint8_t serverFlag) {
    if (serverFlag) {
        resetFruitPresentation(row, actor);
        return true;
    }
    // Claim at the native test so two workers cannot both enter the loop.
    return row < kFruitRows &&
           __atomic_exchange_n(&fruitPresented[row], actor, __ATOMIC_RELAXED) == actor;
}
} // namespace pkp_fruit
"""
lift = Lift(__file__, sys.argv[1], [
    (0x833e60, 0x835a70, 0x7a69c0),
    (0x836ca0, 0x837400, 0x7a97f0),
])


def edit(function, *changes):
    for old, new in changes:
        lift.change(function, old, new)


omit = "/* visitor: host owns fruit slot */"
flag = "{  uint64_t a = x8 + 64ULL; wr8(a, (uint32_t)x9);  }"
mark = "pkp_fruit::fruitAlreadyPresented((uint32_t)rd32(x19 + 68ULL), x19, 0);"
bind = "L_7100833fac: x19 = c->x[19]; {  uint64_t a = x19 + 68ULL; wr32(a, (uint32_t)x8);  }"
edit(0x833e60,
     (bind, bind + "\n  pkp_fruit::resetFruitPresentation((uint32_t)x8, x19);"),
     (flag, mark),
     ("{  uint64_t a = x8 + (uint64_t)-24LL; wr32(a, (uint32_t)x26);  }", omit),
     ("{  uint64_t a = x8 + ((uint64_t)x25); wr32(a, (uint32_t)x26);  }", omit))

# Retain the native updates to actor +80/+104. Only their save mirrors go.
for function, offset in ((0x834458, 16), (0x834570, 40)):
    edit(function, ("{  uint64_t a = x8 + %dULL; wr32(a, (uint32_t)x19);  }" % offset, omit))

# A fruit that leaves the world list clears its tree's slot. The actor's own slot goes; the save mirror is the host's, which clears it
# itself.
edit(0x837400, *(("{  uint64_t a = x9 + %dULL; wr32(a, (uint32_t)x8);  }" % offset, omit) for offset in (16, 40)))

# The game has no request for a hit on a tree: its host sees the visitor swing. This server plays no swings, so a hit that passes the
# game's own test (not shaking already) is sent, whatever the tree holds here. The empty tree's one item and its save flag are the
# server's.
edit(0x836ca0,
     ("L_7100836cbc: ;", "L_7100836cbc: pkp_visitor_tree_hit(x0, c->x[2], (uint32_t)(c->x[1] & 0xffULL));"),
     ("L_7100836e04:", 'L_7100836e04: pkp_visitor_fruit_note("empty here, the server decides", rd32(x19 + 68ULL), (uint32_t)x20); '
                       'goto L_7100836f24;\n '))

# Ambient falls still use the visitor loop and local actor slots. The visitor path rejoins before the save mirrors, so omit those
# explicitly.
edit(0x835740,
     ("x0 = c->x[0]; if (((x0 >> 0) & 1) != 0) goto L_7100835860;", "goto L_7100835860;"),
     ("{  uint64_t a = x8 + 40ULL; wr32(a, (uint32_t)x21);  }",
      'pkp_visitor_fruit_note("fallen actor only", rd32(x19 + 68ULL), (uint32_t)x23);'),
     ("{  uint64_t a = x8 + 16ULL; wr32(a, (uint32_t)x11);  }",
      'pkp_visitor_fruit_note("hanging actor only", rd32(x19 + 68ULL), (uint32_t)x23);'),
     ("x0 = c->x[0]; if (((x0 >> 0) & 1) == 0) goto L_7100835a70;", "goto L_7100835a70;"))

# Midhook continuations duplicate the tail. Preserve the hooks, the failed-create actor stores and the original loop, shake and effects.
read = "{  uint64_t a = x9 + 64ULL; x9 = (uint64_t)(rd8(a));  }"
check = "x9 = pkp_fruit::fruitAlreadyPresented((uint32_t)x8, x19, rd8(x9 + 64ULL));"
for function, slots in ((0x8348e0, (16, 40)), (0x834b18, (16, 40)), (0x834bcc, (40,)), (0x834c24, ())):
    edit(function, (read, check), (flag + "\nL_7100834e38:", "/* claimed at test */\nL_7100834e38:"))
    if function == 0x8348e0:
        edit(function, (flag + "\nL_7100834a7c:", mark + "\nL_7100834a7c:"))
    edit(function, *(("{  uint64_t a = x8 + %dULL; wr32(a, (uint32_t)x25);  }" % offset, omit) for offset in slots))
lift.top((0x833e60, 0x834458, 0x836ca0, 0x837400), VISITOR)
lift.save()
