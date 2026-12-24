// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's own lists of creatures that follow a player (layout::kPartyManager). The host keeps one per player, a visitor
// keeps those and next to them what the host last told it; the game's own frame work turns the difference into following and stopping.
// Game thread only.
#pragma once
#include <cstdint>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::party {

struct List {
    uint64_t at = 0;      // the ids, u16 each; 0: not there
    unsigned size = 0;
};
List list(uint64_t base, unsigned index);              // index: layout::kPartyHostLists + member and so on
uint16_t get(const List& l, unsigned i);
void set(const List& l, unsigned i, uint16_t id);
bool names_actor(uint16_t id);                         // false for the game's empty entry
uint16_t empty_id(uint64_t base);                      // what the game writes for "nobody"
std::vector<uint16_t> members(uint64_t base, unsigned index);   // the entries that name a creature

// While this lives, the game finds the list of `member` where it looks up whom this process's own player leads.
class AsOwnList {
public:
    AsOwnList(uint64_t base, unsigned member);
    ~AsOwnList();
    AsOwnList(const AsOwnList&) = delete;
    AsOwnList& operator=(const AsOwnList&) = delete;

private:
    uint64_t at_ = 0;   // 0: nothing changed
    List was_;
};

// A creature's part that holds its follow data (+ layout::kFollowBlock), 0 for any other actor.
uint64_t part_of(::Ctx* c, uint64_t actor);
// The follow data of the creature with actor id `creature` (+ layout::kFollowLeader its leader), 0 when it is not here.
uint64_t block_of(::Ctx* c, uint64_t base, uint16_t creature);
// The leader's actor id, 0: none or not here.
uint16_t leader_of(::Ctx* c, uint64_t base, uint16_t creature);
inline uint16_t actor_of_member(unsigned member) { return static_cast<uint16_t>(0x1000u | (member + 1)); }

}  // namespace nxrt::games::pkp::world::party
