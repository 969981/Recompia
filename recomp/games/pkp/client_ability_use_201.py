# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: split native ability-use writer (kAbilityUseSave) between client PP and server credit.

Apply once to the 201 client lift/main copy (c_017.cpp). The server uses server_ability_use_201.py.

Native 0x2f9680 runs six operations:
  1. PP and food-buff debit in the own player's skill record (client-owned -> kept native);
  2. Use-count increment in server-owned skill history (skipped on client);
  3. Contents/story scheduler event (skipped on client);
  4. Quest event (skipped on client);
  5. Challenge manager event (skipped on client);
  6. Leafage / id-20 component cleanup in off-R actor memory (kept native).

In place of (2)-(5), this transform calls pkp_client_ability_credit(comp, move, write_count),
which queues a sequenced AbilityCredit report to the server so the server runs (2)-(5) once
in acting-player scope.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x12d8a0, 0x12d8a0, 0x11dae0),
    (0x1484ec, 0x1484ec, 0x135e6c),
    (0x3277c0, 0x327878, 0x2f85f0),
    (0x32834c, 0x32834c, 0x2f918c),
    (0x328370, 0x328374, 0x2f91b0),
    (0x3283b0, 0x3283b0, 0x2f91f0),
    (0x3283f8, 0x3283f8, 0x2f9204),
    (0x328880, 0x328ab8, 0x2f9680),
    (0x428c40, 0x428c40, 0x3e4c80),
])
owner = 0x328880
hook = "  if (nx_hook_entry(c, 0x7100328880ULL)) return;\n"
lift.change(owner, hook, hook + "  uint8_t pkp_write_count = 0;\n")
lift.cut(owner, "L_7100328a54:", "L_7100328ab8:",
         ("goto L_7100328a7c;", "x23 = c->x[23]; x8 = (uint64_t)(x8 + (x23 << 3));", "wr32(a, (uint32_t)x10);", "L_7100328a7c:",
          "f_71001484ec(c);", "f_710012d8a0(c);", "f_7100428c40(c);"),
         "L_7100328a54: x8 = (uint32_t)((uint32_t)x24 & 0xffULL);\n"
         "  (void)(fx_adds32(F, (uint32_t)x8, ~(uint32_t)59ULL, 1));\n"
         "  if (fx_cc_sub32(F, 8)) goto L_7100328a7c;\n"
         "  pkp_write_count = 1;\n"
         "L_7100328a7c: pkp_client_ability_credit(x19, (uint32_t)x20 & 0xffU, pkp_write_count);\n")

# Diagnostic contacts stop before execution. Keep native post-use cleanup even
# when they must skip both the debit and the separate credit-only path.
lift.change(owner, "L_71003288cc: ", "L_71003288cc: if (pkp_client_dry_use(x19, (uint32_t)x20)) goto L_7100328ab8;\n  ")
lift.before(owner, """extern "C" void pkp_client_ability_credit(uint64_t, uint32_t, uint8_t);
extern "C" bool pkp_client_dry_use(uint64_t, uint32_t);
""")

# Refuse unavailable visitor casts after the game resolves the effective move.
# The same owner also handles form undo. All continuation copies must unwind
# via the game's false-return path before dispatch, debit or credit.
# 3.0.0 resolves it in two steps: a transformed player's form can replace the move, so it is known only behind that.
for body in (0x32834c, 0x328370, 0x3283b0, 0x3283f8):
    if lift.version == 300:
        lift.after(body, "  x25 = (uint64_t)(0x71035fa000ULL);" if body == 0x3283f8 else "nx_site_midhook(c, 0x71003283f8ULL);",
                   "\n  if (pkp_client_cast_unavailable(c->x[22], (uint32_t)c->x[20])) { f_7100328374(c); return; }")
    else:
        move = "\n  x20 = (uint32_t)(0U | (uint32_t)x0);"
        page = "x25 = (uint64_t)(0x7103483000ULL);" + ("" if body == 0x3283f8 else " }")
        lift.change(body, page + move,
                    page + move + "\n  if (pkp_client_cast_unavailable(c->x[22], (uint32_t)x20)) { f_7100328374(c); return; }")
lift.before(0x32834c, 'extern "C" bool pkp_client_cast_unavailable(uint64_t, uint32_t);\n')

# Publish the game's actual mapped result, never the requested move.
selected = "x24 + %dULL" % lift.v(1145, 921)
store = "L_7100327878: x24 = c->x[24]; {  uint64_t a = " + selected + "; wr8(a, (uint32_t)x8);  }"
lift.change(0x3277c0, store, store + "\n  pkp_client_selected(" + selected + ", (uint8_t)x8);")
lift.before(0x3277c0, 'extern "C" void pkp_client_selected(uint64_t, uint8_t);\n')
lift.save()
