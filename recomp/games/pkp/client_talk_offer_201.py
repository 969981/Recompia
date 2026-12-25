# SPDX-License-Identifier: GPL-3.0-or-later
"""Client lift transform: creatures offer their talk to a co-op client, and the press starts it.

In the game's own online play a visitor is offered no talk: the checks ask the host's mirror of the talk state, which a dedicated server
does not send. A co-op client asks its own game's reasons only, as offline play does. The talk itself runs on the server.

  1. Is the creature free to talk? The online part (visitor, host, mirror) goes. Every other reason to refuse stays. New first question:
     the server runs one talk at a time, so while its line is taken every creature is busy.
  2. Which prompt? The offline one. The selector is not asked: it would judge requests from this client's copy, and it decides on the server.
  3. May the press start it? The online owner check goes, the check of the creature's number stays.
  4. 3.0.0: does the photographer show the bubble of the photo contest? The game keeps it from a visitor, because there only the host may
     start a contest. Here every player may.

Each decision is logged through a C++ callback. The server lift stays as it is.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x2c6b80, 0x2c6b80, 0x29d620),
    (0x2c6bc8, 0x2c6bc8, 0x29d6dc),
    (0x2c6d50, 0x2c6d54, 0x29d6c4),
    (0x2c6d94, 0x2c6dc8, 0x29d7e4),
    (0x2c6eb0, 0x2c6eb0, 0x29d910),
    (0x2c7184, 0x2c720c, 0x29dbec),
    (0x2c7240, 0x2c7264, 0x29dca8),
    (0x2c7370, 0x2c7370, 0x29dd84),
    (0x2c7374, 0x2c7374, 0x29d9bc),
    (0x2c745c, 0x2c745c, 0x29de98),
    (0x3486b8, 0x348748, 0x317f18),
    (0x3eac40, 0x3eaca8, None),         # 3.0.0 only
])


def before(function, text, new):
    lift.change(function, text, new + text)


def log(function, label, call):
    lift.change(function, "\n%s: " % label, "\n%s: %s\n  " % (label, call))


WHO = "\n  const uint64_t pkp_res = c->x[0]; const uint32_t pkp_slot = (uint32_t)c->x[1];"

# 1. Is the creature free to talk?
FREE = 0x2c6eb0
before(FREE, "  x30 = 0x71002c7184ULL; {", "  goto L_71002c720c;   // not asked: is this an online game, and what does the host's mirror say\n")
# For an online player who is not the host the game leaves out checks an offline player gets.
before(FREE, "  x30 = 0x71002c7240ULL; {", "  c->x[22] = x22; goto L_71002c7264;\n")
log(FREE, "L_71002c7374", "pkp_client_talk_avail_log(pkp_res, pkp_slot, (uint32_t)x0);")
if lift.version == 201:      # three ways out, in 3.0.0 they are one
    log(FREE, "L_71002c7370", "pkp_client_talk_avail_log(pkp_res, pkp_slot, 2U);")
    log(FREE, "L_71002c745c", "pkp_client_talk_avail_log(pkp_res, pkp_slot, 0U);")
lift.enter(FREE, WHO + "\n  if (pkp_client_talk_line_busy()) { pkp_client_talk_avail_log(pkp_res, pkp_slot, 2U); c->x[0] = 2U; return; }")

# 2. Which prompt? 9 or 10, as the game tells them apart offline: by the talk it holds ready, then by the creature's row.
OFFER = 0x2c6b80
actor, prompt, talk = lift.v(("x24", "x23", 4240), ("x22", "x8", 4136))
refused = "pkp_client_talk_offer_log(pkp_res, pkp_slot, 0U, 0U, (uint32_t)x0);"
if lift.version == 300:
    lift.change(OFFER, "  if ((uint32_t)x0 != 0) goto L_71002c6d50;\n",
                "  if ((uint32_t)x0 != 0) { %s x0 = 0; goto L_71002c6d54; }\n" % refused)
else:
    lift.after(OFFER, "if ((uint32_t)x0 == 0) goto L_71002c6bc8;", "\n  " + refused)
place = "  %s = (uint64_t)(x20 + x8);\n" % actor
lift.change(OFFER, place, place + "  %s = 9;\n  if (rd16(%s + %dULL) == 274U) goto L_71002c6dc8;\n  goto L_71002c6d94;   // the selector and the mirror are not asked\n"
            % (prompt, actor, talk))
log(OFFER, "L_71002c6d50", "pkp_client_talk_offer_log(pkp_res, pkp_slot, 0U, 0U, 0xffffffffU);")
log(OFFER, "L_71002c6dc8", "pkp_client_talk_offer_log(pkp_res, pkp_slot, 1U, (uint32_t)%s & 0xffffU, 0U);" % prompt)
lift.enter(OFFER, WHO)

# 3. May the press start it?
START = 0x3486b8
before(START, "  x30 = 0x71003486ecULL; {", "  goto L_7100348748;   // the online owner check\n")
log(START, "L_710034873c", "pkp_client_talk_start_check_log(pkp_actor_id, (uint32_t)x0);")
log(START, "L_7100348748", "pkp_client_talk_start_check_log(pkp_actor_id, 1U);")
lift.enter(START, "\n  const uint32_t pkp_actor_id = rd16(c->x[0]);")

# 4. Does the photographer show the bubble of the photo contest?
if lift.version == 300:
    before(0x3eac40, "  x30 = 0x71003eac9cULL; {", "  goto L_71003eaca8;   // not asked: is this a visitor\n")

lift.before(OFFER, 'extern "C" void pkp_client_talk_offer_log(uint64_t, uint32_t, uint32_t, uint32_t, uint32_t);\n')
lift.before(FREE, 'extern "C" void pkp_client_talk_avail_log(uint64_t, uint32_t, uint32_t);\nextern "C" uint32_t pkp_client_talk_line_busy();\n')
lift.before(START, 'extern "C" void pkp_client_talk_start_check_log(uint32_t, uint32_t);\n')
lift.save()
