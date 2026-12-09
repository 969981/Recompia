// SPDX-License-Identifier: GPL-3.0-or-later
// World client: crafting results sent to the server (pkp_world_craft.h).
#include "world/client/pkp_world_craft.h"

#include <chrono>
#include <deque>
#include <mutex>

#include "core/pkp_layout.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::client::craft {
namespace {

using proto::kTag;
namespace L = layout;

struct InFlight {
    uint32_t seq = 0;
    uint16_t recipe_id = 0;
    uint16_t count = 0;
    double sent_s = 0.0;
};

struct State {
    uint64_t base = 0;
    std::mutex mu;
    std::vector<proto::CraftResult> out;
    std::deque<InFlight> inflight;
    uint32_t next_seq = 0;
    uint64_t total_sent = 0;
    uint64_t total_cleared = 0;
    uint64_t total_expired = 0;
};

State& st() {
    static State s;
    return s;
}

double now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool is_craft_range(uint32_t off) {
    if (off >= L::kRecipeHistory && off < L::kRecipeHistory + L::kRecipeHistoryBytes) return true;
    if (off >= L::kItemHistory && off < L::kItemHistory + L::kItemHistoryMax) return true;
    if (off >= L::kChallengeHistory && off < L::kChallengeHistory + L::kChallengeHistoryBytes) return true;
    if (off >= L::kCraftCountSave && off < L::kCraftCountSave + 2u) return true;
    return false;
}

bool touches_craft_range(uint32_t off, uint32_t len) {
    const uint64_t end = static_cast<uint64_t>(off) + len;
    auto overlaps = [&](uint32_t lo, uint32_t sz) {
        return off < lo + sz && end > lo;
    };
    return overlaps(L::kRecipeHistory, L::kRecipeHistoryBytes) ||
           overlaps(L::kItemHistory, L::kItemHistoryMax) ||
           overlaps(L::kChallengeHistory, L::kChallengeHistoryBytes) ||
           overlaps(L::kCraftCountSave, 2u);
}

// Entry hook on layout::kCraftExecute (0x74df80):
//   x0 = workbench, w1 = recipe_id (1..1499), w2 = count (>0), w3 = consume_materials, w4 = skip_online
// Never skipped: local crafting stays client-local; we record (recipe_id, count) and queue CraftResult.
int on_craft_execute(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint32_t recipe_id = static_cast<uint32_t>(c->x[1] & 0xffffu);
    const uint32_t count = static_cast<uint32_t>(c->x[2]);
    if (recipe_id < 1 || recipe_id > L::kRecipeHistoryMax || count == 0) return 0;

    const uint16_t clamped_count = count > 999u ? 999u : static_cast<uint16_t>(count);
    const double t = now_sec();
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        seq = ++s.next_seq;
        s.out.push_back(proto::CraftResult{seq, static_cast<uint16_t>(recipe_id), clamped_count});
        s.inflight.push_back(InFlight{seq, static_cast<uint16_t>(recipe_id), clamped_count, t});
        ++s.total_sent;
    }
    NXLOG_I(kTag, "craft: client executed recipe %u x%u (consume %u, seq %u): queued CraftResult and tagged in-flight for drift guard",
            recipe_id, static_cast<unsigned>(clamped_count), static_cast<unsigned>(c->x[3] & 1u), seq);
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.base = base;
        s.out.clear();
        s.inflight.clear();
        s.next_seq = 0;
        s.total_sent = s.total_cleared = s.total_expired = 0;
    }
    hooks.add_entry(base + L::kCraftExecute, &on_craft_execute);
    NXLOG_I(kTag, "craft: client hook installed at 0x%llx (CraftResult kind %u)",
            static_cast<unsigned long long>(L::kCraftExecute), static_cast<unsigned>(proto::Kind::CraftResult));
}

void remove() {
    State& s = st();
    uint64_t sent = 0, cleared = 0, expired = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        sent = s.total_sent;
        cleared = s.total_cleared;
        expired = s.total_expired;
        s.out.clear();
        s.inflight.clear();
        s.base = 0;
    }
    NXLOG_I(kTag, "craft: client off (%llu CraftResults sent, %llu cleared by FieldDelta, %llu expired)",
            static_cast<unsigned long long>(sent), static_cast<unsigned long long>(cleared),
            static_cast<unsigned long long>(expired));
}

std::vector<proto::CraftResult> take_out() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::CraftResult> v;
    v.swap(s.out);
    return v;
}

void on_field_delta(const proto::FieldDelta& d) {
    State& s = st();
    bool touches = false;
    for (const proto::FieldRun& run : d.runs) {
        if (touches_craft_range(run.at, static_cast<uint32_t>(run.bytes.size()))) {
            touches = true;
            break;
        }
    }
    if (!touches) return;

    std::lock_guard<std::mutex> lk(s.mu);
    if (s.inflight.empty()) return;
    const InFlight front = s.inflight.front();
    s.inflight.pop_front();
    ++s.total_cleared;
    NXLOG_I(kTag, "craft: FieldDelta seq %u touched craft state: cleared in-flight CraftResult seq %u (recipe %u x%u; %zu remaining)",
            d.seq, front.seq, static_cast<unsigned>(front.recipe_id), static_cast<unsigned>(front.count), s.inflight.size());
}

void game_frame(bool stage_up, double now_s) {
    State& s = st();
    if (!s.base || !stage_up) return;
    std::lock_guard<std::mutex> lk(s.mu);
    while (!s.inflight.empty() && now_s - s.inflight.front().sent_s > kInFlightDeadlineS) {
        const InFlight f = s.inflight.front();
        s.inflight.pop_front();
        ++s.total_expired;
        NXLOG_W(kTag, "craft: in-flight CraftResult seq %u (recipe %u x%u) timed out after %.1f s without FieldDelta; releasing drift guard",
                f.seq, static_cast<unsigned>(f.recipe_id), static_cast<unsigned>(f.count), now_s - f.sent_s);
    }
}

bool in_flight(uint32_t save_off, uint32_t* out_seq) {
    if (!is_craft_range(save_off)) return false;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.inflight.empty()) return false;
    if (out_seq) *out_seq = s.inflight.front().seq;
    return true;
}

}  // namespace nxrt::games::pkp::world::client::craft
