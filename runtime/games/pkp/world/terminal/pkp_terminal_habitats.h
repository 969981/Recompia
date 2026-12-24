// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: shaking grass, habitats, daily finds, buried items, rugs and posters from the server, given to the game's own readers in the order they arrived among the
// server's other messages. The record of discovered habitats is the world's: what this player's game discovers is told to the server, which
// writes it, and comes back with the shared regions.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::habitats {

void install(HookSet& hooks, uint64_t base);
void stop();
void on_travel();   // main thread: what waits is the old area's
void room_released(uint32_t building);   // game thread: the game lets go of a building site's room, its finished building stands
bool carries(uint8_t event);
void on_incoming(proto::GameEvent msg, uint64_t wire_seq);   // main thread
uint64_t peek_wire_seq();                                    // 0: nothing waits
void step_one(::Ctx* c);                                     // game thread, stage up
void game_frame(::Ctx* c);                                           // game thread, stage up: the log line both sides can be compared by

}  // namespace nxrt::games::pkp::world::terminal::habitats
