// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: what the creatures offer at their stands. The server's record of a creature goes through the game's own visitor reader
// (world/shared/pkp_world_stands.h) once the creature is here, and again when the creature or its stand was made anew.
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::stands {

void start(uint64_t base);
void stop();
void on_incoming(const proto::GameEvent& msg);   // main thread
void game_frame(::Ctx* c, bool stage_up);        // game thread, inside OwnerScope: the reader writes the creature's trade record

}  // namespace nxrt::games::pkp::world::terminal::stands
