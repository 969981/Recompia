// SPDX-License-Identifier: GPL-3.0-or-later
// World server: single authoritative owner for ability-use credit.
// Route sequenced visitor reports to the native ability-use owner in acting-player scope.
// It handles the optional count and events in native order. PP stays on the visitor.
#pragma once
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::ability_credit {

// Main thread: enqueue a sequence-validated credit report for a seated player.
void push(unsigned slot, const std::string& uuid, const proto::AbilityCredit& in);
// Main thread: drop any pending credits for a departing seat.
void unseat(unsigned slot);
// Game thread: execute pending credit reports in acting-player scope.
void game_frame(::Ctx* c, uint64_t base, bool stage_up);
void stop();

}  // namespace nxrt::games::pkp::world::server::ability_credit
