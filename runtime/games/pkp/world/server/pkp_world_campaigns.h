// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the log of the game's timed events: which run now, whether the visitor of each is there, and what keeps it away. It only
// asks the game, it decides nothing. Game thread only.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::campaigns {

void area_changed();                      // the next game_second logs everything again
void game_second(::Ctx* c, uint64_t base);   // about once a second while an area is up: logs what changed

}  // namespace nxrt::games::pkp::world::server::campaigns
