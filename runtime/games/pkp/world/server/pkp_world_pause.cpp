// SPDX-License-Identifier: GPL-3.0-or-later
// World server: pause-when-empty (pkp_world_pause.h).
#include "world/server/pkp_world_pause.h"

#include <array>
#include <atomic>
#include <chrono>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::pause {
namespace {

using proto::kTag;
namespace L = layout;
namespace tt = nxrt::services::timetravel;

constexpr uint64_t kGuestFloor = 0x1000000000ull;   // below: not a guest heap pointer
constexpr double kSettleSeconds = 5.0;              // let stage boot and initial clock sync settle before pausing
constexpr double kCountLogSeconds = 60.0;

uint64_t g_base = 0;
uint64_t g_res_vt = 0;
bool g_enabled = false;
std::atomic<int> g_players{0};
std::atomic<bool> g_paused{false};
std::atomic<uint64_t> g_skip_ai{0}, g_skip_pop{0}, g_skip_res{0}, g_skip_cm{0}, g_pass_cm{0}, g_pass_ev{0};

bool g_up = false;
double g_up_s = 0;
double g_log_s = 0;
int g_clock_was = -1;
int64_t g_pause_real = 0;
int64_t g_pause_offset = 0;
float g_pause_daytime = 0.0f;
uint16_t g_pause_year = 0;
uint8_t g_pause_month = 0;
uint8_t g_pause_day = 0;
uint64_t g_clock_fixes = 0;
std::atomic<uint64_t> g_skip_res_mid{0}, g_skip_res_end{0};   // 3.0.0: the second and third part; g_skip_res counts the first

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t save_root() {
    if (!g_base) return 0;
    const uint64_t r = guest::rd<uint64_t>(g_base + L::kSaveRoot);
    return guest::ok(r, L::kDaytime + 8) ? r : 0;
}

bool event_running() {
    if (!g_base) return false;
    const uint64_t r = guest::deref(g_base + L::kEventRunners);
    if (!guest::ok(r, 2 * L::kRunnerSize)) return false;
    for (uint64_t s = 0; s < 2; ++s)
        if (guest::rd<uint32_t>(r + s * L::kRunnerSize + L::kRunnerNow) < L::kRunnerIdleFrom) return true;
    return false;
}

int on_ai_tick(::Ctx*, uint64_t, void*) {
    if (!g_paused.load(std::memory_order_relaxed)) return 0;
    if (event_running()) {
        g_pass_ev.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    g_skip_ai.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

int on_population(::Ctx*, uint64_t, void*) {
    if (!g_paused.load(std::memory_order_relaxed)) return 0;
    if (event_running()) return 0;
    g_skip_pop.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// 3.0.0: the creature whose update this frame is held, by creature number. The first part decides and the other two follow it, so a pause or
// an event that starts in between never lets part of an update run. The game ends the first part for all creatures before the second starts.
// The game numbers creatures from 0 (players from 1), so the number is the place in this list as it is.
std::array<std::atomic<uint64_t>, L::kManagerKind2Count> g_held{};

int on_resident_part(::Ctx* c, void* part) {
    const uint64_t a = c->x[0];
    if (a < kGuestFloor || guest::rd<uint64_t>(a) != g_res_vt) return 0;
    const unsigned slot = guest::rd<uint16_t>(a + L::kPlayerActorId) & 0xfffu;
    if (slot >= g_held.size()) return 0;   // not a creature of the game's list: all three parts run
    if (!part) {
        const bool hold = g_paused.load(std::memory_order_relaxed) && !event_running();
        g_held[slot].store(hold ? a : 0, std::memory_order_relaxed);
        if (hold) g_skip_res.fetch_add(1, std::memory_order_relaxed);
        return hold;
    }
    if (g_held[slot].load(std::memory_order_relaxed) != a) return 0;
    static_cast<std::atomic<uint64_t>*>(part)->fetch_add(1, std::memory_order_relaxed);
    return 1;
}

int on_resident_update(::Ctx* c, uint64_t, void* part) {
    if constexpr (kGameBuild >= 300) return on_resident_part(c, part);
    if (!g_paused.load(std::memory_order_relaxed)) return 0;
    const uint64_t a = c->x[0];
    if (a < kGuestFloor || guest::rd<uint64_t>(a) != g_res_vt) return 0;
    if (event_running()) return 0;
    g_skip_res.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

int on_cm_frame(::Ctx* c, uint64_t, void*) {
    if (!g_paused.load(std::memory_order_relaxed)) return 0;
    const uint64_t cm = c->x[0];
    if (guest::ok(cm + L::kComfortPassBusy, 1) && guest::rd<uint8_t>(cm + L::kComfortPassBusy)) {
        g_pass_cm.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    if (event_running()) return 0;
    g_skip_cm.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// 3.0.0: the three parts of a creature's update are held together or the pause lets a part of it run.
void log_resident_parts() {
    if constexpr (kGameBuild < 300) return;
    const uint64_t first = g_skip_res.load(), mid = g_skip_res_mid.load(), end = g_skip_res_end.load();
    if (!first && !mid && !end) {
        NXLOG_W(kTag, "pause: NO creature update was held; right only while an event runs or with no creature in the area");
        return;
    }
    if (first == mid && first == end)
        NXLOG_I(kTag, "pause: creature updates held in all three parts: %llu, %llu, %llu", static_cast<unsigned long long>(first),
                static_cast<unsigned long long>(mid), static_cast<unsigned long long>(end));
    else
        NXLOG_W(kTag, "pause: a part of the creature updates STILL RUNS while paused, held: %llu, %llu, %llu", static_cast<unsigned long long>(first),
                static_cast<unsigned long long>(mid), static_cast<unsigned long long>(end));
}

// 3.0.0: the game's three creature jobs must call the three functions the hooks are on.
void check_resident_jobs() {
    if constexpr (kGameBuild < 300) return;
    const uint64_t want[] = {L::kResidentUpdate, L::kResidentUpdateMid, L::kResidentUpdateEnd};
    for (unsigned i = 0; i < 3; ++i) {
        const uint64_t at = g_base + L::kResidentUpdateCalls[i];
        const uint32_t word = guest::ok(at, 4) ? guest::rd<uint32_t>(at) : 0;
        const int64_t to = static_cast<int64_t>(L::kResidentUpdateCalls[i]) + (static_cast<int32_t>(word << 6) >> 6) * int64_t{4};
        if ((word & 0xfc000000u) == 0x94000000u && to == static_cast<int64_t>(want[i])) continue;
        NXLOG_W(kTag, "creature update: part %u is NOT where the hook is (the game's job has code %08x): creatures may run where they must not", i + 1, word);
        return;
    }
    NXLOG_I(kTag, "creature update: the game's three jobs call the three functions the hooks are on");
}

void hold_clock(uint64_t r) {
    const uint8_t cur = guest::rd<uint8_t>(r + L::kClockState);
    if (cur == L::kClockFastForward) return;
    if (g_clock_was < 0) g_clock_was = cur;
    guest::wr<uint8_t>(r + L::kClockState, L::kClockFastForward);
    ++g_clock_fixes;
    if (g_clock_fixes <= 5 || g_clock_fixes % 1000 == 0)
        NXLOG_I(kTag, "pause: clock state re-held %u -> %u (set %llu times)", static_cast<unsigned>(cur),
                static_cast<unsigned>(L::kClockFastForward), static_cast<unsigned long long>(g_clock_fixes));
}

void enter_pause(uint64_t r, double t) {
    const uint8_t cur = guest::rd<uint8_t>(r + L::kClockState);
    g_clock_was = (cur == L::kClockFastForward) ? 0 : static_cast<int>(cur);
    guest::wr<uint8_t>(r + L::kClockState, L::kClockFastForward);
    g_pause_real = tt::real_now();
    g_pause_offset = tt::offset();
    g_pause_daytime = guest::rd<float>(r + L::kDaytime);
    g_pause_year = guest::rd<uint16_t>(r + L::kDaytime + 4);
    g_pause_month = guest::rd<uint8_t>(r + L::kDaytime + 6);
    g_pause_day = guest::rd<uint8_t>(r + L::kDaytime + 7);
    g_log_s = t;
    g_paused.store(true, std::memory_order_release);
    NXLOG_I(kTag,
            "pause: world PAUSED (0 players; %04u-%02u-%02u daytime %.2f s, clock_state %u -> %u, host_utc %lld, tt_offset %+lld s)",
            static_cast<unsigned>(g_pause_year), static_cast<unsigned>(g_pause_month), static_cast<unsigned>(g_pause_day),
            g_pause_daytime, static_cast<unsigned>(cur), static_cast<unsigned>(L::kClockFastForward),
            static_cast<long long>(g_pause_real), static_cast<long long>(g_pause_offset));
}

void leave_pause(uint64_t r, const char* why) {
    const int64_t now_utc = tt::real_now();
    const int64_t elapsed = now_utc - g_pause_real;
    if (elapsed > 0) {
        // Shift the user clock back by the paused wall-clock span BEFORE restoring kClockState so f_71001f9140 sees ~0 elapsed real
        // seconds and does not advance m_daytime, roll over days (0x1fa6e4 / 0x1facd4), or trigger the 600 s catch-up (0x464b00).
        tt::set_offset(g_pause_offset - elapsed);
    }
    if (r) {
        const uint8_t restore = (g_clock_was >= 0 && g_clock_was != L::kClockFastForward) ? static_cast<uint8_t>(g_clock_was) : 0;
        guest::wr<uint8_t>(r + L::kClockState, restore);
    }
    g_paused.store(false, std::memory_order_release);
    const float dt_now = r ? guest::rd<float>(r + L::kDaytime) : g_pause_daytime;
    const uint16_t y_now = r ? guest::rd<uint16_t>(r + L::kDaytime + 4) : g_pause_year;
    const uint8_t mo_now = r ? guest::rd<uint8_t>(r + L::kDaytime + 6) : g_pause_month;
    const uint8_t d_now = r ? guest::rd<uint8_t>(r + L::kDaytime + 7) : g_pause_day;
    NXLOG_I(kTag,
            "pause: world RESUMED (%s; paused %lld s, tt_offset %+lld -> %+lld s, date %04u-%02u-%02u daytime %.2f s [was %.2f s], "
            "skipped ai=%llu pop=%llu res=%llu cm=%llu)",
            why, static_cast<long long>(elapsed), static_cast<long long>(g_pause_offset), static_cast<long long>(tt::offset()),
            static_cast<unsigned>(y_now), static_cast<unsigned>(mo_now), static_cast<unsigned>(d_now), dt_now, g_pause_daytime,
            static_cast<unsigned long long>(g_skip_ai.load()), static_cast<unsigned long long>(g_skip_pop.load()),
            static_cast<unsigned long long>(g_skip_res.load()), static_cast<unsigned long long>(g_skip_cm.load()));
    g_clock_was = -1;
    log_resident_parts();
}

}  // namespace

void install(HookSet& hooks, uint64_t main_base, bool enabled) {
    g_base = main_base;
    g_res_vt = main_base + L::kResidentVtable;
    g_enabled = enabled;
    g_players.store(0, std::memory_order_relaxed);
    g_paused.store(false, std::memory_order_relaxed);
    g_up = false;
    g_up_s = 0;
    g_log_s = 0;
    g_clock_was = -1;
    g_clock_fixes = 0;
    g_skip_ai = g_skip_pop = g_skip_res = g_skip_cm = g_pass_cm = g_pass_ev = 0;
    g_skip_res_mid = g_skip_res_end = 0;
    for (auto& h : g_held) h.store(0, std::memory_order_relaxed);
    if (!enabled) {
        NXLOG_I(kTag, "pause: world_pause_when_empty = false (world keeps ticking when empty)");
        return;
    }
    hooks.add_entry(main_base + L::kCreatureAiTick, &on_ai_tick);
    hooks.add_entry(main_base + L::kPopulationDriver, &on_population);
    hooks.add_entry(main_base + L::kResidentUpdate, &on_resident_update);
    if constexpr (kGameBuild >= 300) {
        hooks.add_entry(main_base + L::kResidentUpdateMid, &on_resident_update, &g_skip_res_mid);
        hooks.add_entry(main_base + L::kResidentUpdateEnd, &on_resident_update, &g_skip_res_end);
    }
    hooks.add_entry(main_base + L::kCharacterManagerFrame, &on_cm_frame);
    NXLOG_I(kTag, "pause: world_pause_when_empty = true (hooks on AI tick, population, residents, CM; pauses %.0f s after stage up when empty)",
            kSettleSeconds);
}

void set_players(int count) { g_players.store(count, std::memory_order_relaxed); }

void game_frame(bool stage_up) {
    if (!g_enabled || !g_base) return;
    const double t = now_s();
    if (stage_up != g_up) {
        g_up = stage_up;
        if (stage_up) {
            g_up_s = t;
            check_resident_jobs();
        } else if (g_paused.load(std::memory_order_relaxed)) {
            leave_pause(save_root(), "stage down");
            return;
        }
    }
    if (!stage_up) return;

    const int n = g_players.load(std::memory_order_relaxed);
    const bool is_paused = g_paused.load(std::memory_order_relaxed);
    const uint64_t r = save_root();
    if (!r) return;

    if (!is_paused) {
        if (n == 0 && (t - g_up_s) >= kSettleSeconds && !event_running()) enter_pause(r, t);
        return;
    }

    if (n > 0) {
        leave_pause(r, "player connected");
        return;
    }

    hold_clock(r);
    if (t - g_log_s >= kCountLogSeconds) {
        g_log_s = t;
        NXLOG_I(kTag, "pause: still paused (%lld s elapsed, daytime %.2f s, skipped ai=%llu pop=%llu res=%llu cm=%llu)",
                static_cast<long long>(tt::real_now() - g_pause_real), guest::rd<float>(r + L::kDaytime),
                static_cast<unsigned long long>(g_skip_ai.load()), static_cast<unsigned long long>(g_skip_pop.load()),
                static_cast<unsigned long long>(g_skip_res.load()), static_cast<unsigned long long>(g_skip_cm.load()));
        log_resident_parts();
    }
}

void stop() {
    if (g_paused.load(std::memory_order_relaxed)) leave_pause(save_root(), "server stop");
    g_enabled = false;
    g_base = 0;
}

bool paused() { return g_paused.load(std::memory_order_relaxed); }

}  // namespace nxrt::games::pkp::world::server::pause
