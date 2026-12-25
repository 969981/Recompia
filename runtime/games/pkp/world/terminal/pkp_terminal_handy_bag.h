// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the player's answer to "Always Display Handy Bag". The game keeps it in the save, and the save a client plays on comes from
// the server at every join and every change of area. The answer is the player's own (layout::kClientOwnBits), so it stays on this PC with
// the player's other settings (pkp_terminal_own_file.h) and is put back each time a world comes up.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::world::terminal::handy_bag {

void start(uint64_t base);
void stop();
void game_frame(bool stage_up);   // game thread, after the server's bytes of this frame

}  // namespace nxrt::games::pkp::world::terminal::handy_bag
