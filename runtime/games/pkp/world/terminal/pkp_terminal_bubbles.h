// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: short overhead speech bubbles on creatures. Each creature's two bubble layers from the server are applied with the
// game's own setter (world/shared/pkp_world_bubbles.h) so the client's game looks up the line in its own language and shows it only to
// whoever the game itself shows it to.
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::bubbles {

void start(uint64_t base);
void stop();
void on_incoming(const proto::GameEvent& msg);   // main thread
void game_frame(::Ctx* c, bool stage_up);        // game thread

}  // namespace nxrt::games::pkp::world::terminal::bubbles
