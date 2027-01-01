// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: which creatures follow which player, to the players (pkp_world_party_sync.h).
#include "world/server/pkp_world_party_sync.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_party.h"

namespace nxrt::games::pkp::world::server::party_sync {
namespace {

namespace L = layout;
using proto::kTag;
using Seats = std::array<std::vector<uint16_t>, L::kPartySlotLists>;

uint64_t g_base = 0;
// Game thread.
bool g_was_active = false;
Seats g_sent;
std::map<uint16_t, unsigned> g_asked;   // on a seat's list, but the game has not let it follow yet -> that seat

std::mutex g_mu;
std::array<bool, L::kPartySlotLists> g_snapshot{};
std::vector<Outgoing> g_out;

proto::GameEvent event_of(unsigned slot, const std::vector<uint16_t>& ids) {
    proto::GameEvent e;
    e.event = L::kGameEventParty;
    e.row = static_cast<uint16_t>(slot);
    e.parts = 1;
    e.data.assign(L::kPartyMax * 2, 0);   // 0: an empty entry
    for (size_t i = 0; i < ids.size() && i < L::kPartyMax; ++i) {
        e.data[2 * i] = static_cast<uint8_t>(ids[i]);
        e.data[2 * i + 1] = static_cast<uint8_t>(ids[i] >> 8);
    }
    return e;
}

std::string text_of(const std::vector<uint16_t>& ids) {
    std::string s;
    for (const uint16_t id : ids) {
        char b[8];
        std::snprintf(b, sizeof b, "%s%x", s.empty() ? "" : " ", id);
        s += b;
    }
    return s.empty() ? "nobody" : s;
}

// The creatures on the seat's list that the game has let follow. One that was only asked is on the list too, until its test a frame later.
std::vector<uint16_t> following(::Ctx* c, unsigned slot, std::map<uint16_t, unsigned>* asked) {
    std::vector<uint16_t> r;
    for (const uint16_t id : party::members(g_base, L::kPartyHostLists + slot)) {
        if (party::leader_of(c, g_base, id) == party::actor_of_member(slot)) r.push_back(id);
        else (*asked)[id] = slot;
    }
    return r;
}

void log_refused(::Ctx* c, const Seats& now, const std::map<uint16_t, unsigned>& asked) {
    for (const auto& [id, slot] : g_asked) {
        if (asked.count(id) || std::find(now[slot].begin(), now[slot].end(), id) != now[slot].end()) continue;
        const uint64_t blk = party::block_of(c, g_base, id);
        NXLOG_I(kTag, "party: creature 0x%x does not follow slot %u, the game's test said no (reason 0x%x, creature here: %d)", id, slot,
                blk ? guest::rd<uint16_t>(blk + L::kFollowRefusal) : 0u, blk ? 1 : 0);
    }
}

}  // namespace

void start(uint64_t base) { g_base = base; }

void stop() {
    g_base = 0;
    g_was_active = false;
    g_asked.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    g_snapshot.fill(false);
    g_out.clear();
}

void request_snapshot(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot < g_snapshot.size()) g_snapshot[slot] = true;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    if (!stage_up || !tunnel::active()) {
        g_was_active = false;
        return;
    }
    const bool first = !g_was_active;
    g_was_active = true;
    Seats now;
    std::map<uint16_t, unsigned> asked;
    for (unsigned slot = 0; slot < now.size(); ++slot)
        if (bodies::ready(slot)) now[slot] = following(c, slot, &asked);
    if (first) g_asked.clear();
    log_refused(c, now, asked);
    g_asked.swap(asked);

    std::lock_guard<std::mutex> lk(g_mu);
    if (first) g_out.clear();
    for (unsigned slot = 0; slot < now.size(); ++slot) {
        if (!first && now[slot] == g_sent[slot]) continue;
        if (!first) NXLOG_I(kTag, "party: slot %u is followed by %s (was: %s)", slot, text_of(now[slot]).c_str(), text_of(g_sent[slot]).c_str());
        g_out.push_back({-1, event_of(slot, now[slot])});
    }
    for (unsigned to = 0; to < g_snapshot.size(); ++to) {
        if (!g_snapshot[to]) continue;
        for (unsigned slot = 0; slot < now.size(); ++slot) {
            g_out.push_back({static_cast<int>(to), event_of(slot, now[slot])});
            NXLOG_I(kTag, "party: followers of slot %u to slot %u: %s", slot, to, text_of(now[slot]).c_str());
        }
    }
    g_snapshot.fill(false);
    g_sent = std::move(now);
}

std::vector<Outgoing> take() {
    std::vector<Outgoing> r;
    std::lock_guard<std::mutex> lk(g_mu);
    r.swap(g_out);
    return r;
}

bool admit(::Ctx* c, unsigned slot, uint64_t msg, std::string* why) {
    const uint16_t creature = guest::rd<uint16_t>(msg + L::kPartyReqCreature);
    const bool join = guest::rd<uint8_t>(msg + L::kPartyReqJoin) != 0, all = guest::rd<uint8_t>(msg + L::kPartyReqAll) != 0;
    const uint16_t leader = all ? 0 : party::leader_of(c, g_base, creature);
    NXLOG_I(kTag, "party: slot %u asks: %s, creature 0x%x (here: %d), leader so far 0x%x", slot, all ? "all stop" : join ? "follow" : "stop",
            creature, party::block_of(c, g_base, creature) ? 1 : 0, leader);
    if (all || join || !leader || leader == party::actor_of_member(slot)) return true;
    *why = "the creature follows another player";
    return false;
}

}  // namespace nxrt::games::pkp::world::server::party_sync
