// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a player took a daily find. The server's game places the finds, and one player at a time can hold one. The player's
// game plays the taking and tells it here. The game's own function then gives what is in it to that player, in the world's recipes or the
// player's bag, and the find goes for everybody. Game thread only.
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::daily_finds {

void run(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in);   // IntentType::DailyFind

}  // namespace nxrt::games::pkp::world::server::daily_finds
