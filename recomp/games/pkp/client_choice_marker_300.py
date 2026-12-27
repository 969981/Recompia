# SPDX-License-Identifier: GPL-3.0-or-later
"""The co-op client can answer the game's message body for one call of its own (world/terminal/pkp_terminal_choice_marker.cpp): a hook point
at its start. The game's own messages run as before.

2.0.1a needs no change here. Apply once to the client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

BODY = 0x49e060                     # layout::kMessageBody
lift = Lift(__file__, sys.argv[1], [(BODY, BODY, None)])
if lift.version == 300:
    lift.change(BODY, lift.head(BODY), lift.head(BODY) + "\n  if (nx_hook_entry(c, 0x71%08xULL)) return;" % BODY)
lift.save()
