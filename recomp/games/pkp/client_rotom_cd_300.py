# SPDX-License-Identifier: GPL-3.0-or-later
"""The buttons of Rotom's CD menu ask the server (#1691).

Rotom belongs to the host, so in a visitor's game its two functions "put this CD in" and "play / stop this CD" give up without a word.
Only the menu's own four calls ask the server, which runs the same functions on its Rotom; the CD table then reaches every player
(shared regions). The game's other calls (the next song, a creature being set up) stay as they are.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

SET, PLAY = 0x43dbd0, 0x43dd74      # layout::kRotomCdSetSlot, kRotomCdPlayCd
CALLS = ((0x103b9cc, 0x103ba2c, SET, 1),        # function of the menu, return address of the call, what it calls, its number for the server
         (0x103bb1c, 0x103bb5c, SET, 1),
         (0x103ce8c, 0x103d134, PLAY, 2),
         (0x103e16c, 0x103e47c, SET, 1))
lift = Lift(__file__, sys.argv[1], [(a, a, None) for a in sorted({x for c in CALLS for x in c[:3]})])
if lift.version == 300:
    lift.top([c[0] for c in CALLS], '\nextern "C" bool pkp_client_rotom_cd(const Ctx* c, uint32_t op);\n')
    for function, back, callee, op in CALLS:
        call = 'f_71%08x(c);' % callee
        lift.change(function, call, 'if (!pkp_client_rotom_cd(c, %d)) %s' % (op, call), line='x30 = 0x71%08xULL;' % back)
lift.save()
