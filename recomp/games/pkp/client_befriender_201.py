# SPDX-License-Identifier: GPL-3.0-or-later
"""Leave who befriended a creature to the server.

When a creature loads, the game writes the owner's own ID over the befriender in its friendship record. It skips this while it is
online, but a co-op client loads its creatures before it is marked online, and then claimed every creature for its own player.
A co-op client never owns that record, so it always leaves the function where an online game does.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x20f10, 0x20f10, 0x207b0),
    (0x2ccec4, 0x2cd084, 0x2a32d0),
])
steps = ("\nL_71002cd054:", "f_7100020f10(c);", "x0 = c->x[0]; if (((x0 >> 0) & 1) == 0) goto L_71002cd084;", "\nL_71002cd084:")
lift.once(0x2ccec4, *steps)
if sorted(steps, key=lambda s: lift.body(0x2ccec4).index(lift.t(s))) != list(steps):
    lift.stop("the question whether the game is online does not come where it was")
lift.change(0x2ccec4, steps[2], "x0 = c->x[0]; goto L_71002cd054;  // The server owns the befriender.")
lift.save()
