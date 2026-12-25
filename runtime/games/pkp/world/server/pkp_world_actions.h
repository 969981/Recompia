// SPDX-License-Identifier: GPL-3.0-or-later
// World server: authoritative player world actions & menu/bag operations.
// World-modifying actions (break_block, pickup_drop, pickup_part, place_block, drop_held) run directly on the game thread inside
// acting::Scope (pkp_world_acting.h) with immediate poll_items() flushes for ground drops and BagChange emissions for bag mutations.
// Legacy break/pickup/place leaf-intent replay is removed (refused if received). Menu requests run in pkp_world_menu_ops.h.
// Cells reach clients through the dirty-cell module (pkp_world_dirty.h). Ground items are polled every kItemFrames frames and
// immediately after drop-mutating actions (EntitySpawn / EntityDespawn of kind Item).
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
// An item that lies still this long somewhere else than the clients were told is sent again with its place: their own fall is over by then.
inline constexpr uint64_t kItemRestFrames = 60;

struct BagChange {
    unsigned slot = 0;
    std::string uuid;       // whose bag it is: the slot may have a new player by the time this is read
    bag::Contents bag;
    std::string why;
    uint32_t version = 0;   // the record version this change made (P6c)
    std::string carried;    // the old player whose bag came with this change (pkp_world_carry.h); mostly empty
};
// A bag of a player who is away changed (pkp_world_shared_bags.h).
struct AwayBag {
    std::string uuid;
    bag::Contents bag;
    std::string why;
};
// The game took its copy of the world for save `save` after the first `bags` and `away` changes of this Out, before the rest.
struct SaveMark {
    uint32_t save = 0;
    size_t bags = 0, away = 0;
};
struct Refused {
    unsigned slot = 0;
    proto::Refusal refusal;
};
// Each poll publishes its snapshot and ordered changes under the same lock.
struct ItemDelta {
    uint64_t revision;
    std::vector<proto::EntityDespawn> despawns;
    std::vector<proto::EntitySpawn> spawns;
};
struct Out {
    std::vector<Refused> refusals;
    std::vector<ItemDelta> items;
    std::vector<BagChange> bags;
    std::vector<AwayBag> away;   // older than any BagChange of the same player in the same take()
    std::vector<SaveMark> saves;
};

void start(uint64_t base);
void stop();
// Main thread. seat: the player's bag from its record (has_bag false: the game thread gives it a copy of the world's own bag as its
// starter, reported as a BagChange). A bag the game thread already has for this player is newer than the record and wins.
// unseat: its bag goes to the players who are away (pkp_world_shared_bags.h).
void seat(unsigned pm_slot, const std::string& uuid, const std::string& who, bool has_bag, const bag::Contents& b);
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
// The same into a list of the PC's Get Items page (console `putaside`, a rig aid): 0 what was ordered, 1 what was put aside.
void put_aside(unsigned list, uint32_t item, uint8_t count);
// Game thread (P5a): `fn` runs inside the acting scope of the player in `slot` with its body in PM slot `into`.
// False with *why when the player has no bag here or the scope cannot be made (fn did not run).
bool act(::Ctx* c, unsigned slot, unsigned into, const char* what, const std::function<void()>& fn, std::string* why);
bool take(Out* out);
// Main thread: every ground item alive now (spawns), for a client that just got its snapshot.
std::vector<proto::EntitySpawn> current_items(uint64_t& revision);
// Game thread: immediately scans ground drops and emits EntitySpawn/EntityDespawn (with serial).
void poll_items_now();
void game_frame(::Ctx* c, bool stage_up);
// H13: game-thread read of the player's authoritative bag & money for PlayerData digest/resync.
bool bag_of(unsigned slot, bag::Contents* out);
// Game thread: the slot this player's bag is kept in; -1 without a seat.
int seat_of(const std::string& uuid);
// Game-thread commit of a server-authoritative bag/money change (screens/executor); emits BagChange + PlayerRecord.
// `carried`: BagChange::carried.
bool commit_bag(unsigned slot, const bag::Contents& b, const char* why, const std::string& carried = {});
// Game thread: the changed bag of a player who is away, for its record.
void commit_away(const std::string& uuid, const bag::Contents& b, const char* why);
// Game thread: world save `save` holds the world as it is now, so it goes with the bags as they are now.
void mark_save(uint32_t save);
std::string who_in(unsigned slot);   // the seat's log label

}  // namespace nxrt::games::pkp::world::server::actions
