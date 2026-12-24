# SPDX-License-Identifier: GPL-3.0-or-later
"""The rain's work on the ground is the server's: a co-op client only shows the weather.

When the weather changes, and once after a world is loaded, the game notes in the save which weather it is and, for rain, starts a short
countdown to the first patch of wet ground. A game that visits leaves that to its host. The client loads the world before it is a visitor,
so it started the countdown for itself. Its own countdown never runs, and the server's had already ended: the two differed for good.

The client now always takes the visitor's arm. pkp_terminal_weather_shown (world/terminal/pkp_terminal_weather.cpp) logs what the loaded
save says about it.

Apply once to the 201 client lift. The server lift takes no part in it.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x20eb9c, 0x20eb9c, 0x1f829c),
    (0x20edd8, 0x20ee58, 0x1f84a8),
])
own = "\nL_710020edd8: "       # the arm of a game that hosts or plays alone
lift.once(0x20eb9c, "\nL_710020ee58: ")        # where both arms meet
lift.change(0x20eb9c, own, own + "pkp_terminal_weather_shown(); goto L_710020ee58;\n  ")
lift.before(0x20eb9c, 'extern "C" void pkp_terminal_weather_shown();\n')
lift.save()
