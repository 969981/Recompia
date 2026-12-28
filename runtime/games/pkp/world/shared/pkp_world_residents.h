// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: residents (every kind-2 actor: creature, NPC, wild) through the game's own spawn and removal (modding-docs
// world-server/re/R5-ENTITIES.md 2, P2D-NOTES.md). Game thread only (guest calls). A resident is named by its CharacterStatus index
// ("chara", < layout::kCharaCount), the same on server and client.
//
// The server sends a resident's record with its spawn: the CharacterStatus row (position, heading, data id, flags) and the two AIState
// bytes the game's spawn checks (kind, roster flag). A client that has no actor for it writes that record into its own stage data and
// spawns it with the game's spawn path, which places it at the record's position and builds the model from the data id; the server's
// stream drives it from then on.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::residents {

inline constexpr size_t kPlaceBytes = 6;
inline constexpr size_t kRecordBytes = 0x32;   // CharacterStatus row (0x30), AIState kind, AIState roster flag

// The record of `chara` (empty when the stage data is not there).
std::vector<uint8_t> record(uint64_t base, uint32_t chara);
// What the game's record of `chara` says it does (all 0 when the stage data is not there).
proto::Activity activity(uint64_t base, uint32_t chara);
// True once the game's removal has marked `actor`: its next creature update deletes it, so nothing may be bound to it any more.
bool leaving(uint64_t actor);
// The alive kind-2 actor of `chara`, or 0 (one that is leaving does not count, here and in the next two).
uint64_t actor_of(uint64_t base, uint32_t chara);
// The alive kind-2 actor whose actor id (layout::kPlayerActorId) is `id`, or 0. The id is a creature's number in the game's online messages;
// the server gives it out, and a client makes each creature under the server's number (spawn).
uint64_t actor_by_id(uint64_t base, uint16_t id);
// The actor in the slot of number `id`, a leaving one included, or 0. Nothing else can be made under that number while it is there.
uint64_t slot_holder(uint64_t base, uint16_t id);
// Any actor of `chara` still in the game's list, a leaving one included, or 0.
uint64_t any_actor_of(uint64_t base, uint32_t chara);
// Whether the game's queue of free numbers is as spawn needs it: whole, no number twice, none that a creature has. Empty when good.
std::string check_free_numbers(uint64_t base);
// Every alive kind-2 actor: chara -> actor id. False before the game's actor manager exists.
bool present(uint64_t base, std::map<uint32_t, uint16_t>* out);
// A resident actor's chara, or layout::kCharaCount when `actor` is not one.
uint32_t chara_of(uint64_t base, uint64_t actor);
// What the creatures of rows [from, to) of the save's worn things wear was written: each one standing here gets the game's own mark, and its
// next update draws it again. A stand-in is marked on every change, as it wears another creature's. How many were marked.
size_t redraw_worn(uint64_t base, uint32_t from, uint32_t to);
// For the log: what the save says `actor` wears ("slot:accessory/colour/flag"), on a client also what the game's copy of its host's rows
// says, and the bytes of what its model has on. Empty when this version has no worn things or `actor` is not a resident.
std::string worn_text(uint64_t base, uint64_t actor);
// Slot-0 result of calling the game's own accessory refresh directly on standing creatures of rows [from, to).
struct LooksRefresh {
    size_t count = 0;
    uint8_t attached = 0;   // currently attached accessory in slot 0 (+kLooksAttached)
    uint8_t pending = 0;    // pending attach queued in slot 0 (+kLooksPending)
    uint8_t remove = 0;     // removal flag queued in slot 0 (+kLooksRemove)
};
// Calls the game's own looks refresh directly (for story characters whose per-frame kLooksRedraw path is gated on a parent user id).
LooksRefresh refresh_looks(::Ctx* c, uint64_t base, uint32_t from, uint32_t to);
// Where the game keeps the place the creature of number `id` points at (three i16, kPlaceBytes), or 0.
uint64_t pointed_place(::Ctx* c, uint64_t base, uint16_t id);
// Where creature `actor` keeps which photo subject its pose makes (one byte, 0: none), or 0 when it has no such place (yet).
uint64_t photo_pose(::Ctx* c, uint64_t actor);
// Where that creature keeps whom it does the pose with (u16, an actor id), or 0. pose: what photo_pose gave.
uint64_t photo_partner(uint64_t pose);
// Where creature `actor` keeps what it does at the machine it makes items with (one byte, 0: it does not work there now), or 0.
uint64_t work_pose(::Ctx* c, uint64_t actor);
// Creature `actor`'s talk part (layout::kTalkPart), or 0 when it has none (yet).
uint64_t talk_part(::Ctx* c, uint64_t actor);
// The part's list of talks: what the bubble over the creature is chosen from, in the game's order.
proto::TalkOffers offers(uint64_t part);
std::string offers_text(const proto::TalkOffers& o);   // for the log
// Whether the part's list of talks has this one.
bool offers_talk(uint64_t part, uint16_t talk);
// `rec` (a record()) written into this process's stage data, then the game's spawn: the actor, or 0 with *why.
// id: the number the creature must get (the server's). Its slot is moved to the front of the game's queue of free numbers, where the game's
// spawn takes it. 0: whatever number comes first.
uint64_t spawn(::Ctx* c, uint64_t base, uint32_t chara, const std::vector<uint8_t>& rec, uint16_t id, std::string* why);
// The game's removal of a resident actor (any kind-2 actor), always as on a visitor. False (with *why) when `actor` is not one.
// Only the body goes: the creature's saved records (friendship, home, requests, building work) stay, the server alone decides about those.
// If `ret_out` is non-null, writes the guest return value of kRemoveResident.
bool remove(::Ctx* c, uint64_t base, uint64_t actor, std::string* why, uint64_t* ret_out = nullptr);
// Server: the creature leaves the world for good with all its records, exactly as when a story script removes it.
bool remove_for_good(::Ctx* c, uint64_t base, uint64_t actor);

}  // namespace nxrt::games::pkp::world::residents
