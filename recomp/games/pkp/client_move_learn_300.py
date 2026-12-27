# SPDX-License-Identifier: GPL-3.0-or-later
"""A meal that teaches a move, eaten by this player: the server learns it (#1605).

The meal's own step asks whether this game is a visitor's. The host learns the move for the world and sees the "learned a move" event;
a visitor only gets a mark of its own session and a line of text, and nothing is sent. So in co-op, where everyone is a visitor, nobody ever
learns the move and the story waits for it for good. Here this player's own meal takes the host's arm, and the call in which the host
learns becomes a request: the learned moves are the server's to write. The rest of the step (which move, the "already
learned" text, the uses the meal gives and the selection of the move) stays as it is. Another player's body keeps the visitor's arm.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x39f44, 0x39f44, None), (0x3f9cb0, 0x3f9cb0, None), (0x60ddc0, 0x60e32c, None),
])
if lift.version == 300:
    meal = 0x60ddc0
    lift.top((meal,), """
extern "C" bool pkp_client_own_meal(uint64_t player);
extern "C" bool pkp_client_move_learned(uint64_t player, uint32_t move);
""")
    # x19 is the player who eats
    lift.change(meal, "f_7100039f44(c);", "f_7100039f44(c); if (pkp_client_own_meal(x19)) c->x[0] = 0;", line="x30 = 0x710060de34ULL;")
    lift.change(meal, "f_71003f9cb0(c);", "if (!pkp_client_move_learned(x19, (uint32_t)x1)) f_71003f9cb0(c);", line="x30 = 0x710060e32cULL;")
lift.save()
