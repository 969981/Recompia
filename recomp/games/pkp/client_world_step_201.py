# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: two parts of the game's world step stay out of the co-op client.

Apply once to the 201 client lift/main copy (c_057.cpp). The server lift stays pristine.

The client runs the game's whole world step (0x9c9700). These two parts of it write to the save or ask the host for
something no lane has connected yet, so their calls are left out here, at their caller:

  0x99a988  Dream Island: starts a change of area and writes its state to the save
  0x9b5fe0  a visitor's photos: writes the photo list and sends the pictures to the host

Each call stands alone: the function returns nothing the step uses, so only the call itself goes.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0xa65448, 0xa65448, 0x99a988),
    (0xa815e0, 0xa815e0, 0x9b5fe0),
    (0xaa7ec0, 0xaa7ec0, 0x9c9700),
])
for call in ("f_7100a65448(c);", "f_7100a815e0(c);"):
    lift.change(0xaa7ec0, call, "/* client_world_step_201 */")
lift.save()
