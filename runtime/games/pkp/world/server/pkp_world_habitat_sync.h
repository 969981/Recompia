// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: shaking grass, habitats, daily finds, buried items, rugs and posters to the players. The game raises its own event for each row that changes; it is
// written at the end of the frame, habitats before the grass that names them. A player who joins gets every row in the quiet form, the empty
// ones too, a few per frame. This is the only source of these rows on a client. What a player's game discovers is put in the world's one record.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/server/pkp_world_items_sync.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::habitat_sync {

void install(HookSet& hooks, uint64_t base);
void stop();
void request_snapshot(unsigned slot);              // main thread
void found(unsigned slot, uint32_t habitat, uint32_t creature, bool created);   // main thread: this player's game discovered it (creature != 0: trace hint)
void again(uint8_t event, uint16_t row);           // this row goes to everybody again
void game_frame(::Ctx* c, bool stage_up);
void take(std::vector<items_sync::Outgoing>* out); // main thread: appended in order

}  // namespace nxrt::games::pkp::world::server::habitat_sync
