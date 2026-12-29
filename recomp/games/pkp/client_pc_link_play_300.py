# SPDX-License-Identifier: GPL-3.0-or-later
"""The co-op client can answer whether a line of the PC's main menu is open (world/terminal/pkp_terminal_pc.cpp): a hook point at the start
of the game's own question. Link Play stays closed in co-op (#1694), every other line is the game's own answer.

2.0.1a needs no change here. Apply once to the client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

ENABLED = 0xffb620                  # layout::kPcEntryEnabled
lift = Lift(__file__, sys.argv[1], [(ENABLED, ENABLED, None)])
if lift.version == 300:
    lift.change(ENABLED, lift.head(ENABLED), lift.head(ENABLED) + "\n  if (nx_hook_entry(c, 0x71%08xULL)) return;" % ENABLED)
lift.save()
