// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the day belongs to the server. The game moves its day by the clock of the machine it runs on. At play start in every area,
// and while it runs, it catches up missed days, which resets the daily requests, the shop and the stamp card in its own copy of the save.
// As a visitor it leaves that alone, but at play start a client is not one yet. Here those steps are left out for good. The day, the date
// and everything a new day changes come from the server.
// Threads: the game thread.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::terminal::day {

void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::terminal::day
