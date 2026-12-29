# SPDX-License-Identifier: GPL-3.0-or-later
"""Questions the game asks only of the host, answered alike for every player.

On the dedicated server no player is the host. Two things the game keeps from a visitor have no reason to stay the host's there: four
recipes before their unlock, and, on a Dream Island, building kits, placing a building and one class of objects. Each edit changes only
the answer the game reads; what follows is the game's own code, and the server, which is the host, takes the request.

"Is this block a dig spot?" leaves out the story's dig spots for a visitor. The cracks on such a block then took the place of its light, and
the light stayed in the air after the block was gone (#1695).

2.0.1a needs no change here. Apply once to the client lift/main. The server lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(a, b, None) for a, b in (
    (0x39f44, 0x39f44), (0xaca5c, 0xaca5c), (0x1bf3fc, 0x1bfb00), (0x918580, 0x919000), (0x930d6c, 0x931900),
    (0x9333d8, 0x933600), (0xa48ec0, 0xa49050), (0xb9b2f8, 0xb9b43c))])
if lift.version == 300:
    # The craft list: "is this a visitor?", asked while unlock 77 is not set.
    lift.change(0xb9b2f8, "f_7100039f44(c);", "f_7100039f44(c); c->x[0] = 0; /* client_host_questions_300: as the host */",
                line="x30 = 0x7100b9b358ULL;")
    # Dream Islands, in a session: "is this the host?" before a building kit opens and before a building is placed.
    for function, back in ((0x918580, "x30 = 0x71009187c0ULL;"), (0x930d6c, "x30 = 0x7100931128ULL;"),
                           (0x9333d8, "x30 = 0x7100933508ULL;")):
        lift.change(function, "f_71000aca5c(c);", "f_71000aca5c(c); c->x[0] = 1; /* client_host_questions_300: as the host */",
                    line=back)
    # The same question read straight from the challenge manager's flags, before an object of class 0xa is used.
    lift.change(0x1bf3fc, "  if (((x8 >> 1) & 1) == 0) goto L_71001bf728;\n",
                "  /* client_host_questions_300: not only the host */\n")
    # "Is there a dig spot in this cell?": the visitor check before the story's own list.
    lift.change(0xa48ec0, "f_7100039f44(c);", "f_7100039f44(c); c->x[0] = 0; /* client_host_questions_300: as the host */",
                line="x30 = 0x7100a48fa8ULL;")
lift.save()
