// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's own lists of creatures that follow a player (pkp_world_party.h).
#include "world/shared/pkp_world_party.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::party {

namespace L = layout;

List list(uint64_t base, unsigned index) {
    const uint64_t pg = guest::deref(base + L::kPartyManager), row = pg + L::kPartyLists + index * L::kPartyListSize;
    if (!pg || index > L::kPartyOwnList || !guest::ok(row, 16)) return {};
    const uint64_t at = guest::rd<uint64_t>(row), n = guest::rd<uint64_t>(row + 8);
    if (!n || n > 64 || !guest::ok(at, n * 2)) return {};
    return {at, static_cast<unsigned>(n)};
}

AsOwnList::AsOwnList(uint64_t base, unsigned member) : was_(list(base, L::kPartyOwnList)) {
    const List theirs = member < L::kPartySlotLists ? list(base, L::kPartyHostLists + member) : List{};
    if (!was_.at || !theirs.at) return;
    at_ = guest::deref(base + L::kPartyManager) + L::kPartyLists + L::kPartyOwnList * L::kPartyListSize;
    guest::wr<uint64_t>(at_, theirs.at);
    guest::wr<uint64_t>(at_ + 8, theirs.size);
}
AsOwnList::~AsOwnList() {
    if (!at_) return;
    guest::wr<uint64_t>(at_, was_.at);
    guest::wr<uint64_t>(at_ + 8, was_.size);
}

uint16_t get(const List& l, unsigned i) { return i < l.size ? guest::rd<uint16_t>(l.at + 2 * i) : 0; }
void set(const List& l, unsigned i, uint16_t id) {
    if (i < l.size) guest::wr<uint16_t>(l.at + 2 * i, id);
}

bool names_actor(uint16_t id) { return L::names_actor(id); }
uint16_t empty_id(uint64_t base) { return guest::rd<uint16_t>(base + L::kActorIdNone); }

std::vector<uint16_t> members(uint64_t base, unsigned index) {
    std::vector<uint16_t> r;
    const List l = list(base, index);
    for (unsigned i = 0; i < l.size; ++i)
        if (L::names_actor(get(l, i))) r.push_back(get(l, i));
    return r;
}

uint64_t part_of(::Ctx* c, uint64_t actor) {
    if (!actor || !guest::ok(actor, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(actor);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), actor) & 1)) return 0;
    const uint64_t part = guest::call(c, guest::rd<uint64_t>(vt + L::kFollowPart), actor);
    return guest::ok(part + L::kFollowBlock, 0x20) ? part : 0;
}

uint64_t block_of(::Ctx* c, uint64_t base, uint16_t creature) {
    const uint64_t part = L::names_actor(creature) ? part_of(c, residents::actor_by_id(base, creature)) : 0;
    return part ? part + L::kFollowBlock : 0;
}

uint16_t leader_of(::Ctx* c, uint64_t base, uint16_t creature) {
    const uint64_t blk = block_of(c, base, creature);
    const uint16_t id = blk ? guest::rd<uint16_t>(blk + L::kFollowLeader) : 0;
    return L::names_actor(id) ? id : 0;
}

}  // namespace nxrt::games::pkp::world::party
