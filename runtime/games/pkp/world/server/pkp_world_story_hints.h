// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story's hints on the players' screens. The story engine runs on the server only, so the hints it opens were on the
// server's own screen, which nobody sees. The server still runs the game's own actions: they keep in the world's save which hints were
// shown, once for everyone. Here only the picture is passed on:
// - a hint for a while goes to the player the story had to do with, or to everyone when it is about nobody;
// - the guide that stays until its step is done is the world's. Everyone here has the one the save names, also who comes later or travels.
// Each player's own game shows it with its own hint window. The server waits for none of them. Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::story_hints {

void install(HookSet& hooks, uint64_t base);
void stop();
void game_frame(bool stage_up);

}  // namespace nxrt::games::pkp::world::server::story_hints
