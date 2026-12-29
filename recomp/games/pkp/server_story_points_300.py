# SPDX-License-Identifier: GPL-3.0-or-later
"""Steps of the game that look at the one player of a solo game get a hook point at their start on the dedicated server.

- The box around a legendary creature that starts its scene and music: asked for every player (world/server/pkp_world_story_players.cpp, #1673).
- A creature's wish to bring a thank-you gift: only for the log (same file, #1711).
- The step that makes the shimmering traces: left to the players' own games (world/server/pkp_world_habitat_sync.cpp, #1693).

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

STEPS = (0x7e2408,                  # layout::kLegendEncounter
         0x3eb348,                  # layout::kResidentThankReady
         0x1d7168)                  # layout::kTraceSpawnStep
lift = Lift(__file__, sys.argv[1], [(f, f, None) for f in STEPS])
if lift.version == 300:
    for f in STEPS:
        lift.change(f, lift.head(f), lift.head(f) + "\n  if (nx_hook_entry(c, 0x71%08xULL)) return;" % f)
lift.save()
