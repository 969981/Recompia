// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: what the creatures offer at their stands, to the players. The game's own host code decides it; this sends a
// creature's record (world/shared/pkp_world_stands.h) whenever it changes, and every open stand to a player who joins.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::stand_sync {

struct Outgoing {
    int slot = -1;   // -1: every player whose stream is open
    proto::GameEvent msg;
};

void start(uint64_t base);
void stop();
void request_snapshot(unsigned slot);   // main thread
void game_frame(::Ctx* c, bool stage_up);
std::vector<Outgoing> take();           // main thread

}  // namespace nxrt::games::pkp::world::server::stand_sync
