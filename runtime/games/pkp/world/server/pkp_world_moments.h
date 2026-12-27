// SPDX-License-Identifier: GPL-3.0-or-later
// World server: server-queued presentation moments forwarded to the acting client (H16, kind 31).
// Hooks the two server-only scenes/notices that headless servers queue where nobody watches:
//   - Dex registered scene: layout::kDexScene (0x3b9060: slot, &actor_id)
//   - Learned-recipe notice: layout::kRecipeLearn (0x2e7240: when new && !quiet -> client plays 0x2f5480)
// And what a creature shows once to everybody near it, as the game's online host tells its visitors:
//   - The heart of a friendship that grew: layout::kBubbleMark (hook points: recomp/games/pkp/server_moments_300.py)
//   - What it wears appears on it or goes: layout::kLooksRefresh. The record changes earlier, when the player gives the thing away.
// The habitat scene is not among them: each player's own game shows it (pkp_world_habitat_sync.h).
// For the first two it identifies the acting player from acting::current_slot() and queues a Moment for that client.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::moments {

inline constexpr unsigned kEveryone = ~0u;
struct Outgoing {
    unsigned slot = 0;   // kEveryone: every player whose stream is open
    proto::Moment moment;
};

void install(HookSet& hooks, uint64_t base);
void stop();
// Main thread: take queued Moment messages to send to their acting clients.
std::vector<Outgoing> take_out();

}  // namespace nxrt::games::pkp::world::server::moments
