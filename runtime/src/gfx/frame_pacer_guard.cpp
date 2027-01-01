// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation's GPU guard (frame_pacer.h, FramePacer::guard_lets): Smooth steps down to half and then pauses while the GPU is
// saturated and real frames miss the cap, and steps back up when there is room again.
#include "frame_pacer.h"

#include <algorithm>
#include <cstdio>

#include "nxrt/frame_limiter.h"
#include "nxrt/log.h"
#include "nxrt/play.h"
#include "../diag/perf_system.h"

namespace nxrt::gfx {
namespace {
constexpr const char* kTag = "gfx";
}  // namespace

// Steps down only on a sustained GPU-bound state, judged once a second (render thread, from begin()):
// bad second = the real frame interval misses the cap (mean of the second's begin() intervals without its longest one and without gaps
// over 2.5 x the cap: a 57-77 ms streaming hitch drops out; at cap 30 on 60 Hz a GPU-bound run mixes 33 and 50 ms
// intervals, so a median would hide it) by more than 4 % (34.7 ms at cap 30; steady legs 33.0-33.9) AND the GPU is saturated: kgsl
// busy (mean of 4 samples a second) >= 90 %, or the submit to done load (Full real + gen, Half real + gen / 2) over the budget (the cap
// less 0.5 ms). A leaky count of bad seconds (+1 bad, -1 not) reaching 3 steps one down (Full -> Half -> Paused).
// Snapdragon 8 Gen 3 / Adreno 750, cap 30, Smooth, 10 s lines: the failure (heat-soaked, ceiling 422 -> 366 -> 231 MHz) had busy
// 92-97 %, real frames every 35.9-44.6 ms, submit to done 31.8-50.5 ms, input lag 51-113 ms; healthy runs (ceilings 366-1000) busy
// 58-85 %, submit to done 21.3-30.2 ms. With the guard, GPU-bound at a 366 MHz ceiling it went Full -> Half -> Paused in 6 s and input
// lag stayed 54-77 ms against 66-140 ms without it; healthy warm play saw 0-1 bad seconds per 10 s and no step.
// Step up after 5 s x backoff of consecutive room seconds: interval within 2 % of the cap, and the GPU
// predicted under busy_pct - 5 with the step above's generated pictures added: busy x clock / ceiling (the work at the ceiling) plus
// the measured generated picture cost (EMA, scaled from the clock it ran at to the ceiling) x pictures per interval / the cap. Without
// kgsl (Mali, desktop): Paused -> up needs the interval only, Half -> Full the load under the budget - 2 ms. A step up that falls back
// within 15 s doubles the hold (to 8 x).
// Off: uncapped (no budget), Fast.
bool FramePacer::guard_lets() {
    constexpr double margin = 0.5, busy_trip = 0.90;
    constexpr int down_s = 3, up_s = 5;
    constexpr double kMiss = 1.04, kOnCap = 1.02, kUpRoom = 0.05, kHyst = 2.0, kGenDefault = 10.0;   // kGenDefault: ms, no picture measured yet
    constexpr uint64_t kWin = 1000000000ull, kSample = 250000000ull, kFellBack = 15000000000ull, kLog = 10000000000ull, kLogGap = 2000000000ull;
    if (!interp_) return true;
    static const char* const kName[3] = {"full", "half (one generated per two real frames)", "paused"};
    Guard& g = guard_;
    const uint64_t now = FrameLimiter::now_ns();
    const double dt = g.last_ns ? static_cast<double>(now - g.last_ns) * 1e-6 : 0.0;
    g.last_ns = now;
    if (!g.log_ns) {
        g.log_ns = g.changed_ns = g.win_ns = now;
        NXLOG_I(kTag, "frame generation guard: on; steps full <-> half <-> paused; a second is bad when real frames miss the cap by over %.0f %% "
                "with kernel GPU busy >= %.0f %% or submit to done over the cap less %.1f ms; down after %d bad (leaky), up after %d s of room",
                (kMiss - 1.0) * 100.0, busy_trip * 100.0, margin, down_s, up_s);
    }
    g.in_step[g.step] += std::min(dt, 1000.0);
    if (now - g.sample_ns >= kSample) {   // 3 sysfs reads, 4 a second
        g.sample_ns = now;
        diag::GpuLoad l;
        g.kgsl = diag::perf_gpu_load(&l);
        if (g.kgsl) {
            g.busy_sum += l.busy;
            ++g.n_busy;
            g.mhz = l.mhz;
            g.max_mhz = l.max_mhz;
        }
    }
    if (const uint64_t m = meas_.load(std::memory_order_relaxed); (m >> 40) != g.seq) {
        g.seq = m >> 40;
        const double r = static_cast<double>((m >> 20) & 0xFFFFF) * 1e-3, gn = static_cast<double>(m & 0xFFFFF) * 1e-3;
        g.sum_real += r;
        g.sum_gen += gn;
        ++g.n_meas;
        if (g.step != kPaused) {   // (paused: one still in flight from before)
            g.real = g.have ? g.real * 0.75 + r * 0.25 : r;
            g.gen = g.have ? g.gen * 0.75 + gn * 0.25 : gn;
            g.have = true;
            g.gen_mhz = g.mhz;     // the clock the picture ran at (last sample), to scale its cost to the ceiling
        }
    }
    static const FrameLimiter* const lim = play::limiter();   // play mode's, made with its settings (loaded long before the renderer)
    const double fps = lim ? lim->effective_fps() : 0.0;
    char why[320] = "";
    const auto change = [&](GuardStep to) {
        const GuardStep from = g.step;
        g.went_up = to < from;
        g.step = to;
        g.changed_ns = now;
        g.bad = 0;
        g.room = 0;
        g.have = false;   // the next step's load is measured afresh (g.gen stays the picture cost for the next step-up)
        g.flip = false;
        ++g.changes;
        if (now - g.tlog_ns < kLogGap) {   // rate limit: at most one line per 2 s, the rest counted in the next one and the 10 s line
            ++g.unlogged;
            return;
        }
        NXLOG_I(kTag, "frame generation guard: %s -> %s: %s (step-up hold %u x %d s; %llu changes not logged before this)", kName[from], kName[to], why,
                g.backoff, up_s, static_cast<unsigned long long>(g.unlogged));
        g.unlogged = 0;
        g.tlog_ns = now;
    };
    if (fps <= 0.0) {
        if (g.step != kFull) {
            std::snprintf(why, sizeof why, "uncapped (no budget)");
            change(kFull);
        }
    } else {
        const double cap = 1000.0 / fps, budget = cap - margin;
        g.cap = cap;
        g.budget = budget;
        if (dt > 0.0 && dt < 2.5 * cap) {   // longer: a pause (menus, loading), not the cadence
            g.w_sum += dt;
            g.w_max = std::max(g.w_max, dt);
            ++g.w_n;
            g.sum_cad += dt;
            ++g.n_cad;
        }
        if (now - g.win_ns >= kWin) {
            const double secs = static_cast<double>(now - g.win_ns) * 1e-9;
            const bool full_win = g.w_n >= 0.5 * fps * secs;   // fewer: mostly paused (menus, loading): neutral
            const double iv = g.w_n > 1 ? (g.w_sum - g.w_max) / static_cast<double>(g.w_n - 1) : 0.0;
            const double busy = g.n_busy ? g.busy_sum / static_cast<double>(g.n_busy) : -1.0;
            const double load = !g.have ? 0.0 : g.step == kFull ? g.real + g.gen : g.real + g.gen * 0.5;
            const double ceil_mhz = g.max_mhz > 0 ? g.max_mhz : 1.0;
            const double gen_cost = (g.gen > 0.0 ? g.gen : kGenDefault) * (g.gen_mhz > 0 && g.max_mhz > 0 ? g.gen_mhz / ceil_mhz : 1.0);
            const double add = gen_cost / cap * 0.5;   // pictures per interval the step above adds
            const double pred = busy >= 0.0 ? busy * (g.max_mhz > 0 ? g.mhz / ceil_mhz : 1.0) + add : -1.0;
            g.last_iv = iv;
            g.last_busy = busy;
            const bool miss = full_win && iv > cap * kMiss;
            const bool busy_hi = busy >= busy_trip, load_hi = load > budget;
            const bool bad = miss && (busy_hi || load_hi);
            const bool room = full_win && !bad && iv <= cap * kOnCap &&
                              (busy >= 0.0 ? pred < busy_trip - kUpRoom && (g.step == kPaused || !load_hi)
                                           : g.step == kPaused || (g.have && g.real + g.gen < budget - kHyst));
            // a window that is not a full one (menus, loading, a gap with no 3D frames) drains the count too: bad seconds far apart
            // never add up to a step; a gap over 2 s clears it
            if (full_win) g.bad = bad ? g.bad + 1 : std::max(0, g.bad - 1);
            else g.bad = secs > 2.0 ? 0 : std::max(0, g.bad - 1);
            g.room = room ? g.room + 1 : 0;
            g.bad_secs += bad;
            char state[200];
            std::snprintf(state, sizeof state, "real frames every %.1f ms over the last %.1f s (longest left out; cap %.1f ms); kernel GPU %.0f%% busy at %d of %d MHz; "
                          "submit to done %.1f ms (real %.1f + generated %.1f) against the budget %.1f ms",
                          iv, secs, cap, busy * 100.0, g.mhz, g.max_mhz, g.have ? g.real + g.gen : 0.0, g.real, g.gen, budget);
            if (g.step != kPaused && g.bad >= down_s) {
                // a step down soon after a step up doubles the hold; one soon after another step down keeps it (Half -> Paused right
                // after falling back must not reset it to 1)
                const bool soon = now - g.changed_ns < kFellBack;
                g.backoff = soon ? (g.went_up ? std::min<uint32_t>(8, g.backoff * 2) : g.backoff) : 1;
                std::snprintf(why, sizeof why, "GPU-bound %d s (%s); %s", g.bad, busy_hi ? "busy" : "submit to done over the budget", state);
                change(g.step == kHalf ? kPaused : kHalf);
            } else if (g.step != kFull && g.room >= up_s * static_cast<int>(g.backoff)) {
                std::snprintf(why, sizeof why, "room %d s: predicted busy %.0f%% with the generated pictures added (%.1f ms each at the ceiling); %s", g.room,
                              pred * 100.0, gen_cost, state);
                change(g.step == kHalf ? kFull : kHalf);
            }
            g.win_ns = now;
            g.w_sum = g.w_max = g.busy_sum = 0;
            g.w_n = g.n_busy = 0;
        }
    }
    if (now - g.log_ns >= kLog) {
        const double secs = static_cast<double>(now - g.log_ns) * 1e-9;
        NXLOG_I(kTag, "frame generation guard: %s; last %.0f s: full %.1f s, half %.1f s, paused %.1f s; %llu generated pictures skipped, %llu step changes "
                "(%llu not logged); %d bad seconds; generated frame's submit to done %.2f ms = real frame %.2f + generated picture %.2f (%llu, EMA now %.1f + %.1f); "
                "real frames every %.2f ms (last second %.1f); cap %.1f ms, budget %.1f ms; bad count %d of %d, room %d of %d s; kernel GPU %.0f%% busy (last second) "
                "at %d of %d MHz%s",
                kName[g.step], secs, g.in_step[kFull] * 1e-3, g.in_step[kHalf] * 1e-3, g.in_step[kPaused] * 1e-3, static_cast<unsigned long long>(g.skipped),
                static_cast<unsigned long long>(g.changes), static_cast<unsigned long long>(g.unlogged), g.bad_secs,
                g.n_meas ? (g.sum_real + g.sum_gen) / static_cast<double>(g.n_meas) : 0.0, g.n_meas ? g.sum_real / static_cast<double>(g.n_meas) : 0.0,
                g.n_meas ? g.sum_gen / static_cast<double>(g.n_meas) : 0.0, static_cast<unsigned long long>(g.n_meas), g.real, g.gen,
                g.n_cad ? g.sum_cad / static_cast<double>(g.n_cad) : 0.0, g.last_iv, g.cap, g.budget, g.bad, down_s, g.room, up_s * static_cast<int>(g.backoff),
                g.last_busy * 100.0, g.mhz, g.max_mhz, g.kgsl ? "" : " (kgsl not readable: submit to done only)");
        g.in_step[0] = g.in_step[1] = g.in_step[2] = 0;
        g.sum_real = g.sum_gen = g.sum_cad = 0;
        g.n_meas = g.n_cad = g.skipped = g.changes = 0;
        g.bad_secs = 0;
        g.log_ns = now;
    }
    if (g.step == kPaused || (g.step == kHalf && !(g.flip = !g.flip))) {
        ++g.skipped;
        return false;
    }
    return true;
}

}  // namespace nxrt::gfx
