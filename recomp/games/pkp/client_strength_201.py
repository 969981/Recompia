# SPDX-License-Identifier: GPL-3.0-or-later
"""Only enter a native Strength pickup or placement wait if the reliable tunnel accepted the request."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x2f70a0, 0x2f70a0, 0x2cb584),
    (0x4594f4, 0x4594f4, 0x4112d0),
    (0x459b6c, 0x459cc0, 0x411940),
    (0x459f80, 0x459f80, 0x411d54),
    (0x45a2b4, 0x45a2b4, 0x412084),
    (0x45a478, 0x45a478, 0x412244),
])
# The wait is an input lock. 3.0.0 gives it a third argument.
lock = "  x0 = (uint32_t)(0x1ULL);\n  x1 = (uint32_t)(0U | 0U);\n" + lift.v("  x2 = (uint32_t)(0U | 0U);\n", "")
gate = "  if (((x9 >> 0) & 1) != 0) goto L_7100459cc0;"
lift.change(0x4594f4, gate, gate + "\n  if (!pkp_strength_ready()) goto L_7100459cc0;")
send = "f_71002f70a0(c);"
lift.change(0x4594f4, send, "pkp_strength_begin(x0); " + send)
wait = lock + "  x30 = 0x7100459b6cULL;"
lift.change(0x4594f4, wait, "  if (!pkp_strength_sent()) goto L_7100459cc0;\n" + wait)
# placement: the visitor sends the game's own placement request through the same gates as the pickup. The
# native wait has no deadline and only the host's reply releases it, so the wait is entered only after the reliable tunnel queued
# the request. Queuing does not guarantee a reply (a refused binding, a receiver exit, a lost or mismatched reply), so the tunnel
# arms its own monotonic reply deadline at that point and ends the session on expiry (pkp_terminal_tunnel.cpp). A refused send
# leaves through the normal epilogue.
visitor = "  if (((x0 >> 0) & 1) == 0) goto L_710045a2b4;\n  x0 = (uint64_t)(0ULL | x20);"
lift.change(0x459f80, visitor, visitor.replace("\n", "\n  if (!pkp_strength_ready()) goto L_710045a2b4;\n", 1))
lift.change(0x459f80, send, "pkp_strength_begin(x0); " + send)
wait = lock + "  x30 = 0x710045a478ULL;"
lift.change(0x459f80, wait, "  if (!pkp_strength_sent()) goto L_710045a2b4;\n" + wait)
# The runtime links this definition, so a client lift without these gates (untransformed, or the pickup-only
# transform that cut placement) cannot link a runtime that arms the reply deadline only at pkp_strength_sent().
lift.before(0x4594f4, """extern "C" bool pkp_strength_sender_lift() { return true; }
extern "C" bool pkp_strength_ready();
extern "C" void pkp_strength_begin(uint64_t msg);
extern "C" bool pkp_strength_sent();
""")
lift.save()
