// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the creatures the story sends along with a player (pkp_world_story_followers.h).
#include "world/server/pkp_world_story_followers.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_party.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::story_followers {
namespace {

using proto::kTag;
namespace L = layout;
constexpr unsigned kScanFrames = 30;       // how often the creatures are looked through for one the save marks
constexpr double kAgainSeconds = 10.0;     // between two tries to put the same creature back on the list
constexpr unsigned kTries = 6;             // after that it is left alone until it is made anew or the story asks again

uint64_t g_base = 0;
bool g_asks = false;                       // the story's action runs from here, as the player it is about
unsigned g_frames = 0;
std::map<uint16_t, unsigned> g_for;        // creature data id (its actor id changes with the area) -> the slot of the player it was sent along with
struct Tried {
    double at_s = 0;
    unsigned n = 0;
};
std::map<uint16_t, Tried> g_tried;         // creature actor id -> the tries to put it back
std::atomic<uint32_t> g_given_up{0};       // a bit per slot: its seat was given up, g_for still has to forget it

uint16_t id_at(uint64_t p) { return guest::ok(p, 2) ? guest::rd<uint16_t>(p) : 0; }
uint16_t data_of(uint64_t block) { return block ? guest::rd<uint16_t>(block - L::kFollowBlock + L::kFollowDataId) : 0; }

bool on_list(uint16_t creature) {
    const std::vector<uint16_t> v = party::members(g_base, L::kPartyStoryList);
    return std::find(v.begin(), v.end(), creature) != v.end();
}

bool own_row(uint64_t block) { return guest::rd<uint32_t>(block + L::kFollowSaveIndex) < L::kFollowRowCount; }
// The save's mark "the story sends this one along". As the game reads it: row 0 for a creature without a row of its own.
uint64_t mark_of(uint64_t block) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const uint32_t row = guest::rd<uint32_t>(block + L::kFollowSaveIndex);
    return root ? root + L::kFollowRows + (own_row(block) ? row : 0) * L::kFollowRowSize + L::kFollowRowStory : 0;
}
bool marked(uint64_t block) {
    const uint64_t at = mark_of(block);
    return at && guest::rd<uint8_t>(at);
}
// The entry on the story's list still belongs to this creature. A reset takes the mark but neither entry nor leader, and the story's release
// needs both. A new creature under an old entry's number has neither: it cannot be invited while that entry stands.
bool goes_along(uint64_t block) { return marked(block) || party::names_actor(guest::rd<uint16_t>(block + L::kFollowLeader)); }

// The player this process counts as its own right now: the acting one inside a scope, else the server's own body.
uint16_t own_player() {
    const uint64_t a = players::in_slot(g_base, 0);
    return a ? guest::rd<uint16_t>(a + L::kPlayerActorId) : 0;
}

bool player_here(unsigned slot) { return slot > 0 && slot < players::kSlots && story_players::here(slot) && players::in_slot(g_base, slot); }
bool leads(uint16_t leader) {
    for (unsigned slot = 1; slot < players::kSlots; ++slot)
        if (leader == party::actor_of_member(slot)) return player_here(slot);
    return false;
}

// The next player in a seat that was given up is somebody else. One who is only away (an area move, a dropped line) keeps theirs.
void forget_given_up() {
    const uint32_t gone = g_given_up.exchange(0);
    if (gone) std::erase_if(g_for, [gone](const auto& f) { return (gone >> f.second & 1) != 0; });
}

// What the game's own step does for each creature on the story's list, for a player instead of the server's own body. While its player is
// away it goes on with another, or stands still until somebody is here. It returns to its player.
void give_leaders(::Ctx* c) {
    forget_given_up();
    for (const uint16_t npc : party::members(g_base, L::kPartyStoryList)) {
        const uint64_t block = party::block_of(c, g_base, npc);
        if (!block || !goes_along(block)) continue;
        const uint16_t before = guest::rd<uint16_t>(block + L::kFollowLeader);
        const auto sent = g_for.find(data_of(block));
        const bool its_own = sent != g_for.end() && player_here(sent->second);
        if (!its_own && leads(before)) continue;
        std::string how = "it was sent along with";
        const int who = its_own ? static_cast<int>(sent->second) : story_players::owner(&how);
        if (who < 0 && (!marked(block) || !party::names_actor(before))) continue;   // without the mark, its leader is all that says it goes along
        const uint16_t now = who < 0 ? party::empty_id(g_base) : party::actor_of_member(static_cast<unsigned>(who));
        if (now == before) continue;
        guest::wr<uint16_t>(block + L::kFollowLeader, now);
        NXLOG_I(kTag, "followers: the story's creature 0x%x (data %u) follows %s%s%s (leader 0x%x, before 0x%x)", npc, data_of(block),
                who < 0 ? "nobody until a player is here" : actions::who_in(static_cast<unsigned>(who)).c_str(), who < 0 ? "" : ", who ",
                how.c_str(), now, before);
    }
}

