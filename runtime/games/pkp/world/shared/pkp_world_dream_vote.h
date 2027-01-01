// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's own scripts for a trip to a Dream Island and home, on the side that runs them. A player's game runs them at
// a doll without a creature, the server's game in a talk. Online they ask all players first and wait for the host to count the votes. The
// dedicated server counts none, so here the trip counts as agreed and the script goes on to kDreamIslandEnter / kDreamIslandLeave, which
// pkp_world_trip.h holds back for the shared move.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::dream_vote {

enum class Role { Server, Visitor };
// A visitor never opens native votes. The server intercepts only a Dream vote during a talk.
void install(HookSet& hooks, uint64_t base, bool (*on)(), Role role);
void reset();   // forgets a vote whose script has not gone on yet
}  // namespace nxrt::games::pkp::world::dream_vote
