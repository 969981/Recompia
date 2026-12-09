// SPDX-License-Identifier: GPL-3.0-or-later
// World server: crafting result replay (H14, kind 29).
// Crafting runs locally on the client (bag diff arrives via Outcome). The client sends
// CraftResult(seq, recipe_id, count) so the server replays the world-state side effects
// in the acting player's scope using the game's own functions (never copying client bytes):
//   1. Item history (R+0x6d6179, "First one!") via kItemHistoryMark (0x2e51d8, quiet)
//   2. Recipe learns unlocked by acquiring the result item via kItemAcquireRecipes (0x2e5fc0)
//   3. Total craft count (R+0x7416b0, u16 clamped to 9999)
//   4. Challenge progress via kChallengeCraft (0x63ff00) using kRecipeCraftedCheck (0x450f1c)
//   5. Recipe "crafted before" bit 4 (R+0x6cfdf0 + id*6) via kRecipeSetCrafted (0x5c0458)
//   6. Craft report via kCraftReport (0x1136af4)
// All writes land in layout::kSharedRegions and stream out as FieldDeltas on the same tick.
#pragma once
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::craft {

void start(uint64_t base);
void stop();
// Main thread: enqueue a CraftResult received from the player in `pm_slot`.
void push(unsigned pm_slot, const std::string& who, const proto::CraftResult& cr);
// Game thread: replay queued CraftResults inside each acting player's scope (before regions::game_frame).
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::server::craft
