// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the strafe camera is the player's own choice. The game keeps it in the save, and the save a client plays on comes from the
// server at every join and every change of area. So a player would get the choice of whoever set it last, with a camera that stays close and
// slow. It is one of layout::kClientOwnBits: it stays on this PC (pkp_terminal_own_file.h), and the game's own switch puts it back each time a
// world comes up. Also logs a follow camera that stays closer than its own distance.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::camera {

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);   // game thread, after the server's bytes of this frame, outside OwnerScope

}  // namespace nxrt::games::pkp::world::terminal::camera
