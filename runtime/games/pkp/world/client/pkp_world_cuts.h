// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the cut points, where this player's action becomes an intent for the server instead of a change here (modding-docs
// world-server/PLAN.md 6.2, D9 strict; P4-NOTES.md). Entry hooks (main.sites "World server P4"):
//   break   the block break leaf (layout::kBreakLeaf): its 8 registers and 7 stack words are sent, the leaf does not run here.
//           (P6e) The same for the part break leaf (layout::kBreakPartLeaf, a swing at a placed part), with the bytes of its x5 tool
//           record; the tool hit's drop of what either leaf broke (layout::kBreakDrop) that follows a cut break is sent too and does not
//           run here.
//   place   the placement (layout::kPlaceBlock) is let run; its item word is kept; when it calls the cell writer (layout::kCellWriter,
//           return address inside the placement) the writer's arguments are sent and it does not run here (the placement goes on and
//           takes the item from the local bag: the server's bag record then says the same).
//   pickup  the drop manager's pickup (layout::kDropPickup) of a ground item the server sent: its net slot is sent (once a second at
//           most per item: the walk-over calls it every frame); it does not run here. A ground item the server never sent is not
//           taken either (logged).
//   drop    the bag drop (layout::kBagDrop): the bar slot, its item and the count are sent; it returns "not dropped" here.
//   dig     the dig-spot reward (layout::kDigSpotReward) never runs on a client (the server's break gives it).
//   part    (P4b) the part add (layout::kPartAdd) called from the player's placement (return address kPartAddFromPlace): its record and
//           descriptor are sent, it says "not placed" here; the part remove the placement runs first (kPartRemoveFromPlace) does not
//           run here; the placed-part pick-up (layout::kPartPickUp): its anchor cell and part id are sent, it does not run here.
//   log     the player's placement (layout::kPlayerPlace) and the own player's ability byte and selected handy slot, when they change
//           (the button path in the logs).
// While the apply module writes the server's changes (apply::applying()), every hook lets the game's code through. Other callers of the
// cell writer run as before and are logged (a list for the next phase). A rearranged bag (the same items as the server's record in
// another order, the bag screen) is sent as a bag order from game_frame. The session layer sends what take() gives (main thread).
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::cuts {

inline constexpr double kPickupRepeatSeconds = 1.0;

void install(HookSet& hooks, uint64_t base);
void remove();
void game_frame(::Ctx* c, bool stage_up, bool logic_off);
// Main thread: the intents captured since the last call (in order).
std::vector<proto::Intent> take();

}  // namespace nxrt::games::pkp::world::client::cuts
