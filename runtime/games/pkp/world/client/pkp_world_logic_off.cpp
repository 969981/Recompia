// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the game's own world logic switched off (pkp_world_logic_off.h).
#include "world/client/pkp_world_logic_off.h"

#include <atomic>
#include <chrono>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::logic_off {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint64_t kGuestFloor = 0x1000000000ull;   // below: not a guest heap pointer (x0 of a resident update is an actor)
constexpr double kCountLogSeconds = 30.0;

uint64_t g_base = 0;
uint64_t g_res_vt = 0;
std::atomic<bool> g_on{false};
std::atomic<uint64_t> g_skip_res{0}, g_skip_pop{0}, g_skip_cm{0}, g_skip_ai{0}, g_skip_challenge{0}, g_pass_ai{0}, g_pass_res{0}, g_pass_cm{0};
std::atomic<uint64_t> g_skip_home{0}, g_skip_batch{0}, g_skip_weather{0}, g_skip_fruit{0}, g_skip_fruit_fall{0}, g_detects{0};
bool g_up = false;             // game thread
double g_up_s = 0, g_count_s = 0;
unsigned g_stages = 0;
uint64_t g_clock_fixes = 0;
int g_clock_was = -1;   // the clock state before the first hold (put back at remove(): a client leaving to the title)

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

int on_resident_update(::Ctx* c, uint64_t, void*) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    const uint64_t a = c->x[0];
    if (a < kGuestFloor || guest::rd<uint64_t>(a) != g_res_vt) {
        g_pass_res.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    g_skip_res.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

template <std::atomic<uint64_t>* Count>
int on_skip(::Ctx*, uint64_t, void*) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    Count->fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// The character manager frame (x0 = CM): skipped only between comfort tally passes. A pass (0x2c17c0, every 30 frames, 40 residents a
// frame) sets CM + kComfortPassBusy until it ends; the PC's open tick 0x7d41f4 waits while it is set and the carried-part placement did
// not work (red preview, no walking: P6b run 6) with the frame skipped mid-pass. So a running pass is finished (logged), then the frame
// stays off and no new pass starts (P6c).
int on_cm_frame(::Ctx* c, uint64_t, void*) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    const uint64_t cm = c->x[0];
    if (guest::ok(cm + L::kComfortPassBusy, 1) && guest::rd<uint8_t>(cm + L::kComfortPassBusy)) {
        if (g_pass_cm.fetch_add(1, std::memory_order_relaxed) == 0)
            NXLOG_I(kTag, "logic off: a comfort tally pass runs (CM 0x%llx + 0x%llx set): the character manager frame runs until it ends",
                    static_cast<unsigned long long>(cm), static_cast<unsigned long long>(L::kComfortPassBusy));
        return 0;
    }
    g_skip_cm.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// A world decision that returns a value its callers read (P7w: the habitat / home recompute, the population batch): skipped with 0.
template <std::atomic<uint64_t>* Count>
int on_skip_zero(::Ctx* c, uint64_t, void* at) {   // at: the function (main-relative)
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    if (Count->fetch_add(1, std::memory_order_relaxed) == 0)
        NXLOG_I(kTag, "logic off: first skip of a world decision at 0x%llx (from 0x%llx): the server's result comes as field deltas and entities",
                static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(at)), static_cast<unsigned long long>(c->x[30] - g_base));
    c->x[0] = 0;
    return 1;
}

// The fruit-tree tick's two "no fruit" stores into the world's fruit slot (#1269): when fruit create 0x7a6e0c fails here, the tick
// writes -1 to its own object (kept: stops the retry) and to the save slot (x8 + kFruitSlotOff*, the server's). The store is pointed
// at a sink below the stack, so the tick still runs and a client still grows and shows fruit. Rate-limited log, counted.
template <uint64_t Off>
int on_fruit_slot_store(::Ctx* c, uint64_t, void*) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    const uint64_t slot = c->x[8] + Off;
    const uint64_t n = g_skip_fruit.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 20 || n % 1000 == 0)
        NXLOG_I(kTag, "logic off: fruit-tree tick's no-fruit store to save root + 0x%llx (+%llu) dropped here (the server owns it; drop %llu)",
                static_cast<unsigned long long>(slot - guest::deref(g_base + L::kSaveRoot)), static_cast<unsigned long long>(Off),
                static_cast<unsigned long long>(n));
    c->x[8] = guest::scratch(c) - Off;
    return 0;
}

