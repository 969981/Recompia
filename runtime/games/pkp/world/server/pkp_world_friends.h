// SPDX-License-Identifier: GPL-3.0-or-later
// World server: friendship gains, observed. The game's one live record per creature (save root + layout::kFriendOwn + chara *
// layout::kFriendSize) is the world's: every player reads and raises it. This only logs each gain (layout::kFriendGain) with the creature,
// the amount, its caller and the player acting at that moment. Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::friends {

void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::server::friends
