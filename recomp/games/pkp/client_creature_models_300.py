# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: the end of the creature update asks for models and movements, and runs alone on the co-op client.

Apply once to the client lift/main. The server lift stays pristine.

The client replaces the creature update, because other players and creatures only show here what the server decided. One part of it
is still needed: which bodies may ask for their movement data next. In 2.0.1a that is a function of its own (0x288e80), which the
client calls. In 3.0.0 it stands at the end of the update itself (0x2b09a0, from 0x2b0ba0 on). So on the client the update goes from
its first lines straight to that end. Nothing on the client asks for the whole update: its only caller is cut there.

Once a second that end also chooses, by the distance to the players, which bodies get their model and movement data and which give them
back (0x2b3ca0). A visitor's game gets that choice from its host, which our server does not send, and here every player is a visitor: whatever was far away when the player joined was
never drawn until the next join. The choice only decides what this game draws, so both places that ask "is this a visitor" get a no.
The session itself keeps its value: other threads read it.

2.0.1a needs no change.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift, Only          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x39f44, 0x39f44, 0x376c4), (0xb1224, 0xb1224, 0xa87a4), (0x2b09a0, 0x2b0dd0, 0x288c80)])
if lift.version == 300:
    update = 0x2b09a0
    lift.change(update, "f_71000b1224(c); ", "/* client_creature_models_300 */ ", "x30 = 0x71002b09f8ULL;")
    lift.change(update, "  x22 = (uint32_t)(0x58ULL);\n  goto L_71002b0a0c;\n", "  goto L_71002b0ba0; /* client_creature_models_300 */\n")
    for function in (update, Only(0x2b3ca0)):
        lift.change(function, "f_7100039f44(c);", "c->x[0] = 0; /* client_creature_models_300: not a visitor */")
lift.save()