// A placed habitat's detection on this client (P7w, logged: the server detects every habitat; what this one writes is reverted by drift).
int on_detect(::Ctx* c, uint64_t, void*) {
    const uint64_t n = g_detects.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 50 || n % 100 == 0)
        NXLOG_I(kTag, "logic off: this client's game detects placed habitat %u (w1 %u; from 0x%llx; logic off %d; detection %llu)",
                static_cast<unsigned>(c->x[2] & 0xffff), static_cast<unsigned>(c->x[1] & 0xffff),
                static_cast<unsigned long long>(c->x[30] - g_base), g_on.load() ? 1 : 0, static_cast<unsigned long long>(n));
    return 0;
}

// An event runs: its script can wait on a creature AI order (the stage-entry event 3737 sat in its script state for good with every
// tick skipped, screen faded out; P3-NOTES section 6), so the AI ticks while one runs.
int on_ai_tick(::Ctx*, uint64_t, void*) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    if (event_running()) {
        if (g_pass_ai.fetch_add(1, std::memory_order_relaxed) == 0) NXLOG_I(kTag, "logic off: an event runs: the creature AI ticks until it ends");
        return 0;
    }
    g_skip_ai.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

uint64_t save_root() {
    const uint64_t r = guest::rd<uint64_t>(g_base + L::kSaveRoot);
    return guest::ok(r, L::kClockState + 1) ? r : 0;
}

// The clock held: its state byte back to fast-forward whenever the game changed it.
void hold_clock(bool first) {
    const uint64_t r = save_root();
    if (!r) return;
    const uint8_t was = guest::rd<uint8_t>(r + L::kClockState);
    if (was == L::kClockFastForward) return;
    if (g_clock_was < 0) g_clock_was = was;
    guest::wr<uint8_t>(r + L::kClockState, L::kClockFastForward);
    ++g_clock_fixes;
    if (first || g_clock_fixes <= 5 || g_clock_fixes % 1000 == 0)
        NXLOG_I(kTag, "logic off: clock state %u -> %u (daytime %.3f; set %llu times)", was, static_cast<unsigned>(L::kClockFastForward),
                guest::rd<float>(r + L::kDaytime), static_cast<unsigned long long>(g_clock_fixes));
}

