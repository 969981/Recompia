// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the bubble a creature shows for its request. The game changes it while it runs the requests, which only the server
// does, so here a creature kept the bubble it was made with. When the server's record of a request changes, the game's own bubble steps run
// for the creature that has it.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::request_bubbles {

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);   // game thread, after the server's records of this frame were applied

}  // namespace nxrt::games::pkp::world::terminal::request_bubbles
