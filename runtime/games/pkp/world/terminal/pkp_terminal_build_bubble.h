// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the bubble over the creature that has finished a building and waits to be talked to. The game puts it up in the
// creature's own step, which runs only on the server, so here the building's record says when.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::build_bubble {

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);   // game thread, after the server's records of this frame were applied

}  // namespace nxrt::games::pkp::world::terminal::build_bubble
