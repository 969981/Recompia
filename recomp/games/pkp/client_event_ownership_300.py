# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep the actors of stand trades, cooking and workbench results on the server (#1527, #1534, #1587).

These events run in the local game. The stand screen sends the trade itself and cooking has already
sent the ingredients. The workbench reply has settled the order before the game shows its result.
None needs to take control of a creature to show it. At both ends of the
event use the native path without a transfer. The item requests and event cleanup stay online.
Other events may change shared progress and must still go through the server.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x39f44, 0x39f44, None), (0x4c81a0, 0x4c9484, None), (0x4d3280, 0x4d3d40, None),
])
if lift.version == 300:
    # The setup loop also has two entries at hook sites. In all three, and at event end,
    # the saved x19 is the runner. Some lifted entries reload the local x19 only later.
    setup = (0x4c81a0, 0x4c93ec, 0x4c9444)
    end = 0x4d3280
    lift.top((*setup, end), """
static inline bool pkp_event_keeps_server_owner(uint16_t event) {
    return event == 0xdfb || event == 0xe1d || event == 0xea2 || event == 0xe76 || event == 0x108d;
}
""")
    check = "f_7100039f44(c); if (pkp_event_keeps_server_owner(rd16(c->x[19] + 16ULL))) c->x[0] = 0;"
    for function in setup:
        lift.change(function, "f_7100039f44(c);", check, line="x30 = 0x71004c9484ULL;")
    lift.change(end, "f_7100039f44(c);", check, line="x30 = 0x71004d3d40ULL;")
lift.save()
