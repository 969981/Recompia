// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the place where the story takes materials for a building it raises step by step. A player's closing screen comes in as the
// request every closing box sends, and the game's own handler settles bag and materials. When the player confirmed, the game's own close of
// that object runs here right after it: it looks whether everything the step needs is there, queues the step's scenes, raises the step and
// takes the materials. Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::story_drop {

void install(HookSet& hooks, uint64_t base);
void stop();
// After a player is granted the drop object. Clears any leftover items from an earlier step so a 3-item step cannot deadlock.
void granted(::Ctx* c, unsigned slot, uint32_t cell);
// After the game's handler accepted a box request. body: the request's.
void box_closed(::Ctx* c, unsigned slot, uint64_t body);

}  // namespace nxrt::games::pkp::world::server::story_drop
