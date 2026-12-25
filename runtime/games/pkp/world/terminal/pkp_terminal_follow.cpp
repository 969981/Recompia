// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: creatures that follow a player (pkp_terminal_follow.h).
#include "world/terminal/pkp_terminal_follow.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_party.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_tunnel.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::follow {
namespace {

namespace L = layout;
using proto::kTag;
using Ids = std::vector<uint16_t>;

uint64_t g_base = 0;
uint32_t g_calls = 0, g_invites = 0, g_leaves = 0, g_prompts = 0;
std::mutex g_mu;
std::array<Ids, L::kPartySlotLists> g_wanted;   // what the server said last, by member
std::array<Ids, L::kPartySlotLists> g_shown;    // game thread: what this game had last frame, for the log
bool g_list_missing = false, g_prompt = false;

// One line for the first 20 events of a kind, then every 100th, so a held button cannot flood the log.
bool loud(uint32_t n) { return n <= 20 || n % 100 == 0; }

// In the visitor session these calls only send the request to the server.
bool native() { return pkp_terminal_applying() || tunnel::active(); }
uint16_t id_at(uint64_t p) { return p && guest::ok(p, 2) ? guest::rd<uint16_t>(p) : 0; }

int on_follow_call(::Ctx* c, uint64_t, void*) {
    const bool run = native();
    if (loud(++g_calls))
        NXLOG_I(kTag, "follow: the player calls creature 0x%x, %s (#%u)", id_at(c->x[1]), run ? "asked of the server" : "cut, no visitor session", g_calls);
    if (run) return 0;
    c->x[0] = 0;
    return 1;
}

// Not while a server creature is made before the session either: the game then puts back whom the save marks as the own player's follower. Those
// entries would fill the own player's list, and the server's followers would find no place on it.
int on_invite(::Ctx* c, uint64_t, void*) {
    const bool run = tunnel::active();
    if (loud(++g_invites))
        NXLOG_I(kTag, "follow: party invite from +0x%llx, creature 0x%x, leader 0x%x, %s (#%u)", static_cast<unsigned long long>(c->x[30] - g_base),
                id_at(c->x[2]), id_at(c->x[1]), run ? "native" : "cut", g_invites);
    if (run) return 0;
    c->x[0] = 0;
    return 1;
}

int on_leave(::Ctx* c, uint64_t, void*) {
    if (loud(++g_leaves))
        NXLOG_I(kTag, "follow: party leave from +0x%llx, creature 0x%x, leader 0x%x, %s (#%u)", static_cast<unsigned long long>(c->x[30] - g_base),
                id_at(c->x[3]), id_at(c->x[2]), native() ? "native" : "cut", g_leaves);
    if (native()) return 0;
    c->x[0] = 0;
    return 1;
}

uint64_t body_of(unsigned member) {
    for (unsigned s = 0; s < players::kSlots; ++s)
        if (const uint64_t a = players::in_slot(g_base, s); a && players::member_index(a) == member) return a;
    return 0;
}

bool has(const Ids& ids, uint16_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); }

// The game compares its own list and the told one entry by entry, so a creature that follows already is told at the entry it has here.
void tell(const party::List& own, const party::List& told, const Ids& wanted) {
    Ids missing;
    for (const uint16_t id : wanted) {
        bool here = false;
        for (unsigned i = 0; i < own.size; ++i) here |= party::get(own, i) == id;
        if (!here) missing.push_back(id);
    }
    size_t next = 0;
    const uint16_t none = party::empty_id(g_base);
    for (unsigned i = 0; i < told.size; ++i) {
        const uint16_t id = party::get(own, i);
        uint16_t say = none;
        if (party::names_actor(id)) say = has(wanted, id) ? id : none;
        else if (i < own.size && next < missing.size()) say = missing[next++];
        if (party::get(told, i) != say) party::set(told, i, say);
    }
}

// The game ends following only while the leader has a body. A player who left has none any more: the same end without that part.
void end_without_leader(::Ctx* c, unsigned member, const party::List& own) {
    const uint16_t none = party::empty_id(g_base), leader = party::actor_of_member(member);
    for (unsigned i = 0; i < own.size; ++i) {
        const uint16_t id = party::get(own, i);
        if (!party::names_actor(id)) continue;
        party::set(own, i, none);
        const uint64_t blk = party::block_of(c, g_base, id);
        const bool led = blk && guest::rd<uint16_t>(blk + L::kFollowLeader) == leader;
        if (led) {
            guest::wr<uint16_t>(blk + L::kFollowLeader, none);
            const uint64_t sp = guest::scratch(c);
            guest::wr<uint16_t>(sp + 0x10, leader);
            guest::call(c, g_base + L::kFollowMark, blk, 0, sp + 0x10, 0, 0, sp);
        }
        NXLOG_I(kTag, "follow: creature 0x%x no longer follows member %u, who is gone (was its leader: %d)", id, member, led ? 1 : 0);
    }
}