void log_counts(const char* when) {
    NXLOG_I(kTag, "logic off (%s): skipped %llu resident updates (%llu other actors passed), %llu population driver runs, %llu character "
                  "manager frames (%llu ran to finish a comfort pass), %llu creature AI ticks (%llu ran during events), %llu challenge "
                  "evaluators; clock set %llu times",
            when, static_cast<unsigned long long>(g_skip_res.load()), static_cast<unsigned long long>(g_pass_res.load()),
            static_cast<unsigned long long>(g_skip_pop.load()), static_cast<unsigned long long>(g_skip_cm.load()),
            static_cast<unsigned long long>(g_pass_cm.load()),
            static_cast<unsigned long long>(g_skip_ai.load()), static_cast<unsigned long long>(g_pass_ai.load()),
            static_cast<unsigned long long>(g_skip_challenge.load()),
            static_cast<unsigned long long>(g_clock_fixes));
    NXLOG_I(kTag, "logic off (%s): skipped %llu habitat / home recomputes, %llu population batches, %llu weather ticks, %llu fruit falls; "
                  "dropped %llu fruit-slot stores; %llu habitat detections ran here",
            when, static_cast<unsigned long long>(g_skip_home.load()), static_cast<unsigned long long>(g_skip_batch.load()),
            static_cast<unsigned long long>(g_skip_weather.load()), static_cast<unsigned long long>(g_skip_fruit_fall.load()),
            static_cast<unsigned long long>(g_skip_fruit.load()), static_cast<unsigned long long>(g_detects.load()));
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_res_vt = base + L::kResidentVtable;
    g_on = false;
    g_up = false;
    g_stages = 0;
    g_clock_fixes = 0;
    g_clock_was = -1;
    hooks.add_entry(base + L::kResidentUpdate, &on_resident_update);
    hooks.add_entry(base + L::kPopulationDriver, &on_skip<&g_skip_pop>);
    hooks.add_entry(base + L::kCharacterManagerFrame, &on_cm_frame);   // only between comfort passes (P6c)
    hooks.add_entry(base + L::kCreatureAiTick, &on_ai_tick);   // the AI behaviours start resident actions and bubbles (P2d)
    // P7w: homes and spawns (the recompute writes m_Home and spawns / removes residents), and the weather's own roll and apply.
    hooks.add_entry(base + L::kHabitatRecompute, &on_skip_zero<&g_skip_home>, reinterpret_cast<void*>(L::kHabitatRecompute));
    hooks.add_entry(base + L::kPopulationBatch, &on_skip_zero<&g_skip_batch>, reinterpret_cast<void*>(L::kPopulationBatch));
    hooks.add_entry(base + L::kWeatherTick, &on_skip<&g_skip_weather>);
    hooks.add_entry(base + L::kHabitatDetect, &on_detect);
    NXLOG_I(kTag, "logic off: hooks on the resident update, the population driver, the character manager frame, the creature AI tick, the "
                  "habitat / home recompute, the population batch and the weather tick (on %.0f s after each stage comes up); habitat "
                  "detection logged", kSettleSeconds);
    hooks.add_entry(base + L::kChallengeTick, &on_skip<&g_skip_challenge>);   // H16: o.client-challenge-history-writer (0x631220 -> 0x637040)
    NXLOG_I(kTag, "logic off: the challenge evaluator 0x%llx is cut too (H16: it writes challenge states the server owns)",
            static_cast<unsigned long long>(L::kChallengeTick));
    // #1269: the fruit slots R+0xa27b98..0xa2c670 are the server's. The tick runs (it grows and shows fruit); only its two slot stores
    // are dropped. The fall (fruit leaving a tree, its ground drop) is the server's and is cut whole.
    hooks.add_mid(base + L::kFruitSlotStore0, &on_fruit_slot_store<L::kFruitSlotOff0>);
    hooks.add_mid(base + L::kFruitSlotStore1, &on_fruit_slot_store<L::kFruitSlotOff1>);
    hooks.add_entry(base + L::kFruitTreeFall, &on_skip<&g_skip_fruit_fall>);
    NXLOG_I(kTag, "logic off: fruit-tree slot stores 0x%llx / 0x%llx dropped and fall 0x%llx cut (#1269: the server owns the fruit slots)",
            static_cast<unsigned long long>(L::kFruitSlotStore0), static_cast<unsigned long long>(L::kFruitSlotStore1),
            static_cast<unsigned long long>(L::kFruitTreeFall));
}

bool on() { return g_on.load(std::memory_order_relaxed); }

// A runner of player slot 0 or 1 (state at +kRunnerNow < 9: not idle) runs an event.
bool event_running() {
    if (!g_base) return false;
    const uint64_t r = guest::deref(g_base + L::kEventRunners);
    if (!guest::ok(r, 2 * L::kRunnerSize)) return false;
    for (uint64_t s = 0; s < 2; ++s)
        if (guest::rd<uint32_t>(r + s * L::kRunnerSize + L::kRunnerNow) < 9) return true;
    return false;
}

void remove() {
    if (g_on) log_counts("stop");
    g_on = false;
    if (g_base && g_clock_was >= 0) {
        if (const uint64_t r = save_root()) {
            guest::wr<uint8_t>(r + L::kClockState, static_cast<uint8_t>(g_clock_was));
            NXLOG_I(kTag, "logic off: removed; the clock state is back to %d", g_clock_was);
        }
    }
    g_clock_was = -1;
    g_base = 0;
}

void game_frame(bool up) {
    if (!g_base) return;
    const double t = now_s();
    if (up != g_up) {
        g_up = up;
        if (up) {
            g_up_s = t;
            ++g_stages;
            NXLOG_I(kTag, "logic off: stage %u up; the game's own logic runs %.0f s more, then goes off", g_stages, kSettleSeconds);
        } else if (g_on.exchange(false)) {
            log_counts("stage down");
            NXLOG_I(kTag, "logic off: stage down (an area load): the game's logic is on until the next stage settles");
        }
    }
    if (!up) return;
    if (!g_on && t - g_up_s >= kSettleSeconds) {
        g_on = true;
        g_count_s = t;
        NXLOG_I(kTag, "logic off: ON for stage %u (residents, population, character manager, creature AI, clock)", g_stages);
        hold_clock(true);
        return;
    }
    if (!g_on) return;
    hold_clock(false);
    if (t - g_count_s >= kCountLogSeconds) {
        g_count_s = t;
        log_counts("running");
    }
}

}  // namespace nxrt::games::pkp::world::client::logic_off
