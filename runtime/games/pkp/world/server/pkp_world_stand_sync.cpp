// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: what the creatures offer at their stands, to the players (pkp_world_stand_sync.h).
#include "world/server/pkp_world_stand_sync.h"

#include <array>
#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_stands.h"

namespace nxrt::games::pkp::world::server::stand_sync {
namespace {

namespace L = layout;
using proto::kTag;
using Open = std::map<uint16_t, stands::Record>;   // creature number -> its record, creatures at a stand only

uint64_t g_base = 0;
// Game thread.
bool g_was_active = false;
Open g_sent;

std::mutex g_mu;
std::array<bool, L::kPartySlotLists> g_snapshot{};
std::vector<Outgoing> g_out;

proto::GameEvent event_of(uint16_t id, const stands::Record& r) { return {L::kGameEventStand, id, 1, stands::bytes(r)}; }

// Creature 0 is none: everything the players were told so far is over.
proto::GameEvent forget() { return event_of(0, {}); }

void log(::Ctx* c, uint16_t id, const stands::Record& r) {
    uint16_t owner = 0;
    const int n = stands::laid_out(c, g_base, r, &owner);
    NXLOG_I(kTag, "stand: creature 0x%x, %s; here %d goods laid out for creature 0x%x", id, stands::text(r).c_str(), n, owner);
}

}  // namespace

void start(uint64_t base) { g_base = base; }

void stop() {
    g_base = 0;
    g_was_active = false;
    g_sent.clear();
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
    std::map<uint32_t, uint16_t> creatures;
    if (!residents::present(g_base, &creatures)) return;
    const bool first = !g_was_active;   // the area's first frame that has its creatures
    g_was_active = true;
    Open now;
    for (const auto& [chara, id] : creatures) {
        const stands::Record r = stands::read(g_base, residents::actor_by_id(g_base, id));
        if (r.open) now[id] = r;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (first) {   // another area, other creatures
        g_out.clear();
        g_out.push_back({-1, forget()});
        g_sent.clear();
    }
    for (const auto& [id, was] : g_sent) {
        if (now.count(id)) continue;
        stands::Record r = was;
        r.open = false;
        log(c, id, r);
        g_out.push_back({-1, event_of(id, r)});
    }
    for (const auto& [id, r] : now) {
        const auto it = g_sent.find(id);
        if (it != g_sent.end() && it->second == r) continue;
        log(c, id, r);
        g_out.push_back({-1, event_of(id, r)});
    }
    for (unsigned to = 1; to < g_snapshot.size(); ++to) {
        if (!g_snapshot[to]) continue;
        g_out.push_back({static_cast<int>(to), forget()});
        for (const auto& [id, r] : now) g_out.push_back({static_cast<int>(to), event_of(id, r)});
        NXLOG_I(kTag, "stand: %zu open stands to slot %u", now.size(), to);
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

}  // namespace nxrt::games::pkp::world::server::stand_sync
