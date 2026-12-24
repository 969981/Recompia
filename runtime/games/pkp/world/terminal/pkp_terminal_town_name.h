// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the name of the free-build town. In a session the game's texts and screens take it from the session's record, which the
// host's game fills when a visitor joins. The dedicated server's session has none, so the record gets the name of the world's own data here.
#pragma once
#include <cstdint>
#include <string>

namespace nxrt::games::pkp::world::terminal::town_name {

void start(uint64_t base);
void game_frame();                     // game thread, after the server's data of this frame was applied
void typed(const std::string& name);   // game thread: the name this player has just given it, which the next text already says

}  // namespace nxrt::games::pkp::world::terminal::town_name
