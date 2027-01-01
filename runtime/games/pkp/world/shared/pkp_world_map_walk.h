// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the ground the other players walk over, uncovered on the map (areas 1 to 5). Server and client, game thread only.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::map_walk {

// Every frame: the game's own map step for the players in PM slots 1..3. The game runs it for the player in slot 0 itself.
void game_frame(::Ctx* c, uint64_t base, bool up);

}  // namespace nxrt::games::pkp::world::map_walk
