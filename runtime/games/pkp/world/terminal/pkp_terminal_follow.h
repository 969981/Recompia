// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: creatures that follow a player. Asking and stopping are the game's own visitor requests, and the server's lists come back as
// the game's own event. The lists are put where the game keeps what its host told it, and the game's own frame work starts and ends following
// from there. Outside the visitor session the game would change its own save's party, so there the calls stay cut.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::follow {

// Entry hooks on the follow call, the party invite and the party leave.
void install(HookSet& hooks, uint64_t base);
void stop();
void on_incoming(const proto::GameEvent& msg);   // main thread
void game_frame(::Ctx* c);                       // game thread, stage up

}  // namespace nxrt::games::pkp::world::terminal::follow
