// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: short overhead speech bubbles on creatures, to the players. The server's game sets and clears them natively;
// this sends a creature's two bubble layers (world/shared/pkp_world_bubbles.h) whenever they change, and every active bubble to a player
// who joins.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::bubble_sync {

struct Outgoing {
    int slot = -1;   // -1: every player whose stream is open
    proto::GameEvent msg;
};

void start(uint64_t base);
void stop();
void request_snapshot(unsigned slot);   // main thread
void game_frame(::Ctx* c, bool stage_up);
std::vector<Outgoing> take();           // main thread

}  // namespace nxrt::games::pkp::world::server::bubble_sync
