# SPDX-License-Identifier: GPL-3.0-or-later
"""The preview of a building kit ("Visualize") shows the finished building in this player's own world (#1635).

One step of the game puts the previewed building there and takes it away again. It marks everything it changes as local, so neither a host
nor a visitor ever tells anybody. In co-op this game's cells and parts belong to the server and its own writes to them are held back, so the
building never appeared. For the length of this step they are let through; nothing is sent and the server's world stays as it is.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x816a70, 0x816a70, None)])
if lift.version == 300:
    # x0 the cell, w2 the kind, w3 take it away, w4 for this player only (both callers ask for that)
    lift.top((0x816a70,), '\nextern "C" bool pkp_client_building_preview(const Ctx* c, bool begin);\n')
    lift.enter(0x816a70, """
  struct PreviewEnd {
    const Ctx* ctx;
    ~PreviewEnd() { if (ctx) pkp_client_building_preview(ctx, false); }
  } preview_end{(c->x[4] & 1) && pkp_client_building_preview(c, true) ? c : nullptr};""")
lift.save()
