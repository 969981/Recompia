# SPDX-License-Identifier: GPL-3.0-or-later
"""Admit only authenticated native Strength requests, and never let the game's own mover lose the object it moves."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x1b4420, 0x1b4420, 0x19fe80),
    (0x1b4ca4, 0x1b4ca4, 0x1a0718),
    (0x1b4d5c, 0x1b4ebc, 0x1a07d4),
    (0x229b20, 0x229b20, 0x211de0),
    (0x5be36c, 0x5be6b4, 0x55950c),
])

# The receiver.
receiver = 0x5be36c
gate = "  if (x20 == 0) goto L_71005be580;"
lift.once(receiver, "L_71005be5d4: x29 = c->x[29]; x0 = (uint64_t)(x29 - 112ULL);", "f_71001b4420(c);",
          "L_71005be6b4: {  uint64_t a = x19 + 76ULL; x2 = (uint64_t)(rd16(a));  }")
lift.change(receiver, gate, gate + "\n  if (!pkp_strength_admitted(c->x[19])) { x21 = 0; goto L_71005be5d4; }")
# A move that failed leaves through the game's own failure arm like a move its checks refused, so the owner is released.
moved = "  x21 = (uint32_t)(fx_cc_sub32(F, 0) ? 0U : 0U + 1);\n"
arm = "  goto L_71005be5d4;\nL_71005be514:"
lift.change(receiver, moved + arm, moved + "  if (!x21) { x19 = c->x[19]; {  uint64_t a = x19 + 78ULL; x3 = (uint64_t)(rd8(a));  } "
                                          "goto L_71005be6b4; }\n" + arm)
# Link the tunnel to this exact receiver. An untransformed host must never accept a request.
lift.before(receiver, """extern "C" bool pkp_strength_session_lift() { return true; }
extern "C" bool pkp_strength_place_lift() { return true; }
extern "C" bool pkp_strength_admitted(uint64_t request);
""")

# The mover. It takes the object away first and only then asks whether it fits at the destination, and it does not look at
# the result of adding it there. While it moves an object for a player, either failure now sends it once more through its own adding
# part with the object's old cell and direction, and it reports a failure. Every other caller keeps the game's behaviour.
mover = 0x1b4420
top = "void f_71001b4420(Ctx *__restrict c) {"
lift.change(mover, top, top + "\n  bool pkp_back = false; uint16_t pkp_part = 0; uint8_t pkp_turn = 0, pkp_side = 0;")
lift.change(mover, "L_71001b4ca4: x1 = (uint64_t)(x29 - 172ULL);",
            "L_71001b4ca4: pkp_part = rd16(x29 - 172ULL); pkp_turn = (uint8_t)x19; pkp_side = (uint8_t)x23;\nx1 = (uint64_t)(x29 - 172ULL);")
nofit = "  if ((uint32_t)x25 == 0) goto L_71001b4ebc;"
lift.change(mover, nofit, "  if ((uint32_t)x0 != 0 && pkp_strength_moving()) goto L_pkp_put_back;\n" + nofit)
# The record as it was at the source. Without a destination of its own the adding part marks the source and gives it back its owner,
# which the receiver's failure arm then releases. Where the mover keeps the source's second coordinate and its caller's destination
# differs: 3.0.0 has a larger frame.
second, destination = lift.v(("c->x[29] - 232ULL", 240), ("x31 + 232ULL", 224))
lift.change(mover, "  goto L_71001b4ebc;\nL_71001b4d5c:", """  goto L_71001b4ebc;
L_pkp_put_back: {
    const uint64_t rec = c->x[29] - 172ULL;
    wr16(rec, pkp_part); wr16(rec + 2, (uint16_t)x21); wr16(rec + 4, (uint16_t)rd64(%s)); wr16(rec + 6, (uint16_t)rd64(c->x[29] - 224ULL));
    wr8(rec + 10, pkp_turn); wr8(rec + 11, pkp_side); wr64(x31 + %dULL, 0);
    pkp_back = true;
  }
L_71001b4d5c:""" % (second, destination))
lift.change(mover, "  x5 = (uint32_t)(0U | 0U);\n  x7 = (uint64_t)(0ULL | 0ULL);\n  x23 = (uint32_t)(0x1ULL);",
            "  x5 = (uint32_t)(pkp_back ? 1U : 0U);\n  x7 = (uint64_t)(0ULL | 0ULL);\n  x23 = (uint32_t)(0x1ULL);")
lift.after(mover, "  x30 = 0x71001b4d90ULL;", "\n  if (pkp_back) pkp_strength_put_back(c->x[0] & 1);"
           "\n  else if (!(c->x[0] & 1) && pkp_strength_moving()) goto L_pkp_put_back;")
lift.change(mover, "L_71001b4ebc: x0 = (uint32_t)(0U | (uint32_t)x23);", "L_71001b4ebc: x0 = (uint32_t)(pkp_back ? 0U : (uint32_t)x23);")
lift.before(mover, 'extern "C" bool pkp_strength_moving();\nextern "C" void pkp_strength_put_back(bool placed);\n')
lift.save()
