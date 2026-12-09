// SPDX-License-Identifier: GPL-3.0-or-later
// World client: crafting results sent to the server (H14, kind 29).
// Crafting itself stays client-local (owner call; outcomes sends the bag diff). When the game's
// craft executor (layout::kCraftExecute 0x74df80) runs on a client, this module captures
// (recipe_id, count), queues a CraftResult intent for the server, and tracks the in-flight seq
// with a deadline so client/pkp_world_drift.* does not count the craft's local world-state
// writes (m_recipeHistory, m_itemHistory, m_challengeStateHistory, craft count) as contested
// while the server's FieldDelta is in flight.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::craft {

inline constexpr double kInFlightDeadlineS = 10.0;

void install(HookSet& hooks, uint64_t base);
void remove();
// Main thread: outbound CraftResult messages queued by the game thread.
std::vector<proto::CraftResult> take_out();
// Main thread: notify that a FieldDelta arrived from the server (clears matching in-flight tags).
void on_field_delta(const proto::FieldDelta& d);
// Game thread: expire timed-out in-flight entries (logged).
void game_frame(bool stage_up, double now_s);
// Game thread (for client/pkp_world_drift.*): true if save root offset `save_off` falls in a
// craft-written range while a CraftResult is in flight; writes the oldest in-flight seq to *out_seq.
bool in_flight(uint32_t save_off, uint32_t* out_seq);

}  // namespace nxrt::games::pkp::world::client::craft
