# SPDX-License-Identifier: GPL-3.0-or-later
"""Eevee's friends finale (event 0xf87 / 3975) counts Eeveelutions befriended by any player in the world (#1713).

At the end of Eevee's "Thank you for finding <Eeveelution>!" talk (3967..3974), callback 0x4f91a0 checks all 8 Eeveelutions inline
(charas 79, 80, 81, 88, 89, 104, 105, 109): each passes if m_FriendOwn[chara].parents == kOwnUserId or m_CharacterStatus[chara]+0x0b != 0
(waiting in shaking grass). In co-op, once a visitor befriends an Eeveelution its +0x0b clears to 0 and parents holds the visitor's UUID
(not the server's kOwnUserId), so 0x4f91a0 fails, clears save+0x75f7d0, and never queues event 3975.

Point the 16-byte user-id load in 0x4f91a0 at kNullUserId (0x71036e9a08) and invert the 9 compare branches so each Eeveelution passes when
parents != kNullUserId (befriended by any player) or +0x0b != 0.

2.0.1a needs no change here. Apply once to the server lift/main.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

fn = 0x4f91a0
lift = Lift(__file__, sys.argv[1], [(fn, 0x4f93ac, None)])
if lift.version == 300:
    lift.change(
        fn,
        "  x9 = (uint64_t)(x8 + x9);\n",
        "  x9 = (uint64_t)(0x71036e9a08ULL); /* server_eevee_friends_300: kNullUserId (any player befriended) */\n",
    )
    lift.change(
        fn,
        "  { x9 += (uint64_t)41LL; uint64_t a = x9; x12 = (uint64_t)(rd64(a));  }\n",
        "  { uint64_t a = x9; x12 = (uint64_t)(rd64(a));  }\n",
    )
    for old, new in [
        ("  if (fx_cond(F, 0)) goto L_71004f9204;\n", "  if (fx_cond(F, 1)) goto L_71004f9204;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f922c;\n", "  if (fx_cond(F, 1)) goto L_71004f922c;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f9278;\n", "  if (fx_cond(F, 1)) goto L_71004f9278;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f9294;\n", "  if (fx_cond(F, 1)) goto L_71004f9294;\n"),
        ("  if (fx_cond(F, 1)) goto L_71004f9270;\n", "  if (fx_cond(F, 0)) goto L_71004f9270;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f92c0;\n", "  if (fx_cond(F, 1)) goto L_71004f92c0;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f92e8;\n", "  if (fx_cond(F, 1)) goto L_71004f92e8;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f9310;\n", "  if (fx_cond(F, 1)) goto L_71004f9310;\n"),
        ("  if (fx_cond(F, 0)) goto L_71004f93a0;\n", "  if (fx_cond(F, 1)) goto L_71004f93a0;\n"),
    ]:
        lift.change(fn, old, new)
lift.save()
