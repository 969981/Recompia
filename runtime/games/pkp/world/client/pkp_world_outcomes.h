// SPDX-License-Identifier: GPL-3.0-or-later
// World client: own-bag features that run on the client and send their outcome (modding-docs world-server/P6-NOTES.md P6c,
// LOCAL-REVIEW.md 2; owner call 2026-12-08). A feature whose whole effect is the player's own bag and money, and whose logic would be
// hard to re-run on the server, runs here as the game has it; its result goes to the server as one Outcome intent (the bag and money
// after, and the record version it started from). The server refuses a stale version (another change landed first: the record comes
// back and the bag follows it), otherwise takes the bag as the player's record and echoes it with the next version
// (world/server/pkp_world_actions.h). What the feature reads that is shared (the learned recipes) arrives as field deltas.
//   craft   the workbench crafting screen (per frame layout::kCraftScreenFrame, crafting is instant: the game takes the materials and
//           gives the result on this client): while it runs and for kSettleFrames after it closed, every kCheckFrames a bag that
//           holds other items or money than the server's record goes up as one Outcome.
// Base version: follows the server's record while the bag equals it; a sent outcome moves it to the version its acceptance makes.
// Shared-state features (containers, the shop's stock, requests, placing) stay server-run (pkp_world_menu_cuts.h, cuts.h, talks).
// Game thread only (take() from the session thread).
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::outcomes {

inline constexpr uint32_t kSeqBase = 0x20000000;   // seqs of their own, apart from the cuts', the menu cuts' and the talks'
inline constexpr int kCheckFrames = 10, kSettleFrames = 180;

void install(HookSet& hooks, uint64_t base);
void remove();
void game_frame(::Ctx* c, bool stage_up);
std::vector<proto::Intent> take();

}  // namespace nxrt::games::pkp::world::client::outcomes