// The game's own attach, as the player the story is about. `creature`: where the actor id is.
// False: no player can lead it now.
bool attach(::Ctx* c, uint64_t creature, uint64_t just_joined, const char* reason) {
    const uint16_t npc = id_at(creature);
    std::string how, why;
    const int who = story_players::owner(&how);
    const bool ran = who >= 0 && actions::act(c, static_cast<unsigned>(who), 0, "the story's follower", [&] {
        g_asks = true;
        guest::call(c, g_base + L::kStoryFollower, creature, just_joined);
        g_asks = false;
    }, &why);
    if (!ran) {
        NXLOG_W(kTag, "followers: creature 0x%x is to go along (%s), but no player can lead it (%s): it waits for one", npc, reason,
                who < 0 ? "nobody is here" : why.c_str());
        return false;
    }
    g_for[data_of(party::block_of(c, g_base, npc))] = static_cast<unsigned>(who);
    if (on_list(npc))
        NXLOG_I(kTag, "followers: creature 0x%x goes along with %s (%s), who %s", npc, actions::who_in(static_cast<unsigned>(who)).c_str(), reason,
                how.c_str());
    else
        NXLOG_E(kTag, "followers: creature 0x%x is to go along with %s (%s), but the game did not take it: it follows NOBODY", npc,
                actions::who_in(static_cast<unsigned>(who)).c_str(), reason);
    give_leaders(c);
    return true;
}

// A creature that is gone from the area leaves the story's list and the own player's, as the game does it itself while no session is open.
// Its old entry would count at gates and keep a new creature of that number from being invited: numbers are used again.
void drop_gone(::Ctx* c) {
    for (const uint16_t npc : party::members(g_base, L::kPartyStoryList)) {
        const uint64_t block = party::block_of(c, g_base, npc);
        if (block ? goes_along(block) : residents::slot_holder(g_base, npc) != 0) continue;
        for (const uint64_t index : {uint64_t{L::kPartyStoryList}, uint64_t{L::kPartyOwnList}}) {
            const party::List l = party::list(g_base, static_cast<unsigned>(index));
            for (unsigned i = 0; i < l.size; ++i)
                if (party::get(l, i) == npc) party::set(l, i, party::empty_id(g_base));
        }
        NXLOG_I(kTag, "followers: the story's creature 0x%x is gone from the area: off the story's list (its number is %s)", npc,
                block ? "another creature's now" : "free");
    }
}

// The one kind the game does not put back: that data id, while its part says so and it is not a guest of the area.
bool stays_off(::Ctx* c, uint64_t part) {
    if (guest::rd<uint16_t>(part + L::kFollowDataId) != L::kStoryStaysData) return false;
    const uint16_t index = guest::rd<uint16_t>(part + L::kStoryStaysIndex);
    return (index < L::kStoryStaysIndexFirst || index > L::kStoryStaysIndexLast) &&
           (guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(part) + L::kStoryStaysAsk), part) & 1);
}

