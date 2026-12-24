// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what the talking player moved between their bag and the storage a creature keeps (proto::kOpensStorage). A visitor's game
// tells its host at the end of the talk, and the host's handler checks that nothing appeared or vanished, then writes both. The talk runs
// here, so this fills in that request from the player's answer and runs the same handler (layout::kHostTalkEnd). Game thread only, inside the
// talking player's scope.
#pragma once
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::talk_storage {

// `slot`: the talking player, `creature`: the creature's number. What happened, for the log. On a refusal nothing changed here, and the
// player's game already shows the server's bag and storage again.
std::string settle(::Ctx* c, uint64_t base, unsigned slot, uint16_t creature, const proto::Answer& a);

}  // namespace nxrt::games::pkp::world::server::talk_storage
