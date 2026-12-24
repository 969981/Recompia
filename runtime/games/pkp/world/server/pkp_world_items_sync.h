// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: fallen fruit and hand-picked plants to the players. The game raises its own event for every fruit that appears,
// falls or is taken; it is written at the end of the frame, because the game raises it before it changes the row. A player who joins gets every
// row, the empty ones too. This is the only source of these fruits on a client.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::items_sync {

struct Outgoing {
    int slot = -1;   // -1: every player whose stream is open
    proto::GameEvent msg;
};

void install(HookSet& hooks, uint64_t base);
void stop();
void request_snapshot(unsigned slot);   // main thread
void game_frame(::Ctx* c, bool stage_up);
std::vector<Outgoing> take();           // main thread

}  // namespace nxrt::games::pkp::world::server::items_sync
