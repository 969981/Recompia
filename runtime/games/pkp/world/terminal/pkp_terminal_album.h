// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the player's photo album. It is the one save file that stays on the player's PC (G00/SCSHDAT.BIN). The game writes it
// with its autosave and with Save & Quit. Both belong to the server here, so photos were lost when the game closed. When the album has
// changed, this asks the game's own save manager to write that file and nothing else.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::album {

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);   // game thread
// Main thread, every frame once the player wants to leave: true when the album is on the disk or kLeaveSeconds have passed.
bool may_leave();
// The write wall, any thread: the two places of the save the game's packing changes by itself, and only while the album is being written.
bool may_write(uint64_t save_off);

}  // namespace nxrt::games::pkp::world::terminal::album
