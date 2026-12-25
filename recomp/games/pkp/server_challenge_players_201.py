# SPDX-License-Identifier: GPL-3.0-or-later
"""The world itself takes part in its challenges on the dedicated server.

A challenge keeps a record of who takes part, and only one with this world's own record in it can be completed. Online the game makes
those records from the members of its network session. The dedicated server has no such session, so nobody was recorded and a daily
challenge stayed at 3 of 3 without ever being done. For the same reason no claim got its date. All progress belongs to the world, so
these places now always take the arm the game takes when it plays offline: it records this world.

The daily challenges for one player close while several are online, and those for several while one is. The game's check closes a claimed
one as well and claims it again on its next round, from the date in its record, over and over. A claimed one now stays claimed.

pkp_challenge_own_record (world/server/pkp_world_challenge_players.cpp) logs it. A server built from a lift without this script does not
run the arm and does not log the line.

Apply once to the server lift/main. The client lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x20f10, 0x20f10, 0x207b0),
    (0xaca5c, 0xaca5c, 0xa40bc),
    (0x6aa920, 0x6aac28, 0x631220),
    (0x6b4894, 0x6b4ba0, 0x63a634),
])
# function -> (the question whether other players could be there, the number the log gets: pkp_world_challenge_players.cpp)
PLACES = {
    0x6b4894: ("f_71000aca5c(c);", 0),   # someone takes part
    0x6b4ba0: ("f_7100020f10(c);", 1),   # the date of a claim
}
for function, (question, what) in PLACES.items():
    lift.change(function, question, "pkp_challenge_own_record(%du, c->x[19]); c->x[0] = 0;" % what)
lift.before(0x6b4894, 'extern "C" void pkp_challenge_own_record(uint32_t what, uint64_t id);\n')
# The check, and right after it: closing one that is open or done (x22: its state).
check = "  if (fx_cc_sub32(F, 0)) goto L_71006aac28;\n  if (((x0 >> 0) & 1) == 0) goto L_71006aac28;\n"
lift.change(0x6aa920, check, check + "  if ((uint32_t)x22 == 4) goto L_71006aac28;   /* claimed */\n")
lift.save()
