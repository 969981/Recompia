// SPDX-License-Identifier: GPL-3.0-or-later
// Log only: what the game's own test says about each cell the own player hits, before any co-op rule is asked. A hit it refuses never becomes a
// request, so without this line a log cannot tell a block the game keeps from one that co-op lost. Changes nothing.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::cell_log {

void install(uint64_t base);

// Entry of the game's step for one hit on a cell. Hits come on several threads.
void hit(const ::Ctx* c);

}  // namespace nxrt::games::pkp::world::terminal::cell_log
