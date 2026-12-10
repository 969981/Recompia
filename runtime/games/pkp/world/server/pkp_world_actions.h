// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' actions (modding-docs world-server/PLAN.md 6.2, D9; P4-NOTES.md). The session layer hands in each intent a
// client sent (main thread); the game thread runs it through the game's own path for that player and reports what it changed. Every
// intent runs inside the acting scope (pkp_world_acting.h): the player's own bag in the game's one bag and the player's own server body in
// PM slot 0, so drops land at the player's body, pickups use its reach, and the 4th player (slot 0) acts through the server's own body.
//   break         the block break leaf (layout::kBreakLeaf) with the arguments the client's player called it with.
//   break part    (P6e) a placed part covers the cell; the part break leaf (layout::kBreakPartLeaf) with the client's arguments, its x5
//                 tool record copied into the scratch area: the part goes, a container's contents drop as ground items.
//   break drop    (P6e) the player's last break or part break removed something here; the tool hit's drop (layout::kBreakDrop) with
//                 the client's item slot and position (the block's or the part's item).
//   place         the item's record must say it places a block (kind 1) and the block must be the item's (or, for a natural block, a
//                 variant the game's placement stores); the item must be in the player's bag. The cell writer (layout::kCellWriter)
//                 with the client's arguments, then one of the item taken from the player's bag.
//   add part      the item the part is picked up as (layout::kPartItem) must be in the player's bag; the part add (layout::kPartAdd)
//                 with the client's record and descriptor (none: the game's default); one of the item taken when it placed the part.
//   pick up part  the part anchored at the cell must be the part the client saw; the placed-part pick-up (layout::kPartPickUp, lane 0 =
//                 the acting body) puts its item in the player's bag and removes it.
//   pickup        the ground item in that net slot, when it still holds the item the client saw, through the game's pickup
//                 (layout::kDropPickup) with the acting body.
//   drop          the bag drop (layout::kBagDrop) on the acting body with the client's bar slot.
//   bag order     taken when it holds the same items as the player's record.
// A refused intent is logged and answered with a Refusal and the player's record (its bag as the server keeps it). Cells reach clients
// through the dirty-cell module (pkp_world_dirty.h), whatever wrote them. Ground items: the drop manager's lists are read every
// kItemFrames frames; a new item is a spawn, a gone one a despawn (EntitySpawn / EntityDespawn of kind Item). A changed bag goes to its
// owner (PlayerRecord) and into its record. Every intent, refusal and change is logged.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_bag.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::actions {

inline constexpr int kItemFrames = 6;

struct BagChange {
    unsigned slot = 0;
    bag::Contents bag;
    std::string why;
    uint32_t version = 0;   // the record version this change made (P6c)
};
struct Refused {
    unsigned slot = 0;
    proto::Refusal refusal;
};
struct Out {
    std::vector<Refused> refusals;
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
// The slot's record version now (any thread): what a join's record carries.
uint32_t record_version(unsigned pm_slot);
void push(unsigned pm_slot, const proto::Intent& in);
// Main thread: the operator's cell edit (console `setblock`): the game's cell writer on the game thread, outside any player's scope,
// as the game's own scripts write cells (the dirty-cell module sends it like any other server change).
void edit_cell(int x, int y, int z, uint16_t block);
// Main thread: the operator's resident placement (console `tpnpc`, a rig aid for talks): the resident `chara` moved to kPlaceAhead
// units in front of the body in PM slot `slot` (along `heading`, the one the player's positions carry), turned to face it (the actor's
// own set-position and set-heading); the stream carries it. It is placed again every game frame for kPlaceHoldFrames (its own walk
// would take it out of the talk selector's reach before the press, P5a), quietly; a new tpnpc for it starts a new hold.
inline constexpr float kPlaceAhead = 70.0f;
inline constexpr unsigned kPlaceHoldFrames = 600;
void place_resident(uint32_t chara, unsigned slot, float heading);
// Main thread: the operator's gift (console `give`, a rig aid): `count` of item id `item` added to the record bag of the player in `slot`
// (stacked onto a slot of the same item, else the first empty slot) on the game thread; the player gets it as a BagChange.
void give(unsigned slot, uint32_t item, uint8_t count);
// Game thread (P5a): `fn` runs inside the acting scope of the player in `slot` with its body in PM slot `into` (a talk's start and its
// lane's ticks, pkp_world_talks.h); a bag it changed becomes a BagChange (`what` names it). Inside a scope already: fn runs as it is.
// False with *why when the player has no bag here or the scope cannot be made (fn did not run).
bool act(::Ctx* c, unsigned slot, unsigned into, const char* what, const std::function<void()>& fn, std::string* why);
bool take(Out* out);
// Main thread: every ground item alive now (spawns), for a client that just got its snapshot.
std::vector<proto::EntitySpawn> current_items();
void game_frame(::Ctx* c, bool stage_up);
// H13: game-thread read of the player's authoritative bag & money for PlayerData digest/resync.
bool bag_of(unsigned slot, bag::Contents* out);
// Game-thread commit of a server-authoritative bag/money change (screens/executor); emits BagChange + PlayerRecord.
bool commit_bag(unsigned slot, const bag::Contents& b, const char* why);

}  // namespace nxrt::games::pkp::world::server::actions
