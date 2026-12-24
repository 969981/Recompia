// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a player's own bag and coins from a save of the first online co-op, given to them once in a world made from that save.
// The player's game reads its own copy and sends the character (Kind::CarryOver); name and look are the server's part
// (pkp_world_server_character.cpp). An empty bag becomes the old one, place by place. A bag that holds something gets the items by the
// game's own store. It is one step: with too little room neither items nor coins come over, and the player can try again at the next join.
// Nothing here is waited for: the player is still loading the world. What did not happen by kWaitSeconds is given up until the next join.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_bag.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::carry {

inline constexpr double kWaitSeconds = 20.0;   // with an area loaded: for the seat, its body and a talk they left to end

void start(uint64_t base);
void stop();
// Main thread: `member` is the player of the old save whose bag it is.
void push(const std::string& uuid, const std::string& member, bag::Contents bag);
void game_frame(::Ctx* c, bool stage_up);   // game thread, after the actions seated the players

struct Done {
    std::string uuid;
    proto::CarryResult result;   // the outcome and what did not fit; name and flags are the server's
};
std::vector<Done> take();   // main thread; a bag that changed comes with the actions' own changes

}  // namespace nxrt::games::pkp::world::server::carry
