# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: the place and heading of players and resident creatures stay on their own body.

Apply once to the client lift/main. The server lift stays pristine.

The game keeps two places in the save: the own player's (R+0x7419f0, heading R+0x741a10) and every resident's
(CharacterStatus, R+0x835af0). The save is server-owned, so on the client these functions use the copy the game
already keeps on the actor (+0x20c0, +0x2404). Everything else in them stays the game's own:

  player    SetPosition 0x2e3e1c, GetPosition 0x2e4084, SetHeading 0x2e4314, GetHeading 0x2e4420
  resident  SetPosition 0x29e100, GetPosition 0x666b68, SetHeading 0x29e230, GetHeading 0x666b98
  camera    0x83b40: only the three view values for the save (R+0x6cfde0..+0x6cfde8) are left out

A heading is stored on the actor by the same function a few steps later, after the wrap to +-pi, so its save write
is left out. A place is redirected instead: the later write goes through a lookup by actor id, and the save write
was the one that could not miss.

The addresses in this text are those of 2.0.1a; the code below has those of 3.0.0.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x893a0, 0x894f8, 0x83b40),
    (0x2c76b4, 0x2c77e4, 0x29e100),
    (0x312760, 0x312d64, 0x2e3e1c),
    (0x6e2d54, 0x6e2d84, 0x666b68),
    (0x12861b0, 0x12861b0, 0x113ff10),
])
note = "/* client_actor_place_201 */"
# On the actor: where its body record starts, the place in it, the heading.
record, place, heading = lift.v((8688, 8704, 9644), (8368, 8384, 9220))

# camera
view = 0x893a0
lift.cut(view, "L_7100089448: x8 = (uint64_t)(%s);\n" % lift.v("0x71036e3000ULL", "0x7103561000ULL"), "L_71000894f8:",
         ("f_71012861b0(c)", "  x8 = (uint64_t)(x8 + %dULL);\n" % lift.v(7262208, 7139328), "  x8 = (uint64_t)(x8 + %dULL);\n" % lift.v(1216, 3552),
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
lift.cut(0x312760, "  x8 = (uint64_t)(x8 + %dULL);\n" % lift.v(3704, 2352) + root, "  {  uint64_t a = x8 + 0ULL; wr32(a, (uint32_t)x23);  }\n",
         ("  x8 = (uint64_t)(x8 + %dULL);\n" % lift.v(7729152, 7606272), "  x8 = (uint64_t)(x8 + %dULL);\n" % lift.v(2832, 2544)),
         "  x8 = (uint64_t)(x19 + %dULL); %s\n" % (place, note))
lift.change(0x3129c8, "  x0 = (uint64_t)(fx_cc_sub32(F, 0) ? x9 : x8);\n", "  x0 = (uint64_t)(x9); %s\n" % note)
lift.change(0x312c58, "  {  uint64_t a = x8 + ((uint64_t)x9); wrv(a, &c->v[8], 4);  }\n", "  %s\n" % note)
lift.change(0x312d64, "  x8 = (uint64_t)(fx_cc_sub32(F, 0) ? x9 : x8);\n", "  x8 = (uint64_t)(x9); %s\n" % note)
lift.save()
