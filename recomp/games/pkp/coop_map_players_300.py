# SPDX-License-Identifier: GPL-3.0-or-later
"""The map's step takes any of the four players, not only the two at one machine. For both co-op programs.

0x1161400(map, which) uncovers the ground round one player. `which` was 0 or 1, and the last place it compares with was always the first of
the four the map keeps. Now it is 0 to 3: that player of the player manager, with its own last place. The layer the map screen shows stays
the one of player 0; the others are compared with the layer of their own last place. The game itself only ever passes 0, for which nothing
changes.

2.0.1a has no such call from the runtime and stays as it is. Apply once to each co-op lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [(0x1161400, 0x1161618, None), (0x1161620, 0x11619bc, None)])
if lift.version == 300:
    # `which` is x1 up to here in both functions, then x20 in the first one.
    second = "x8 = (uint64_t)(x8 + 64ULL);"
    for function in (0x1161400, 0x1161620):
        lift.change(function, second, "x8 = (uint64_t)(x8 + 56ULL + 8ULL * (x1 & 3ULL));")
    layer = "{  uint64_t a = x19 + 13ULL; x8 = (uint64_t)(rd8(a));  }"
    # A last place without a layer is one an arrival cleared; the shown layer starts at 1 there.
    lift.change(0x1161400, layer, layer + "\n  if (x20 & 3ULL) { x8 = rd8(x19 + 18ULL + 6ULL * (x20 & 3ULL)); if (!x8) x8 = 1; }")
    shown = "wr8(a, (uint32_t)x2);  }"
    lift.change(0x1161400, "{  uint64_t a = x19 + 13ULL; " + shown, "if (!(x20 & 3ULL)) {  uint64_t a = x19 + 13ULL; " + shown)
    lift.change(0x1161400, "x2 = (uint32_t)(0U | 0U);", "x2 = (uint32_t)(x20 & 3ULL);")
lift.save()
