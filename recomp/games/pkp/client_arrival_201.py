# SPDX-License-Identifier: GPL-3.0-or-later
"""Leave the scene with a new creature to the server.

When the host lets a visitor meet a new creature, the visitor's game starts the scene itself and then lets its player go. In co-op
the scene is the world's: the server plays it for that player as a talk. The receiver keeps everything else it does.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x1e0904, 0x1e0904, 0x1ca554),
    (0x5bf208, 0x5bf24c, 0x55a39c),
])
lift.change(0x5bf208, """
  {  uint64_t a = x19 + 52ULL; x1 = (uint32_t)((int64_t)(int8_t)rd8(a));  }
  x2 = (uint32_t)(0x1ULL);
  x3 = (uint32_t)(0U | 0U);
  x30 = 0x71005bf24cULL; { c->x[0] = x0; c->x[1] = x1; c->x[2] = x2; c->x[3] = x3; c->x[8] = x8; c->x[30] = x30; f_71001e0904(c); }
""", "\n  pkp_client_newcomer_given((uint32_t)rd8(x19 + 52ULL));  // The server plays the scene.\n")
# The runtime links this definition, so a client lift without the change cannot be linked and start the scene twice.
lift.before(0x5bf208, """extern "C" bool pkp_newcomer_scene_lift() { return true; }
extern "C" void pkp_client_newcomer_given(uint32_t row);
""")
lift.save()