// The save still marks a creature the story had sent along, and it is on no list: it was made while the session was open. One made while an
// area loads is put back by the game itself, with the server's own body as leader, and only needs a player (give_leaders).
void put_back(::Ctx* c) {
    const uint64_t m = players::manager(g_base);
    if (!m) return;
    std::map<uint16_t, uint64_t> off;   // actor id -> the actor
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(m + L::kManagerKind2 + 8 * i);
        if (!a || residents::leaving(a)) continue;
        const uint64_t part = party::part_of(c, a);
        const uint16_t npc = guest::rd<uint16_t>(a + L::kPlayerActorId);
        if (!part || !own_row(part + L::kFollowBlock) || !marked(part + L::kFollowBlock) || on_list(npc) || stays_off(c, part)) continue;
        off[npc] = a;
    }
    std::erase_if(g_tried, [&off](const auto& e) { return !off.contains(e.first); });   // that number may be another creature's next time
    std::string how;
    if (story_players::owner(&how) < 0) return;
    const double t = qpc::seconds();
    for (const auto& [npc, a] : off) {
        Tried& tried = g_tried[npc];
        if (tried.n >= kTries || (tried.n && t - tried.at_s < kAgainSeconds)) continue;
        tried = {t, tried.n + 1};
        attach(c, a + L::kPlayerActorId, 0, "the save says so");
        if (on_list(npc)) g_tried.erase(npc);
        else if (tried.n == kTries)
            NXLOG_E(kTag, "followers: creature 0x%x (data %u) could not be put back in %u tries: left alone, it follows NOBODY", npc,
                    data_of(party::block_of(c, g_base, npc)), kTries);
    }
}

// Whoever invited the creature loses it to the story, as the game does it with the player it is sent along with: that one's list is the only
// one it looks through. An entry left on another player's list would keep the creature from being invited again once the story lets it go.
void leave_others(::Ctx* c, uint16_t leader, uint16_t creature) {
    for (unsigned member = 0; member < L::kPartySlotLists; ++member) {
        const uint16_t other = party::actor_of_member(member);
        const auto invited = [&] {
            const std::vector<uint16_t> v = party::members(g_base, L::kPartyHostLists + member);
            return std::find(v.begin(), v.end(), creature) != v.end();
        };
        if (other == leader || !invited()) continue;
        followers::leave(c, other, creature);
        if (invited())
            NXLOG_E(kTag, "followers: the story takes creature 0x%x, but it STAYS on the list of 0x%x, who had invited it: it cannot be invited again",
                    creature, other);
        else
            NXLOG_I(kTag, "followers: the story takes creature 0x%x from 0x%x, who had invited it", creature, other);
    }
}

int on_attach(::Ctx* c, uint64_t, void*) {
    NXLOG_I(kTag, "followers: the story's attach 0x659280(leader 0x%x, creature 0x%x, %llu) from main+0x%llx", id_at(c->x[1]), id_at(c->x[2]),
            static_cast<unsigned long long>(c->x[3] & 1), static_cast<unsigned long long>(c->x[30] - g_base));
    const uint16_t creature = id_at(c->x[2]);
    if (tunnel::active() && party::names_actor(creature)) leave_others(c, id_at(c->x[1]), creature);
    return 0;
}

// The story lets a creature follow "the player": the one of this process, here the server's own hidden body. It is the player the story is
// about. Inside a talk that is the speaker already.
int on_follower(::Ctx* c, uint64_t, void*) {
    if (g_asks || !tunnel::active()) return 0;
    forget_given_up();
    if (acting::current_slot() >= 0) {
        g_for[data_of(party::block_of(c, g_base, id_at(c->x[0])))] = static_cast<unsigned>(acting::current_slot());
        return 0;
    }
    return attach(c, c->x[0], c->x[1], "the story") ? 1 : 0;   // 0: the game marks it with its own player, and a real one gets it later
}

// The story lets a creature join "the player" as if they had invited it: the one of this process, here the server's own hidden body. A player's
// own invite and a talk's come with that player already.
int on_join(::Ctx* c, uint64_t addr, void*) {
    if (g_asks || !tunnel::active() || acting::current_slot() >= 0) return 0;
    const uint64_t creature = c->x[1], notice = c->x[2], flag = c->x[3];
    const uint16_t npc = id_at(creature);
    std::string how, why;
    const int who = story_players::owner(&how);
    const bool ran = who >= 0 && actions::act(c, static_cast<unsigned>(who), 0, "a creature joins for the story", [&] {
        g_asks = true;
        guest::call(c, addr, 0, creature, notice, flag);
        g_asks = false;
    }, &why);
    if (!ran) {
        NXLOG_W(kTag, "followers: creature 0x%x is to join a player for the story, but none can lead it (%s): it joins the server's own body, so "
                      "the story goes on", npc, who < 0 ? "nobody is here" : why.c_str());
        return 0;
    }
    const std::vector<uint16_t> led = party::members(g_base, L::kPartyHostLists + static_cast<unsigned>(who));
    if (std::find(led.begin(), led.end(), npc) != led.end())
        NXLOG_I(kTag, "followers: creature 0x%x joins %s for the story, who %s", npc, actions::who_in(static_cast<unsigned>(who)).c_str(), how.c_str());
    else
        NXLOG_W(kTag, "followers: creature 0x%x was to join %s for the story, but the game did not take it: it is not on their list", npc,
                actions::who_in(static_cast<unsigned>(who)).c_str());
    return 1;
}

