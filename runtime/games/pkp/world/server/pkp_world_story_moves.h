// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story moves "the player". The game's own steps move the player of this process, which here is the server's own hidden body.
// The one the story is about is moved instead: to a place of the story by the server's Place, or pushed back by the game's own step, which
// then runs in their game. Everybody else stays where they are. The steps at the entry of an area stay as they are: nobody is in the area
// yet, and joining and travel place the players.
#pragma once
#include <vector>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::story_moves {

struct Move {
    unsigned slot = 0;
    float pos[3] = {};
    float heading = 0;   // radians
};

void install(HookSet& hooks, uint64_t base);
void stop();
void push(unsigned slot, const float pos[3], float heading);   // game thread: warp this player to a server-resolved spot
std::vector<Move> take();   // main thread: the players to put somewhere else, each once

}  // namespace nxrt::games::pkp::world::server::story_moves
