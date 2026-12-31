# SPDX-License-Identifier: GPL-3.0-or-later
"""Route accepted credit and visitor replay inside the server's ability-use owner."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1])
owner = 0x328880
# The existing server entry hook identifies visitor replays. A queued
# report is consumed once, before native callbacks can re-enter this owner.
lift.change(owner, "  if (nx_hook_entry(c, 0x7100328880ULL)) return;",
            "  uint8_t pkp_count = 0;\n"
            "  const uint32_t pkp_move = pkp_server_take_credit(c, &pkp_count);\n"
            "  const bool pkp_replay = !pkp_move && nx_hook_entry(c, 0x7100328880ULL);")

# Preserve the prologue and native fallback resolver for ordinary calls.
read_move = "  {  uint64_t a = x0 + 27ULL; x20 = (uint64_t)(rd8(a));  }"
lift.change(owner, read_move, "  if (pkp_move) { x19 = x0; x20 = pkp_move; goto L_71003288cc; }\n" + read_move)
lift.change(owner, "L_71003288cc: x8 = (uint32_t)(0x14ULL);",
            "L_71003288cc: if (pkp_replay) goto L_7100328ab8;\n  x8 = (uint32_t)(0x14ULL);")

# Keep the original game-state and save-root loads. The count instruction
# reloads guest x23, already saved by the native prologue.
row = "{  uint64_t a = x8 + 52ULL; x8 = (uint64_t)(rd8(a));  }"
lift.change(owner, "  " + row, "  if (!pkp_move) " + row)
state = "  {  uint64_t a = x22 + 1376ULL; x22 = (uint64_t)(rd64(a));  }"
lift.change(owner, state, state + "\n  if (pkp_move) {\n"
                                  "    if (!pkp_count) goto L_7100328a7c;\n"
                                  "    c->x[23] = x20;\n"
                                  "    goto L_7100328944;\n  }")
root = ("L_7100328944: x21 = (uint64_t)(0x71036e3000ULL);\n  x21 = (uint64_t)(x21 + 3704ULL);")
lift.change(owner, root, root + "\n  if (pkp_move) goto L_7100328a50;")
cleanup = "(void)(fx_adds32(F, (uint32_t)x20, ~(uint32_t)20ULL, 1));"
lift.change(owner, "L_7100328ab8: " + cleanup, "L_7100328ab8: if (pkp_move) goto L_7100328ad8;\n  " + cleanup)

# Reject a changed count/index or event order rather than guessing.
at = 0
for site in ("L_7100328a50:", "x23 = c->x[23]; x8 = (uint64_t)(x8 + (x23 << 3));", "L_7100328a7c:", "f_71001484ec(c);",
             "f_710012d8a0(c);", "f_7100428c40(c);", "L_7100328ab8:", "L_7100328ad8:"):
    at = lift.body(owner).find(site, at) + 1
    if not at:
        lift.stop("the ability use does not have its steps in the expected order: " + site)
lift.before(owner, 'extern "C" uint32_t pkp_server_take_credit(Ctx*, uint8_t*);\n')

# The host replicates a selection. Never cast or present it on the host.
selected = "x24 + 1145ULL"
store = "L_7100327878: x24 = c->x[24]; {  uint64_t a = " + selected + "; wr8(a, (uint32_t)x8);  }"
lift.once(0x3277c0, "L_7100327a3c:")
lift.change(0x3277c0, store, store + "\n  if (pkp_server_syncing_selection(" + selected + ")) goto L_7100327a3c;")
lift.before(0x3277c0, 'extern "C" bool pkp_server_syncing_selection(uint64_t);\n')
lift.save()
