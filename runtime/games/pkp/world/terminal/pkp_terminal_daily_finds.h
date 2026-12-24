// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the daily finds. This game shows them, lets the player take one and asks the host for it, as in the game's own
// online play. What is in one is given on the server (pkp_world_daily_finds.h); the finds themselves come with pkp_terminal_habitats.h.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::world::terminal::daily_finds {

void start(uint64_t base);
void stop();
void game_frame();                   // game thread, stage up: a player never stays in the pose when no word comes
bool may_write(uint64_t save_off);   // the write wall, any thread: the rows of the finds, which the game empties itself when one is over

}  // namespace nxrt::games::pkp::world::terminal::daily_finds
