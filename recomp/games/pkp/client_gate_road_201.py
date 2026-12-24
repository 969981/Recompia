# SPDX-License-Identifier: GPL-3.0-or-later
"""The road through an area gate asks the server, for every player.

Where the road into another area begins, the game that hosts offers its players the trip. A game that visits only turns its player back
and says to go with the host. On a dedicated server every player visits, so nobody could leave by such a road.

The visitor's arm now asks the server for the trip (pkp_terminal_gate_road, world/terminal/pkp_terminal_travel.cpp). The player still
turns back with the game's own scene, so nobody walks on past the area while the server decides; the line about the host is left out.
With a story creature along, the arm joins the game's own refusal instead, as at a gate's door.

A co-op client always takes the visitor's arm. While its player is being placed the session is closed for a moment, and the game would
then offer the trip as a host does: a question whose vote nobody answers, with the player locked until it ends.

Apply once to the client lift/main. The server lift takes no part in it.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x4b2060, 0x4b2060, 0x463440),
    (0x859960, 0x85a07c, 0x7cc180),
])
ROAD = 0x859960
VISITOR = "x30 = 0x7100859d24ULL;"            # the question whether this game visits, at the start of the arm
HOSTS = "\n  if (((x0 >> 0) & 1) == 0) goto L_7100859dc4;\n"   # no visitor: on to the arm that offers the trip
TURN_BACK = "f_71004b2060(c);"
END = "L_7100859c38"
FOLLOWER = "L_710085a07c"                     # the refusal for a story creature, which also turns the player back

lift.once(ROAD, VISITOR, "\n" + END + ": ", "\n" + FOLLOWER + ": ", HOSTS)
body = lift.body(ROAD)
arm = body.index(lift.t(VISITOR))
line = body.find(lift.t(TURN_BACK), arm)
first = body.rfind("\n  x20 = c->x[20];", arm, line) + 1     # the turn back's arguments begin here, behind the busy tests
after = body.find("\n", line) + 1
if line < 0 or not first or len(re.findall(r"\bgoto\b", body[arm:first])) != 3 or "goto" in body[first:after] or "\nL_" in body[arm:after]:
    lift.stop("the visitor's arm of the gate's road is not as expected")
if not arm < body.index(lift.t(HOSTS)) < first:
    lift.stop("the visitor test of the gate's road is not as expected")
ask = "  if (pkp_terminal_gate_road(c, (uint32_t)x19, (uint32_t)x21)) { x29 = c->x[29]; x31 = c->x[31]; goto %s; }\n" % FOLLOWER
lift.set(ROAD, body[:first] + lift.t(ask) + body[first:after] + lift.t("  goto %s;\n" % END) + body[after:])
lift.change(ROAD, HOSTS, "\n")
lift.before(ROAD, 'extern "C" bool pkp_terminal_gate_road(Ctx *, uint32_t, uint32_t);\n')
lift.save()
