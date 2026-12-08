// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' actions (modding-docs world-server/PLAN.md 6.2, D9; P4-NOTES.md). The session layer hands in each intent a
// client sent (main thread); the game thread runs it through the game's own path for that player and reports what it changed:
//   acting scope  the game keeps one bag and one money for its own player (pkp_world_bag.h), and every bag path (item bar, pickup, bag
//                 drop, break rewards) works on it. Around one player's intent the server's own bag is put aside and that player's bag
//                 (the per-UUID record) put in; afterwards the player's bag is read back and the server's own restored. The acting body
//                 is the server's own (PM slot 0): no path used here reads the player's identity (Later: identity fields, P4-NOTES).
//   break         the block break leaf (layout::kBreakLeaf) with the arguments the client's player called it with.
//   place         the item must be in the player's bag; the cell writer (layout::kCellWriter) with the client's arguments, then one of
//                 the item taken from the player's bag.
//   pickup        the ground item in that net slot, when it still holds the item the client saw, through the game's pickup
//                 (layout::kDropPickup) with the server's body.
//   drop          the bag drop (layout::kBagDrop) on the server's body with the client's bar slot.
//   bag order     taken when it holds the same items as the player's record.
// Cells: before an intent runs, the box around its cell is read (the baseline); for kWatchFrames frames afterwards the box is compared
// with the baseline every frame and every changed cell goes to every client (a CellDelta). Ground items: the drop manager's lists are
// read every kItemFrames frames; a new item is a spawn, a gone one a despawn (EntitySpawn / EntityDespawn of kind Item). A changed bag
// goes to its owner (PlayerRecord) and into its record. Every intent, refusal and delta is logged.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_bag.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::actions {

inline constexpr int kWatchFrames = 120;   // ~4 s at 30/s: the game's own deferred cell writes land inside it
inline constexpr int kWatchXZ = 2, kWatchDown = 2, kWatchUp = 3;
inline constexpr int kItemFrames = 6;

struct BagChange {
    unsigned slot = 0;
    bag::Contents bag;
    std::string why;
};
struct Out {
    proto::CellDelta cells;
    std::vector<proto::EntitySpawn> item_spawns;
    std::vector<proto::EntityDespawn> item_despawns;
    std::vector<BagChange> bags;
};

void start(uint64_t base);
void stop();
// Main thread. seat: the player's bag from its record (has_bag false: the game thread gives it a copy of the world's own bag as its
// starter, reported as a BagChange). unseat: its bag is forgotten here (the record keeps it).
void seat(unsigned pm_slot, const std::string& who, bool has_bag, const bag::Contents& b);
void unseat(unsigned pm_slot);
void push(unsigned pm_slot, const proto::Intent& in);
bool take(Out* out);
// Main thread: every ground item alive now (spawns), for a client that just got its snapshot.
std::vector<proto::EntitySpawn> current_items();
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::server::actions
