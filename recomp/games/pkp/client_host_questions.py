# SPDX-License-Identifier: GPL-3.0-or-later
"""Questions the game asks only of the host, answered alike for every player.

On the dedicated server no player is the host. Two things the game keeps from a visitor have no reason to stay the host's there: four
recipes before their unlock, and, on a Dream Island, building kits, placing a building and one class of objects. Each edit changes only
the answer the game reads; what follows is the game's own code, and the server, which is the host, takes the request.

"Is this block a dig spot?" leaves out the story's dig spots for a visitor. The cracks on such a block then took the place of its light, and
the light stayed in the air after the block was gone (#1695).

Apply once to the client lift/main. The server lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1])
# The craft list: "is this a visitor?", asked while unlock 77 is not set.
lift.change(0xb9b2f8, "f_7100039f44(c);", "f_7100039f44(c); c->x[0] = 0; /* client_host_questions: as the host */",
            line="x30 = 0x7100b9b358ULL;")
# Dream Islands, in a session: "is this the host?" before a building kit opens and before a building is placed.
for function, back in ((0x918580, "x30 = 0x71009187c0ULL;"), (0x930d6c, "x30 = 0x7100931128ULL;"),
                       (0x9333d8, "x30 = 0x7100933508ULL;")):
    lift.change(function, "f_71000aca5c(c);", "f_71000aca5c(c); c->x[0] = 1; /* client_host_questions: as the host */",
                line=back)
# The same question read straight from the challenge manager's flags, before an object of class 0xa is used.
lift.change(0x1bf3fc, "  if (((x8 >> 1) & 1) == 0) goto L_71001bf728;\n",
            "  /* client_host_questions: not only the host */\n")
# "Is there a dig spot in this cell?": the visitor check before the story's own list.
lift.change(0xa48ec0, "f_7100039f44(c);", "f_7100039f44(c); c->x[0] = 0; /* client_host_questions: as the host */",
            line="x30 = 0x7100a48fa8ULL;")
# Story photo contest (R + 0x4b0d14..0x4b0d1e, synced by the server): all five getters bail out on GM+0xb0 bit 2 (visitor),
# blocking "Ask Pokemon to Model" on the Snapshot Stage during the first Trendy Pic quest.
for function, target in ((0x126dd0, "L_7100126eac"), (0x126ebc, "L_7100126f10"), (0x126f38, "L_7100126f8c"),
                         (0x126f98, "L_7100127020"), (0x127030, "L_7100127104"), (0x127030, "L_71001270f0")):
    lift.change(function, "  if (((x8 >> 2) & 1) != 0) goto %s;\n" % target,
                "  /* client_host_questions: read synced story photo contest */\n")
# Snapshot Stage "Ask Pokemon to Model" gate (0x8d8680) and "Remove all items from the stage" (0x8d9fc0): answer as the host.
for function, back in ((0x8d8680, "x30 = 0x71008d89e0ULL;"), (0x8d9fc0, "x30 = 0x71008da004ULL;")):
    lift.change(function, "f_7100039f44(c);", "f_7100039f44(c); c->x[0] = 0; /* client_host_questions: as the host */",
                line=back)
# Snapshot Stage clear worker (0x8d6300): on a co-op client, ask the server to clear the stage instead of mutating locally.
lift.before(0x8d6300, 'extern "C" bool pkp_client_stage_clear(Ctx* c, uint64_t obj);\n')
lift.enter(0x8d6300, "\n  if (pkp_client_stage_clear(c, c->x[0])) return;")
lift.save()
