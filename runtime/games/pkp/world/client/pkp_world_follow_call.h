// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the player's own follow call (d-pad Up: 0x3fc460 -> layout::kFollowCall per nearby creature; #1275 "d-pad follow works
// for one player, not the other"). On a client the call ran the game's own invite on the client's replica of the creature, with the
// client's own player as leader: nothing reached the server, whose stream and party move the creature, so the call did nothing.
// Here the call from the player's path (return layout::kFollowCallFromPlayer) is cut and sent as a Follow intent (the resident's
// chara: the same in every process); the server gives the resident to the player's body. Calls from elsewhere (the event / contents
// side) are logged and let through. Game thread (the hook); take() on the main thread.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::follow_call {

inline constexpr uint32_t kSeqBase = 0x60000000u;   // apart from the cuts', talks', menu cuts', outcomes' and building cuts' seqs

void install(HookSet& hooks, uint64_t base);
void remove();
std::vector<proto::Intent> take();

}  // namespace nxrt::games::pkp::world::client::follow_call
