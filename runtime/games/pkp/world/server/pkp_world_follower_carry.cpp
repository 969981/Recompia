// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/server/pkp_world_follower_carry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_party.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::server::follower_carry {
namespace {

using proto::kTag;
namespace L = layout;
constexpr double kPlayerSeconds = 600.0;   // longer than any player may take to arrive
constexpr double kInviteSeconds = 30.0;    // from the player's arrival to the creature following
constexpr float kFollowsFrom = 500.f;          // world units (5 blocks): nearer than this it walks to its player by itself
constexpr double kAskAgainSeconds = 1.0;   // the game's test may say no while the creature is busy
constexpr unsigned kEveryFrames = 10;

enum class Where : uint8_t { Gone, Travels, Here };
struct Carried {
    unsigned slot = 0;
    uint16_t data = 0;      // the creature's data id: its actor id changes with the area
    double since_s = 0, here_s = 0, asked_s = 0;
    unsigned asked = 0;
};
uint64_t g_base = 0;
std::array<std::atomic<Where>, players::kSlots> g_where{};
// game thread
std::vector<Carried> g_carried;
unsigned g_frames = 0;

uint16_t data_of(::Ctx* c, uint16_t creature) {
    const uint64_t block = party::block_of(c, g_base, creature);
    return block ? guest::rd<uint16_t>(block - L::kFollowBlock + L::kFollowDataId) : 0;
}

// The game's own test of who may leave the area (offline the gates and the map ask it for each follower).
bool can_come(::Ctx* c, uint16_t creature) {
    if (!L::kFollowerCanCome) return true;
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint16_t>(sp + 0x10, creature);
    return guest::call(c, g_base + L::kFollowerCanCome, sp + 0x10, 0, 0, 0, 0, sp) & 1;
}

// The creature with that data id in this area: its actor id, 0 when it is not here.
uint16_t find(::Ctx* c, uint16_t data) {
    const uint64_t m = guest::deref(g_base + L::kPlayerManager);
    for (uint64_t i = 0; m && i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(m + L::kManagerKind2 + 8 * i), part = a ? party::part_of(c, a) : 0;
        if (part && guest::rd<uint16_t>(part + L::kFollowDataId) == data) return guest::rd<uint16_t>(a + L::kPlayerActorId);
    }
    return 0;
}

// Loading the area empties the table, and the arrival reads it soon after: this runs in between.
void fill_table() {
    if (!g_base || g_carried.empty()) return;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    size_t n = 0;
    for (uint64_t i = 0; root && i < L::kFollowCarryCount && n < g_carried.size(); ++i) {
        const uint64_t e = root + L::kFollowCarry + i * L::kFollowCarrySize;
        if (guest::rd<uint16_t>(e)) continue;   // the game's own
        guest::wr<uint16_t>(e, g_carried[n++].data);
        std::memcpy(reinterpret_cast<void*>(e + L::kFollowCarryParents), reinterpret_cast<const void*>(root + L::kOwnUserId), 16);
        guest::wr<uint8_t>(e + L::kFollowCarrySize - 2, 0);
    }
    NXLOG_I(kTag, "followers: %zu of %zu creatures named to the game's arrival", n, g_carried.size());
}

bool on_list(unsigned index, uint16_t creature) {
    const std::vector<uint16_t> v = party::members(g_base, index);
    return std::find(v.begin(), v.end(), creature) != v.end();
}

// The arrival made it follow the save's own player, who is nobody here: its entries on that one's lists go.
void off_own_lists(uint16_t creature) {
    for (const uint64_t index : {uint64_t{L::kPartyOfflineList}, uint64_t{L::kPartyOwnList}}) {
        const party::List l = party::list(g_base, static_cast<unsigned>(index));
        for (unsigned i = 0; i < l.size; ++i)
            if (party::get(l, i) == creature) party::set(l, i, party::empty_id(g_base));
    }
}

// Following began (1) or ended (0): the game's own step for it, which also keeps the save's mark of the own player's followers.
void mark(::Ctx* c, uint64_t block, uint64_t began, uint16_t leader) {
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint16_t>(sp + 0x10, leader);
    guest::call(c, g_base + L::kFollowMark, block, began, sp + 0x10, 0, 0, sp);
}

// It is on its player's list. The game gives a creature on a list its leader only while it has none, and this one still has the own player.
void change_leader(::Ctx* c, uint16_t creature, uint16_t from, uint16_t to) {
    const uint64_t block = party::block_of(c, g_base, creature);
    if (!block) return;
    off_own_lists(creature);
    mark(c, block, 0, from);
    guest::wr<uint16_t>(block + L::kFollowLeader, to);
    mark(c, block, 1, to);
}

// Nobody takes it over: the game's own leave, so it does not stand by the server's body for good. In a session the leave looks on the session's
// list of that player; the arrival ran without one and used the other list.
void let_go(::Ctx* c, uint16_t creature) {
    const uint16_t own = party::actor_of_member(0);
    if (party::leader_of(c, g_base, creature) == own) {
        const party::List l = party::list(g_base, L::kPartyHostLists);
        for (unsigned i = 0; i < l.size && !on_list(L::kPartyHostLists, creature); ++i)
            if (!party::names_actor(party::get(l, i))) party::set(l, i, creature);
        followers::leave(c, own, creature);
        if (const uint16_t still = party::leader_of(c, g_base, creature))
            NXLOG_W(kTag, "followers: creature 0x%x was to be let go, but it STILL has the leader 0x%x", creature, still);
    }
    off_own_lists(creature);
}

// True: this one is over, either way.
bool hand_over(::Ctx* c, Carried& k, double t) {
    const Where where = g_where[k.slot].load(std::memory_order_acquire);
    const uint16_t creature = find(c, k.data);
    // Another player can invite it before the traveller arrives. Member zero is a real leader once on its session list.
    if (creature && k.slot != 0 && party::leader_of(c, g_base, creature) == party::actor_of_member(0) && on_list(L::kPartyHostLists, creature)) {
        off_own_lists(creature);
        return true;
    }
    if (where == Where::Gone || (where == Where::Travels && t - k.since_s > kPlayerSeconds)) {
        if (creature) let_go(c, creature);
        NXLOG_I(kTag, "followers: creature data %u stays here by itself: the player of slot %u is not coming", k.data, k.slot);
        return true;
    }
    if (where != Where::Here || !players::in_slot(g_base, k.slot)) return false;
    if (!k.here_s) k.here_s = t;
    if (creature) {
        const uint16_t own = party::actor_of_member(0), player = party::actor_of_member(k.slot);
        const uint16_t before = party::leader_of(c, g_base, creature);
        // The invite gives no answer. It puts the creature on the player's list, and only the list and the leader say what came of it.
        if ((!before || before == own) && !on_list(L::kPartyHostLists + k.slot, creature) && (!k.asked || t - k.asked_s >= kAskAgainSeconds)) {
            k.asked_s = t;
            ++k.asked;
            const uint64_t sp = guest::scratch(c);
            guest::wr<uint16_t>(sp + 0x10, player);
            guest::wr<uint16_t>(sp + 0x20, creature);
            guest::call(c, g_base + L::kFollowInvite, guest::deref(g_base + L::kPartyManager), sp + 0x10, sp + 0x20, 0, 0, sp);
        }
        // Arrival uses member zero even before a visitor takes over. Its session list confirms the handover.
        const bool listed = on_list(L::kPartyHostLists + k.slot, creature);
        if (before == own && listed) {
            if (player == own) off_own_lists(creature);
            else change_leader(c, creature, own, player);
        }
        const uint16_t leader = party::leader_of(c, g_base, creature);
        if (leader && (leader != own || (leader == player && listed))) {
            // The arrival put it next to the server's own body. From far away it loses its way to the player and leaves it (#1707).
            const uint64_t it = player == own ? 0 : residents::actor_by_id(g_base, creature), body = players::in_slot(g_base, k.slot);
            float to[4] = {}, from[4] = {};
            if (leader == player && it && players::position(body, to) && (to[0] || to[1] || to[2]) && players::position(it, from)) {
                const uint8_t room = (L::kPlayerRoomState && guest::ok(body + L::kPlayerRoomState, L::kPlayerRoomId + 1))
                                         ? guest::rd<uint8_t>(body + L::kPlayerRoomState + L::kPlayerRoomId)
                                         : 0u;
                const bool indoors = room != 0 || (to[0] >= L::kRoomBandX && to[2] >= L::kRoomBandZ);
                const float away = std::hypot(to[0] - from[0], to[1] - from[1], to[2] - from[2]);
                if (indoors) {
                    NXLOG_I(kTag, "followers: creature 0x%x (data %u) skipped warp to slot %u: leader is indoors (room %u, at %.0f %.0f %.0f)",
                            creature, k.data, k.slot, room, to[0], to[1], to[2]);
                } else if (away > kFollowsFrom) {
                    players::warp_creature(c, g_base, it, to);
                    NXLOG_I(kTag, "followers: creature 0x%x (data %u) was %.1f blocks from the player of slot %u: put next to them at %.0f %.0f %.0f", creature,
                            k.data, away / 100.f, k.slot, to[0], to[1], to[2]);
                }
            }
            NXLOG_I(kTag, "followers: creature 0x%x (data %u) of slot %u has the leader 0x%x now (before: 0x%x, on the player's list: %d), %.1f s after "
                          "the player's arrival, asked %u times", creature, k.data, k.slot, leader, before,
                    listed ? 1 : 0, t - k.here_s, k.asked);
            return true;
        }
    }
    if (t - k.here_s < kInviteSeconds) return false;
    const uint64_t block = creature ? party::block_of(c, g_base, creature) : 0;
    NXLOG_W(kTag, "followers: creature data %u did NOT come along to slot %u: %s, leader 0x%x, asked %u times, the game's reason 0x%x: let go", k.data, k.slot,
            creature ? "the game does not let it follow" : "it is not in this area", creature ? party::leader_of(c, g_base, creature) : 0, k.asked,
            block ? guest::rd<uint16_t>(block + L::kFollowRefusal) : 0u);
    if (creature) let_go(c, creature);
    return true;
}

}  // namespace

