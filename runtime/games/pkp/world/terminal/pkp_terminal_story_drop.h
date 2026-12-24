// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the place where the story takes materials for a building it raises step by step. In the game's own online play
// only the host uses it: a visitor asks for the object and gets it, and nothing follows. Here the grant runs the game's own use, which opens
// the game's own screen, and the game's own close sends the request every closing box sends, with bag and materials. The close's second half,
// the step and its scenes, is the server's (pkp_world_story_drop.h). Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"
#include "world/shared/pkp_world_net_codec.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::story_drop {

void install(HookSet& hooks, uint64_t base);
void stop();
void granted(const net_codec::ObjectRef& object);   // the host reserved an object for this player and the game took the answer
void game_frame(::Ctx* c, bool up);                 // after this frame's replies and shared state

}  // namespace nxrt::games::pkp::world::terminal::story_drop
