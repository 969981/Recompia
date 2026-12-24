// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: what the bubbles over the creatures show, for the log. It reads what the game itself keeps for each creature and
// changes nothing.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::bubble_log {

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);   // game thread

}  // namespace nxrt::games::pkp::world::terminal::bubble_log