std::string text_of(const Ids& ids) {
    std::string s;
    for (const uint16_t id : ids) {
        char b[8];
        std::snprintf(b, sizeof b, "%s%x", s.empty() ? "" : " ", id);
        s += b;
    }
    return s.empty() ? "nobody" : s;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_calls = g_invites = g_leaves = g_prompts = 0;
    g_list_missing = g_prompt = false;
    for (Ids& v : g_shown) v.clear();
    hooks.add_entry(base + L::kFollowCall, &on_follow_call);
    hooks.add_entry(base + L::kFollowInvite, &on_invite);
    hooks.add_entry(base + L::kFollowLeave, &on_leave);
    NXLOG_I(kTag, "follow: installed; asking and stopping go to the server, cut only outside the visitor session");
}

void stop() {
    g_base = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    for (Ids& v : g_wanted) v.clear();
}

void on_incoming(const proto::GameEvent& msg) {
    if (msg.row < 1 || msg.row >= L::kPartySlotLists || msg.data.size() != L::kPartyMax * 2) {
        NXLOG_W(kTag, "follow: list for member %u with %zu bytes is not one this client knows", msg.row, msg.data.size());
        return;
    }
    Ids ids;
    for (size_t i = 0; i + 1 < msg.data.size(); i += 2) {
        const uint16_t id = static_cast<uint16_t>(msg.data[i] | msg.data[i + 1] << 8);
        if (party::names_actor(id)) ids.push_back(id);
    }
    NXLOG_I(kTag, "follow: the server says member %u is followed by %s", msg.row, text_of(ids).c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    g_wanted[msg.row] = std::move(ids);
}

void game_frame(::Ctx* c) {
    if (!g_base || !tunnel::active()) return;
    std::array<Ids, L::kPartySlotLists> wanted;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        wanted = g_wanted;
    }
    std::array<uint64_t, L::kPartySlotLists> bodies{};
    for (unsigned m = 1; m < wanted.size(); ++m) {
        const party::List own = party::list(g_base, L::kPartyHostLists + m), told = party::list(g_base, L::kPartyToldLists + m);
        if (!own.at || !told.at) {
            if (!g_list_missing) NXLOG_E(kTag, "follow: the game's lists for member %u are not there; nobody is shown following", m);
            g_list_missing = true;
            return;
        }
        tell(own, told, wanted[m]);
        bodies[m] = body_of(m);
        if (!bodies[m] && wanted[m].empty()) end_without_leader(c, m, own);
    }
    // The game runs its party step at the end of a frame part that this client leaves out (pkp_terminal_frame), so it is called here.
    const uint64_t pm = guest::deref(g_base + L::kPartyManager);
    guest::call(c, g_base + L::kPartyStep, pm, 0, 0, 0, 0, guest::scratch(c));
    if (const uint64_t own = players::in_slot(g_base, 0)) {
        const bool prompt = guest::call(c, g_base + L::kPartyPromptShown, pm, own, 1, 0, 0, guest::scratch(c)) & 1;
        if (prompt != g_prompt && loud(++g_prompts))
            NXLOG_I(kTag, "follow: the hold-up prompt to part ways is %s (#%u)", prompt ? "shown" : "hidden", g_prompts);
        g_prompt = prompt;
    }
    for (unsigned m = 1; m < wanted.size(); ++m) {
        const uint64_t body = bodies[m];
        const Ids now = party::members(g_base, L::kPartyHostLists + m);
        if (now == g_shown[m]) continue;
        g_shown[m] = now;
        NXLOG_I(kTag, "follow: here member %u%s is followed by %s; the server says %s (body here: %d)", m,
                body && body == players::in_slot(g_base, 0) ? " (this player)" : "", text_of(now).c_str(), text_of(wanted[m]).c_str(), body ? 1 : 0);
    }
}

}  // namespace nxrt::games::pkp::world::terminal::follow
