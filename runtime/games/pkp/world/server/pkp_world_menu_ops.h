// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what a player does on a menu that only a host may do, run by the game's own code for that player.
//   buy   the shop's buy, with the player's bag and money in place. The game takes the money and the stock before it hands the item over.
//         When the hand-over fails, everything the buy changed is put back: a purchase happens whole or not at all.
//   claim the reward of a finished challenge, once for the world; the coins go to the player who claimed. The answer's value is the
//         challenge's state on the server, also when the claim is refused.
//   stamp the world's one stamp card: today's stamp of the player who presses, the coins for a full card (to the player who exchanges
//         it, and the card starts anew in the same step), and a new card when the last one ran out.
//   take-out  a button of the PC's Get Items page. The game's own function moves the things into this player's bag and out of the world's
//         list in one step; what does not fit stays in the list. Refused when the player no longer sees what is there.
//   mark  a "looked at" mark of the PC's lists, one record for the world. It needs no area and gets no answer.
//         A tip a player's game unlocked comes the same way, and the game's own unlock runs here.
// Every other request gets one IntentAnswer, also when it is refused. It is held back until the changes it made were handed to the players.
// Threads: take() on the main thread, everything else on the game thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::menu_ops {

struct Answer {
    unsigned slot = 0;
    proto::IntentAnswer msg;
};

bool handles(proto::IntentType t);
void run(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in);
void refuse(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in, const std::string& why);
void game_frame(bool stage_up);   // right after regions::game_frame
// The answers to send now, after the bags and the field deltas of the same tick.
std::vector<Answer> take();
void stop();

}  // namespace nxrt::games::pkp::world::server::menu_ops
