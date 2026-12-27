# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: one part of the game's world step stays out of the co-op client.

Apply once to the 201 client lift/main copy (c_057.cpp). The server lift stays pristine.

The client runs the game's whole world step (0x9c9700). This part of it writes to the save and asks the host for
something no lane has connected yet, so its call is left out here, at its caller:

  0x9b5fe0  a visitor's photos: writes the photo list and sends the pictures to the host

The call stands alone: the function returns nothing the step uses, so only the call itself goes. The Dream Island part
(0x99a988) is called as in the game; pkp_terminal_frame.cpp lets it run only while the client builds an island.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0xa815e0, 0xa815e0, 0x9b5fe0),
    (0xaa7ec0, 0xaa7ec0, 0x9c9700),
])
lift.change(0xaa7ec0, "f_7100a815e0(c);", "/* client_world_step_201 */")
lift.save()
