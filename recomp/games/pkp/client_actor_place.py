# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: the place and heading of players and resident creatures stay on their own body.

Apply once to the client lift/main. The server lift stays pristine.

The game keeps two places in the save: the own player's (R+0x75fb10, heading R+0x75fb30) and every resident's
(CharacterStatus, R+0x855ce0). The save is server-owned, so on the client these functions use the copy the game
already keeps on the actor (+0x20c0, +0x2404). Everything else in them stays the game's own:

  player    SetPosition 0x312760, GetPosition 0x3129c8, SetHeading 0x312c58, GetHeading 0x312d64
  resident  SetPosition 0x2c76b4, GetPosition 0x6e2d54, SetHeading 0x2c77e4, GetHeading 0x6e2d84
  camera    0x893a0: only the three view values for the save (R+0x6ed4c0..+0x6ed4c8) are left out

A heading is stored on the actor by the same function a few steps later, after the wrap to +-pi, so its save write
is left out. A place is redirected instead: the later write goes through a lookup by actor id, and the save write
was the one that could not miss.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1])
note = "/* client_actor_place */"
# On the actor: where its body record starts, the place in it, the heading.
record, place, heading = 8688, 8704, 9644

# camera
view = 0x893a0
lift.cut(view, "L_7100089448: x8 = (uint64_t)(0x71036e3000ULL);\n", "L_71000894f8:",
         ("f_71012861b0(c)", "  x8 = (uint64_t)(x8 + 7262208ULL);\n", "  x8 = (uint64_t)(x8 + 1216ULL);\n",
          "  {  uint64_t a = x8 + 0ULL; wrv(a, &c->v[0], 4);  }\n"),
         "L_7100089448: %s\n  goto L_71000894f8;\n" % note)

# resident
lift.change(0x2c76b4, "  x8 = (uint64_t)(fx_cc_sub32(F, 3) ? x9 : x8);\n", "  x8 = (uint64_t)(x19 + %dULL); %s\n" % (record, note))
lift.change(0x2c77e4, "  {  uint64_t a = x9 + 32ULL; wrv(a, &c->v[0], 4);  }\n", "  %s\n" % note)
lift.change(0x6e2d54, "  x0 = (uint64_t)(x8 + 16ULL);\n", "  x0 = (uint64_t)(x0 + %dULL); %s\n" % (place, note))
lift.change(0x6e2d84, "  {  uint64_t a = x8 + 32ULL; c->v[0] = rdv(a, 4);  }\n",
            "  {  uint64_t a = x0 + %dULL; c->v[0] = rdv(a, 4);  } %s\n" % (heading, note))

# player
root = "  {  uint64_t a = x8 + 0ULL; x8 = (uint64_t)(rd64(a));  }\n"
lift.cut(0x312760, "  x8 = (uint64_t)(x8 + 3704ULL);\n" + root, "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x23);  }\n",
         ("  x8 = (uint64_t)(x8 + 7729152ULL);\n", "  x8 = (uint64_t)(x8 + 2832ULL);\n"),
         "  x8 = (uint64_t)(x19 + %dULL); %s\n" % (place, note))
lift.change(0x3129c8, "  x0 = (uint64_t)(fx_cc_sub32(F, 0) ? x9 : x8);\n", "  x0 = (uint64_t)(x9); %s\n" % note)
lift.change(0x312c58, "  {  uint64_t a = x8 + ((uint64_t)x9); wrv(a, &c->v[8], 4);  }\n", "  %s\n" % note)
lift.change(0x312d64, "  x8 = (uint64_t)(fx_cc_sub32(F, 0) ? x9 : x8);\n", "  x8 = (uint64_t)(x9); %s\n" % note)
lift.save()
