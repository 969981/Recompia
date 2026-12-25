// SPDX-License-Identifier: GPL-3.0-or-later
// World server co-op: who befriended a creature. The game asks "did this player befriend it" by comparing the user id stored in the
// creature's friendship record with one player's id, so only the player who met a creature could raise its friendship, invite it or
// take its request. All progress is the world's: the question becomes "did anyone in this world befriend it", which
// the game already answers itself (layout::kHasParents). A creature nobody befriended keeps the game's answer. Cloud Island keeps the
// game's rules (its records are separate, and travel there is refused).
// The finished work of a creature (lumber, bricks, ingots) hangs on one player's id in the same way: the player who gave the materials.
// Until it is collected the creature takes no other work, so any player may collect it; the product goes to whoever does.
// Same on the server and the client; every changed answer is logged, rate-limited per place that asks.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::befriended {

void install(HookSet& hooks, uint64_t base, const char* who);

}  // namespace nxrt::games::pkp::world::befriended
