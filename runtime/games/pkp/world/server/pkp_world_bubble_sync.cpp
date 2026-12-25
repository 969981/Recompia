// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: short overhead speech bubbles on creatures, to the players (pkp_world_bubble_sync.h).
#include "world/server/pkp_world_bubble_sync.h"

#include <array>
#include <map>
#include <mutex>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_bubbles.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::bubble_sync {
namespace {

namespace L = layout;
using proto::kTag;
using Active = std::map<uint16_t, bubbles::State>;

constexpr uint32_t kWindowFrames = 1800, kLinesPerWindow = 120;

uint64_t g_base = 0;
// Game thread.
bool g_was_active = false;
Active g_sent;
uint32_t g_frame = 0, g_lines = 0, g_left_out = 0;

std::mutex g_mu;
std::array<bool, L::kPartySlotLists> g_snapshot{};
std::vector<Outgoing> g_out;

proto::GameEvent event_of(uint16_t id, const bubbles::State& s) { return {L::kGameEventBubble, id, 1, bubbles::bytes(s)}; }

// Creature 0 is none: everything the players were told so far is over.
proto::GameEvent forget() { return event_of(0, {}); }

void log_change(uint16_t id, const bubbles::State& was, const bubbles::State& now) {
    for (uint32_t i = 0; i < bubbles::kLayers; ++i) {
        if (was.layer[i] == now.layer[i]) continue;
        if (g_lines >= kLinesPerWindow) {
            ++g_left_out;
            continue;
        }
        ++g_lines;
        NXLOG_I(kTag, "bubble: creature 0x%x layer %u -> %s", id, i, bubbles::text(now.layer[i]).c_str());
    }
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_was_active = false;
    g_sent.clear();
    g_frame = g_lines = g_left_out = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_snapshot.fill(false);
    g_out.clear();
}

void request_snapshot(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot < g_snapshot.size()) g_snapshot[slot] = true;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !L::kBubbleView || !L::kBubbleSetFn) return;
    if (!stage_up || !tunnel::active()) {
        g_was_active = false;
        return;
    }
    if (++g_frame % kWindowFrames == 0) {
        if (g_left_out) NXLOG_I(kTag, "bubble: %u changes left out of log", g_left_out);
        g_lines = g_left_out = 0;
    }
    std::map<uint32_t, uint16_t> creatures;
    if (!residents::present(g_base, &creatures)) return;
    const bool first = !g_was_active;
    g_was_active = true;
    Active now;
    for (const auto& [chara, id] : creatures) {
        bubbles::State s;
        if (bubbles::read(c, residents::actor_by_id(g_base, id), &s) && s.active()) now[id] = s;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (first) {
        g_out.clear();
        g_out.push_back({-1, forget()});
        g_sent.clear();
    }
    for (const auto& [id, was] : g_sent) {
        if (now.count(id)) continue;
        const bubbles::State empty;
        log_change(id, was, empty);
        g_out.push_back({-1, event_of(id, empty)});
    }
    for (const auto& [id, s] : now) {
        const auto it = g_sent.find(id);
        if (it != g_sent.end() && it->second == s) continue;
        log_change(id, it != g_sent.end() ? it->second : bubbles::State{}, s);
        g_out.push_back({-1, event_of(id, s)});
    }
    for (unsigned to = 1; to < g_snapshot.size(); ++to) {
        if (!g_snapshot[to]) continue;
        g_out.push_back({static_cast<int>(to), forget()});
        for (const auto& [id, s] : now) g_out.push_back({static_cast<int>(to), event_of(id, s)});
        NXLOG_I(kTag, "bubble: %zu active bubbles to slot %u", now.size(), to);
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

}  // namespace nxrt::games::pkp::world::server::bubble_sync
