// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the creature a player searches for with the Pokédex. The search starts in the player's own game and is a number on that
// game's own body. The talks about it are chosen and run by the server's game, so the ask for a talk carries the number, and the end of a
// talk brings back what the talk made of it. Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::search {

// False when there is no body, or the game version has no search.
inline bool read(uint64_t body, uint16_t* creature) {
    if (!layout::kPlayerSearch || !body || !guest::ok(body + layout::kPlayerSearch, 2)) return false;
    *creature = guest::rd<uint16_t>(body + layout::kPlayerSearch);
    return true;
}

inline void write(uint64_t body, uint16_t creature) {
    if (layout::kPlayerSearch && body && guest::ok(body + layout::kPlayerSearch, 2)) guest::wr<uint16_t>(body + layout::kPlayerSearch, creature);
}

}  // namespace nxrt::games::pkp::world::search
