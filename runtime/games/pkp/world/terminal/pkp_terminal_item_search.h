// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the answer to "where is this item?" (game 3.0.0) when a player who is away has it. The game keeps and shows the name
// that comes with the answer only on its cloud islands; elsewhere it looks the player up in this game's own save, which knows nobody. The
// server sends the name with every such answer (world/server/pkp_world_item_search.h), so both places take the way with the name.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::terminal::item_search {

void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::terminal::item_search
