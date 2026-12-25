// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: fallen fruit and hand-picked plants from the server, given to the game's own reader in the order they arrived among the
// server's other messages. The game ignores a create for a row still in use, so one that finds its row taken waits for it; nothing else waits.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::world_items {

void install(HookSet& hooks, uint64_t base);
void start(uint64_t base);
void stop();
void on_travel();   // main thread: what waits is the old area's
void on_incoming(proto::GameEvent msg, uint64_t wire_seq);   // main thread
uint64_t peek_wire_seq();                                    // 0: nothing waits
void step_one(::Ctx* c);                                     // game thread, stage up
void game_frame(::Ctx* c);                                   // game thread, stage up, after the messages: rows that are not free yet

}  // namespace nxrt::games::pkp::world::terminal::world_items
