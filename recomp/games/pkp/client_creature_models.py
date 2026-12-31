# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: the end of the creature update asks for models and movements, and runs alone on the co-op client.

Apply once to the client lift/main. The server lift stays pristine.

The client replaces the creature update, because other players and creatures only show here what the server decided. One part of it
is still needed: which bodies may ask for their movement data next. That stands at the end of the update
itself (0x2b09a0, from 0x2b0ba0 on). So on the client the update goes from its first lines straight to that end. Nothing on the client asks for the whole update: its only caller is cut there.

Once a second that end also chooses, by the distance to the players, which bodies get their model and movement data and which give them
back (0x2b3ca0). A visitor's game gets that choice from its host, which our server does not send, and here every player is a visitor: whatever was far away when the player joined was
never drawn until the next join. The choice only decides what this game draws, so both places that ask "is this a visitor" get a no.
The session itself keeps its value: other threads read it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1])
update = 0x2b09a0
lift.change(update, "f_71000b1224(c); ", "/* client_creature_models */ ", "x30 = 0x71002b09f8ULL;")
lift.change(update, "  x22 = (uint32_t)(0x58ULL);\n  goto L_71002b0a0c;\n", "  goto L_71002b0ba0; /* client_creature_models */\n")
for function in (update, 0x2b3ca0):
    lift.change(function, "f_7100039f44(c);", "c->x[0] = 0; /* client_creature_models: not a visitor */")

# #1529: the original pre-step consumes model requests and then fades. In between it runs actions and Link Play,
# which belong to the server. Keep just the model work on creatures (actor id kind 2). Players still run all of it.
creature = "(rd16(x19 + 0x2a10ULL) >> 12) == 2"
# Keep the data bit and virtual readiness checks ahead of the native cleanup of the old model's handles.
after_load = "if (((x8 >> 7) & 1) == 0) goto L_710028faf8;"
ready = "x0 = c->x[0]; if ((uint32_t)x0 == 0) goto L_710028fcb0;"
lift.change(0x28f9a4, after_load, f"if ({creature}) goto L_710028fa20;\n  " + after_load)
lift.change(0x28f9a4, ready, ready + f"\n  if ({creature}) goto L_710028fca8;")

# Load would also restart the previous action. Giveback would update the mode 13 record in the game manager.
for function, condition, target in ((0x2a1880, 8, "L_71002a1920"), (0x2a1a80, 1, "L_71002a1cf8")):
    branch = f"fx_cc_sub32(F, {condition})"
    lift.change(function, f"if ({branch}) goto {target};", f"if ({creature} || {branch}) goto {target};")
lift.save()
