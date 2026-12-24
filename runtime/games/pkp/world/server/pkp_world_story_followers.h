// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the creatures the story sends along with "the player" (for example over a bridge). The game keeps them in a list of its own
// (layout::kPartyStoryList), and two of its own steps run only while no session is open: the frame's step that gives each of them the
// player as leader, and the one that puts a creature the save marks back on the list when it is made. The server has a session open whenever
// an area is up; only while an area loads the second step runs, with the server's own body as the player. So both are done here too, with the
// player the story is about as the leader. The walk, the attach and the release stay the game's own.
// Game thread, except unseat.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::story_followers {

void install(HookSet& hooks, uint64_t base);
void stop();
// The slot of the player whom the creature with this data id follows because the story sent it along, -1: none does. Game thread.
int player_of(::Ctx* c, uint16_t data);
void unseat(unsigned slot);   // any thread: the seat is given up, its next player is somebody else
void area_down();             // the creatures are gone, their numbers are used again
void game_frame(::Ctx* c);   // stage up, every frame

}  // namespace nxrt::games::pkp::world::server::story_followers
