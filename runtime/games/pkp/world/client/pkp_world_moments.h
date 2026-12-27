// SPDX-License-Identifier: GPL-3.0-or-later
// World client: plays server-forwarded presentation moments (H16, kind 31).
// Plays dex-registered scenes and learned-recipe notices on the acting client's own screen (slot 0), and what a creature shows once
// (a heart) on every client, on the game thread.
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::moments {

void start(uint64_t base);
void stop();
// Main thread: enqueue a Moment received from the server.
void on_moment(const proto::Moment& m);
// Game thread: play queued Moments when the stage is up.
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::client::moments
