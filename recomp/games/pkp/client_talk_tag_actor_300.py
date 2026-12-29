# SPDX-License-Identifier: GPL-3.0-or-later
"""The co-op client's text writer resolves inline dialogue tag actor slots (<$motion>, <$comeff>, <$facial>, <$voicel>) via
f_71004bb3f0 (world/terminal/pkp_terminal_talk.cpp). When a server talk runs, the client's lane 0 runner is idle, so this entry hook
temporarily installs the server's runner register image around the lookup (#1706).

2.0.1a needs no change here. Apply once to the client lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

TAG_ACTOR = 0x4bb3f0                # layout::kTalkTagActor
lift = Lift(__file__, sys.argv[1], [(TAG_ACTOR, TAG_ACTOR, None)])
if lift.version == 300:
    lift.change(TAG_ACTOR, lift.head(TAG_ACTOR), lift.head(TAG_ACTOR) + "\n  if (nx_hook_entry(c, 0x71%08xULL)) return;" % TAG_ACTOR)
lift.save()
