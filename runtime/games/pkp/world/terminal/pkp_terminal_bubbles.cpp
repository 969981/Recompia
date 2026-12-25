// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: short overhead speech bubbles on creatures (pkp_terminal_bubbles.h).
#include "world/terminal/pkp_terminal_bubbles.h"

#include <map>
#include <mutex>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_bubbles.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::terminal::bubbles {
namespace {

namespace L = layout;
namespace wb = world::bubbles;
using proto::kTag;

constexpr uint32_t kWindowFrames = 1800, kLinesPerWindow = 120;

enum class Refusal : uint8_t { None, Absent, NoView };

struct Shown {
    uint64_t actor = 0;
    wb::State state;
};

uint64_t g_base = 0;
std::mutex g_mu;
std::map<uint16_t, wb::State> g_wanted;
uint32_t g_bad_payloads = 0;

// Game thread.
std::map<uint16_t, Shown> g_shown;
std::map<uint16_t, Refusal> g_refused;
uint32_t g_frame = 0, g_lines = 0, g_left_out = 0;

bool can_log() {
    if (g_lines < kLinesPerWindow) {
        ++g_lines;
        return true;
    }
    ++g_left_out;
    return false;
}

void log_refused(uint16_t id, Refusal why, const char* reason) {
    auto& prev = g_refused[id];
    if (prev == why) return;
    prev = why;
    if (can_log()) NXLOG_I(kTag, "bubble: creature 0x%x refused: %s", id, reason);
}

void clear_creature(::Ctx* c, uint16_t id, const Shown& s) {
    const uint64_t actor = residents::actor_by_id(g_base, id);
    if (!actor || actor != s.actor) return;
    const wb::Layer empty;
    for (uint32_t i = 0; i < wb::kLayers; ++i) {
        if (!s.state.layer[i].active()) continue;
        if (wb::apply(c, g_base, actor, i, empty)) {
            if (can_log()) NXLOG_I(kTag, "bubble: creature 0x%x layer %u cleared", id, i);
        } else {
            log_refused(id, Refusal::NoView, "no bubble view on clear");
        }
    }
}

void apply_creature(::Ctx* c, uint16_t id, const wb::State& want) {
    const uint64_t actor = residents::actor_by_id(g_base, id);
    if (!actor) {
        log_refused(id, Refusal::Absent, "creature not here yet");
        return;
    }
    Shown& s = g_shown[id];
    const bool fresh_actor = s.actor != actor;
    bool ok = true;
    for (uint32_t i = 0; i < wb::kLayers; ++i) {
        if (!fresh_actor && s.state.layer[i] == want.layer[i]) continue;
        if (!wb::apply(c, g_base, actor, i, want.layer[i])) {
            log_refused(id, Refusal::NoView, "no bubble view or setter unavailable");
            ok = false;
            break;
        }
        s.state.layer[i] = want.layer[i];
        if (can_log()) NXLOG_I(kTag, "bubble: creature 0x%x layer %u shown -> %s", id, i, wb::text(want.layer[i]).c_str());
    }
    if (ok) {
        s.actor = actor;
        g_refused.erase(id);
    }
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_shown.clear();
    g_refused.clear();
    g_frame = g_lines = g_left_out = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_wanted.clear();
    g_bad_payloads = 0;
}

void on_incoming(const proto::GameEvent& msg) {
    wb::State s;
    if (!wb::parse(msg.data, &s)) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (++g_bad_payloads <= 20 || g_bad_payloads % 100 == 0)
            NXLOG_W(kTag, "bubble: creature 0x%x refused: bad payload size %zu (#%u)", msg.row, msg.data.size(), g_bad_payloads);
        return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (!msg.row) g_wanted.clear();
    else if (s.active()) g_wanted[msg.row] = s;
    else g_wanted.erase(msg.row);
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !L::kBubbleView || !L::kBubbleSetFn) return;
    if (!stage_up) {
        g_shown.clear();
        g_refused.clear();
        return;
    }
    if (++g_frame % kWindowFrames == 0) {
        if (g_left_out) NXLOG_I(kTag, "bubble: %u events left out of log", g_left_out);
        g_lines = g_left_out = 0;
    }
    std::map<uint16_t, wb::State> wanted;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        wanted = g_wanted;
    }
    for (auto it = g_shown.begin(); it != g_shown.end();) {
        if (wanted.count(it->first)) {
            ++it;
            continue;
        }
        clear_creature(c, it->first, it->second);
        g_refused.erase(it->first);
        it = g_shown.erase(it);
    }
    for (const auto& [id, s] : wanted) apply_creature(c, id, s);
}

}  // namespace nxrt::games::pkp::world::terminal::bubbles
