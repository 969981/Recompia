// SPDX-License-Identifier: GPL-3.0-or-later
// World server co-op: the things a creature keeps for the players (a storage of 20 or 60 places, the CD player's discs). The game has one
// such store in the world, for the creatures the host befriended; for another player's creature it takes a store that hangs on the seat that
// player happens to have. Here every creature is the world's, so the answer is always the world's store: it is saved, and
// every player's game has a copy of it. Same on the server and the client. Any thread.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::creature_store {

void install(HookSet& hooks, uint64_t base, const char* who);

}  // namespace nxrt::games::pkp::world::creature_store