// The story's release needs a leader in the creature's block, and that this leader is the process's own player. The creature on the story's
// list may have a player of another game as leader, or nobody.
int on_release(::Ctx* c, uint64_t, void*) {
    const uint16_t npc = id_at(c->x[0]);
    const uint64_t block = tunnel::active() && npc ? party::block_of(c, g_base, npc) : 0;
    if (!block) return 0;
    if (!on_list(npc)) {
        if (!own_row(block) || !marked(block)) return 0;
        guest::wr<uint8_t>(mark_of(block), 0);
        NXLOG_I(kTag, "followers: the story lets creature 0x%x (data %u) go, which was on no list: only its mark in the save goes", npc, data_of(block));
        return 0;
    }
    const uint16_t own = own_player();
    if (own && !party::names_actor(guest::rd<uint16_t>(block + L::kFollowLeader))) guest::wr<uint16_t>(block + L::kFollowLeader, own);
    return 0;
}
int on_leave(::Ctx* c, uint64_t, void*) {
    if (!tunnel::active() || !guest::ok(c->x[1], 2)) return 0;
    const uint16_t leader = id_at(c->x[1]), npc = id_at(c->x[2]), own = own_player();
    NXLOG_I(kTag, "followers: the story lets creature 0x%x go from leader 0x%x, from main+0x%llx (on its list: %d; asked as 0x%x, own: %d)", npc,
            leader, static_cast<unsigned long long>(c->x[30] - g_base), on_list(npc) ? 1 : 0, own,
            own ? static_cast<int>(guest::call(c, g_base + L::kIsLocalPlayer, players::in_slot(g_base, 0)) & 1) : 0);
    g_for.erase(data_of(party::block_of(c, g_base, npc)));
    if (own) guest::wr<uint16_t>(c->x[1], own);   // both callers hand in a copy of their own
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_asks = false;
    g_for.clear();
    g_tried.clear();
    g_given_up = 0;
    hooks.add_entry(base + L::kFollowStoryAttach, &on_attach);
    if (!hooks.add_entry(base + L::kFollowCall, &on_join))
        NXLOG_E(kTag, "followers: the hook of the game's follow call is missing: a creature that joins for the story follows NOBODY");
    if (!L::kStoryFollower) return;
    if (!hooks.add_entry(base + L::kStoryFollower, &on_follower) || !hooks.add_entry(base + L::kStoryRelease, &on_release) ||
        !hooks.add_entry(base + L::kFollowStoryLeave, &on_leave))
        NXLOG_E(kTag, "followers: a hook of the story's followers is missing: a creature the story sends along may follow NOBODY or never stop");
}

void stop() { g_base = 0; }
int player_of(::Ctx* c, uint16_t data) {
    if (!g_base) return -1;
    for (const uint16_t npc : party::members(g_base, L::kPartyStoryList)) {
        const uint64_t block = party::block_of(c, g_base, npc);
        if (!block || data_of(block) != data) continue;
        const uint16_t leader = guest::rd<uint16_t>(block + L::kFollowLeader);
        for (unsigned slot = 1; slot < players::kSlots; ++slot)
            if (leader == party::actor_of_member(slot) && player_here(slot)) return static_cast<int>(slot);
    }
    return -1;
}
void unseat(unsigned slot) { g_given_up.fetch_or(1u << slot); }
void area_down() { g_tried.clear(); }

void game_frame(::Ctx* c) {
    if (!g_base || !L::kStoryFollower || !tunnel::active()) return;
    if (++g_frames % kScanFrames == 0) {
        drop_gone(c);
        put_back(c);
    }
    give_leaders(c);
}

}  // namespace nxrt::games::pkp::world::server::story_followers