void reset(uint64_t base) {
    g_base = base;
    g_carried.clear();
    trip::set_before_arrival(&fill_table);
}

void pack(::Ctx* c) {
    if (!g_base) return;
    g_carried.clear();
    size_t stay = 0;
    for (unsigned slot = 0; slot < L::kPartySlotLists && slot < players::kSlots; ++slot) {
        Where here = Where::Here;
        if (!g_where[slot].compare_exchange_strong(here, Where::Travels, std::memory_order_acq_rel)) continue;
        for (const uint16_t id : party::members(g_base, L::kPartyHostLists + slot)) {
            const uint16_t data = data_of(c, id);
            const bool able = data && can_come(c, id);
            if (data && !able) NXLOG_I(kTag, "followers: creature 0x%x (data %u) of slot %u may not leave this area: it stays", id, data, slot);
            if (able && g_carried.size() < L::kFollowCarryCount) g_carried.push_back({slot, data, qpc::seconds()});
            else ++stay;
        }
    }
    if (!g_carried.empty() || stay)
        NXLOG_I(kTag, "followers: %zu creatures travel along, %zu stay (the game carries %llu at most)", g_carried.size(), stay,
                static_cast<unsigned long long>(L::kFollowCarryCount));
}

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    if (!up || g_carried.empty() || !tunnel::active() || ++g_frames % kEveryFrames) return;
    const double t = qpc::seconds();
    for (size_t i = 0; i < g_carried.size();)
        if (hand_over(c, g_carried[i], t)) g_carried.erase(g_carried.begin() + static_cast<ptrdiff_t>(i));
        else ++i;
}

bool holds(::Ctx* c, uint16_t creature) {
    if (g_carried.empty()) return false;
    const uint16_t data = data_of(c, creature);
    for (const Carried& k : g_carried)
        if (k.data == data) return true;
    return false;
}

void player_here(unsigned slot) {
    if (slot < players::kSlots) g_where[slot].store(Where::Here, std::memory_order_release);
}
void player_gone(unsigned slot) {
    if (slot < players::kSlots) g_where[slot].store(Where::Gone, std::memory_order_release);
}
void stayed() {
    for (std::atomic<Where>& w : g_where) {
        Where travels = Where::Travels;
        w.compare_exchange_strong(travels, Where::Here, std::memory_order_acq_rel);
    }
}

}  // namespace nxrt::games::pkp::world::server::follower_carry
