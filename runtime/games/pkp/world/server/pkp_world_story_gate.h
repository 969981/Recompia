// SPDX-License-Identifier: GPL-3.0-or-later
// World server: when the world's story stands still. The game stops its story, its quests and what they are told of while its player is
// busy. Here that player is the server's own hidden body, which nobody plays: its answer must not stop the world's story, so it counts as
// not busy. A player the server acts for (pkp_world_acting.h) answers for themself, as the game has it.
// The limit how far that player may go from the story's place does not hold either.
// It also says in the log what the story and the quests wait for, whenever that changes. Game thread only.
#pragma once
#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::story_gate {

void install(HookSet& hooks, uint64_t base);
void stop();
void game_frame(::Ctx* c, bool world_up);

}  // namespace nxrt::games::pkp::world::server::story_gate
