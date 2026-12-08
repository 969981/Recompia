// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the menu operations' cut points (modding-docs world-server/P6-NOTES.md; re/R7-UI.md section 3). A menu's screen stays
// on the client; the operation it commits goes to the server as an intent and runs there (world/server/pkp_world_menu_ops.h), and its
// results come back as the player's record (bag, money), its player data (claims) and field deltas (stock, containers, histories).
//   buy        the shop's buy (layout::kShopBuy): sent as a Buy intent, not run; the screen is told it bought (bit 0), so it plays its
//              own "bought" path, and the server's record and deltas show the real result (a refusal shows a notice and the record).
//   claim      the challenge claim (layout::kChallengeClaim): sent as a Claim intent, not run.
//   container  the open container screen (layout::kContainerScreenFrame) is watched: its A "Add" / "Take" moves write the live slots
//              without a commit (P6-NOTES 18), so each change of the container's slice or the bag while it is open goes as one
//              Container intent with both arrays (the game's own move runs here too; the server checks the totals and runs the
//              commits, and its record comes back). The bag screen (kind 0 / 4) is not watched: its rearranged bag goes as a bag order
//              (cuts.h).
// Intents get their own seq numbers (kSeqBase + n), so they never meet the P4 cuts' or the talks' in the server's log.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::menu_cuts {

inline constexpr uint32_t kSeqBase = 0x40000000;

void install(HookSet& hooks, uint64_t base);
void remove();
std::vector<proto::Intent> take();

}  // namespace nxrt::games::pkp::world::client::menu_cuts
