// SPDX-License-Identifier: GPL-3.0-or-later
// World server: pause-when-empty (pkp_world_pause.h).
#include "world/server/pkp_world_pause.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_event_lane.h"
#include "world/server/pkp_world_snapshot.h"

namespace nxrt::games::pkp::world::server::pause {
namespace {

using proto::kTag;
namespace L = layout;
namespace tt = nxrt::services::timetravel;

constexpr uint64_t kGuestFloor = 0x1000000000ull;   // below: not a guest heap pointer
constexpr double kSettleSeconds = 5.0;              // let stage boot and initial clock sync settle before pausing
constexpr double kCountLogSeconds = 60.0;
constexpr int64_t kShortSeconds = 600;              // the game's own limit for time that passed unnoticed
constexpr int64_t kNewDayAt = 5 * 3600;             // everything daily changes at 05:00
constexpr double kSceneStartSeconds = 1.0;          // a scene the tick queued has begun by then
constexpr double kCatchUpSeconds = 30.0;            // the daily change with its scene usually takes 4 s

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
int64_t g_behind = 0;                   // seconds the pauses so far hold the game's clock back
std::atomic<bool> g_catching{false};    // the time the world was empty is being taken over
double g_catch_s = 0;                   // since when
int64_t g_catch_empty = 0;              // the time taken over
std::string g_catch_from;               // the world's date before
uint32_t g_catch_days = 0;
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

uint64_t game_clock() {
    const uint64_t env = guest::deref(g_base + L::kEnvironment);
    return guest::ok(env, L::kEnvClock + 0x100) ? env + L::kEnvClock : 0;
}

std::string world_date(uint64_t r) {
    const int at = static_cast<int>(guest::rd<float>(r + L::kDaytime));
    char b[48];
    std::snprintf(b, sizeof b, "%04u-%02u-%02u %02d:%02d", guest::rd<uint16_t>(r + L::kWorldDate), guest::rd<uint8_t>(r + L::kWorldDate + 2),
                  guest::rd<uint8_t>(r + L::kWorldDate + 3), at / 3600, at / 60 % 60);
    return b;
}

// No midnight and no 05:00 between the two times.
bool same_day(int64_t a, int64_t b) {
    for (const int64_t back : {int64_t{0}, kNewDayAt}) {
        int x[6] = {}, y[6] = {};
        if (!tt::local_calendar(a - back, x) || !tt::local_calendar(b - back, y)) return false;
        if (x[0] != y[0] || x[1] != y[1] || x[2] != y[2]) return false;
    }
    return true;
}

// Asks for what the game does after a sleep, under the conditions it has there.
void ask_catch_up(::Ctx* c, uint64_t r, int64_t empty) {
    g_catch_from = world_date(r);
    g_catch_empty = empty;
    g_catch_days = guest::rd<uint32_t>(r + L::kElapsedDays);
    const uint64_t clock = game_clock(), gm = guest::deref(g_base + L::kGameState);
    const uint64_t isl = guest::deref(guest::rd<uint64_t>(g_base + L::kIslandRoot));
    const uint32_t phase = guest::ok(isl + L::kIslandPhase, 4) ? guest::rd<uint32_t>(isl + L::kIslandPhase) : 0;
    const bool ready = guest::ok(gm + L::kStateStageReady, 1) && guest::rd<uint8_t>(gm + L::kStateStageReady);
    const bool follows = guest::call(c, g_base + L::kUnlocked, L::kUnlockRealTime, 0xff, 0, 0, 0, guest::scratch(c)) & 1;
    if (!L::kClockLookAsked || !clock || !ready || !follows || (phase >= L::kClockOffPhaseFirst && phase <= L::kClockOffPhaseLast)) {
        NXLOG_I(kTag, "pause: the world was empty for %lld s and stays at %s: the game does not follow the real clock here (clock %d, stage ready %d, unlocked %d, phase %u)",
                static_cast<long long>(empty), g_catch_from.c_str(), clock != 0, ready, follows, phase);
        return;
    }
    guest::wr<uint8_t>(clock + L::kClockLookAsked, 1);
    g_catch_s = now_s();
    g_catching.store(true, std::memory_order_release);
}

void watch_catch_up(uint64_t r, double t) {
    const uint64_t clock = game_clock();
    const bool asked = clock && guest::rd<uint8_t>(clock + L::kClockLookAsked), due = clock && guest::rd<uint8_t>(clock + L::kClockDailyDue);
    const event_lane::Runner lane = event_lane::runner(g_base);
    const bool done = !asked && !due && !lane.busy() && !lane.pending && t - g_catch_s >= kSceneStartSeconds;
    if (!done && t - g_catch_s < kCatchUpSeconds) return;
    const long long s = g_catch_empty;
    if (!done)
        NXLOG_W(kTag, "pause: taking over the empty time does not end within %.0f s, the save goes on without it: look asked %d, daily change due %d, lane 0: %s",
                kCatchUpSeconds, asked, due, event_lane::line(lane).c_str());
    NXLOG_I(kTag, "pause: the world was empty for %lld s (%lld d %02lld:%02lld h): its date was %s and is %s now, day %u -> %u; taken over in %.1f s%s", s,
            s / 86400, s / 3600 % 24, s / 60 % 60, g_catch_from.c_str(), world_date(r).c_str(), g_catch_days, guest::rd<uint32_t>(r + L::kElapsedDays),
            t - g_catch_s, done ? "" : ", NOT complete");
    g_catching.store(false, std::memory_order_release);
}

enum class After { Hold, Real, CatchUp };   // what happens to the time the world was empty

void leave_pause(::Ctx* c, uint64_t r, const char* why, After after) {
    // By the game's clock, so a clock that was moved meanwhile counts as time that passed.
    const int64_t now = tt::real_now() + tt::offset();
    const int64_t elapsed = now - (g_pause_real + g_pause_offset);
    const int64_t empty = g_behind + (elapsed > 0 ? elapsed : 0);
    if (after == After::CatchUp && empty < kShortSeconds && same_day(now - (elapsed > 0 ? elapsed : 0), now + g_behind)) after = After::Hold;
    if (after == After::Hold) {
        // The clock goes back before kClockState is restored, so the game's look at the real clock finds no time passed.
        if (elapsed > 0) tt::set_offset(tt::offset() - elapsed);
        g_behind = empty;
    } else {
        tt::set_offset(tt::offset() + g_behind);
        g_behind = 0;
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
            "pause: world RESUMED (%s; paused %lld s, its clock is %lld s behind, tt_offset %+lld -> %+lld s, date %04u-%02u-%02u daytime %.2f s [was %.2f s], "
            "skipped ai=%llu pop=%llu res=%llu cm=%llu)",
            why, static_cast<long long>(elapsed), static_cast<long long>(g_behind), static_cast<long long>(g_pause_offset), static_cast<long long>(tt::offset()),
            static_cast<unsigned>(y_now), static_cast<unsigned>(mo_now), static_cast<unsigned>(d_now), dt_now, g_pause_daytime,
            static_cast<unsigned long long>(g_skip_ai.load()), static_cast<unsigned long long>(g_skip_pop.load()),
            static_cast<unsigned long long>(g_skip_res.load()), static_cast<unsigned long long>(g_skip_cm.load()));
    g_clock_was = -1;
    log_resident_parts();
    if (after == After::CatchUp && r) ask_catch_up(c, r, empty);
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
    g_behind = 0;
    g_catching.store(false, std::memory_order_relaxed);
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

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_enabled || !g_base) return;
    const double t = now_s();
    if (stage_up != g_up) {
        g_up = stage_up;
        if (stage_up) {
            g_up_s = t;
            check_resident_jobs();
        } else if (g_paused.load(std::memory_order_relaxed)) {
            leave_pause(c, save_root(), "stage down", After::Real);   // the next area's start looks at the real clock itself
            return;
        }
        if (!stage_up && g_catching.exchange(false)) NXLOG_W(kTag, "pause: the area went down while the empty time was taken over");
    }
    if (!stage_up) return;

    const int n = g_players.load(std::memory_order_relaxed);
    const bool is_paused = g_paused.load(std::memory_order_relaxed);
    const uint64_t r = save_root();
    if (!r) return;

    if (g_catching.load(std::memory_order_relaxed)) {
        watch_catch_up(r, t);
        return;
    }
    if (!is_paused) {
        if (n == 0 && (t - g_up_s) >= kSettleSeconds && !event_running()) enter_pause(r, t);
        return;
    }

    if (n > 0 && !snapshot::copying()) {   // a save that copies the world now gets one state of it
        leave_pause(c, r, "player connected", After::CatchUp);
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
    if (g_paused.load(std::memory_order_relaxed)) leave_pause(nullptr, save_root(), "server stop", After::Hold);
    g_catching = false;
    g_enabled = false;
    g_base = 0;
}

bool paused() { return g_paused.load(std::memory_order_relaxed); }

bool catching_up() {
    return g_catching.load(std::memory_order_acquire) || (g_paused.load(std::memory_order_acquire) && g_players.load(std::memory_order_acquire) > 0);
}

}  // namespace nxrt::games::pkp::world::server::pause
