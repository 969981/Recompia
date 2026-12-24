// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a player's swing hit a fruit tree. The game's own tree answers the hit here, as on a host that sees a visitor swing: it
// shakes, lets its fruit fall or gives the empty tree's one item, and writes its record. The fruit reaches the players as the game's own
// event (world/server/pkp_world_items_sync), the item as a ground item. A hit while the tree still shakes is left out by the game itself.
// The player gets no answer. Threads: the game thread.
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::tree_hits {

void run(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in);

}  // namespace nxrt::games::pkp::world::server::tree_hits
