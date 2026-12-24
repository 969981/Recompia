// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a photo a player kept counts for the world's challenges. The player's game says so (PhotoType::Kept, KeptCreature), and the
// game's own count runs here, where the challenges are. The first kept photo of a creature also marks it as photographed (TookSubject). The
// game does that inside its photo screen, which this server does not have, so the one mark is set here; the shared regions carry it on.
// A creature that asked for a photo with the player gets its progress here too, by the game's own function (WithCreature).
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::photo_count {

void push(unsigned slot, const proto::Photo& photo);        // main thread: a report not seen before
void game_frame(::Ctx* c, uint64_t base, bool stage_up);   // game thread
void stop();

}  // namespace nxrt::games::pkp::world::server::photo_count
