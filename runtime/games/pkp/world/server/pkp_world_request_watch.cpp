// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the watch on ordinary creature requests (pkp_world_request_watch.h).
#include "world/server/pkp_world_request_watch.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_bodies.h"

namespace nxrt::games::pkp::world::server::request_watch {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint32_t kShownModes = 6;   // entries of the mode stack written out

struct Mode {
    uint64_t stack = 0;
    uint32_t word = 0, count = 0;
    uint8_t closing = 0;
    std::array<uint32_t, kShownModes> entries{};
    bool operator==(const Mode&) const = default;
};

// The rest command a script is running: one line when it starts, on each new step, and when it ends.
struct Rest {
    uint64_t track = 0;
    uint32_t command = 0, step = 0;
    uint64_t last_frame = 0;
};

uint64_t g_base = 0, g_frame = 0;
Mode g_mode;
Rest g_rest;
bool g_have_machine = false;
uint32_t g_state = 0;
float g_timer = 0;
double g_next_status = 0;

int32_t mode_id(uint32_t word) { return static_cast<int32_t>(word); }   // -1: normal play

std::string mode_text(const Mode& m) {
    if (!m.stack) return "no mode stack";
    std::string s = std::to_string(mode_id(m.word)) + ", " + std::to_string(m.count) + " queued (";
    for (uint32_t i = 0; i < std::min(m.count, kShownModes); ++i) s += (i ? " " : "") + std::to_string(mode_id(m.entries[i]));
    return s + (m.count > kShownModes ? " ..." : "") + "), closing " + std::to_string(m.closing);
}

// Both event lanes: what each runs and the scene it plays.
std::string scenes() {
    const uint64_t r = guest::deref(g_base + L::kEventRunners);
    if (!r) return "no event runners";
    std::string s;
    for (unsigned lane = 0; lane < L::kTalkLanes; ++lane) {
        const uint64_t run = r + lane * L::kRunnerSize;
        char t[96];
        std::snprintf(t, sizeof t, "%slane %u: state %u, event %u, scene %d", lane ? "; " : "", lane, guest::rd<uint32_t>(run + L::kRunnerNow),
                      guest::rd<uint16_t>(run + L::kRunnerEvent), static_cast<int32_t>(guest::rd<uint32_t>(run + L::kRunnerScene)));
        s += t;
    }
    return s;
}

std::string rest_text() {
    if (!g_rest.command) return "no rest command has run";
    char t[96];
    std::snprintf(t, sizeof t, "last rest command 0x%x, step %u, %llu frames ago", g_rest.command, g_rest.step,
                  static_cast<unsigned long long>(g_frame - g_rest.last_frame));
    return t;
}

void watch_mode() {
    Mode m;
    m.stack = guest::deref(g_base + L::kLocalPlayerStates);
    if (m.stack) {
        m.word = guest::rd<uint32_t>(m.stack + L::kLocalPlayerState);
        m.count = guest::rd<uint32_t>(m.stack);
        m.closing = guest::rd<uint8_t>(m.stack + L::kModeStackClosing);
        for (uint32_t i = 0; i < std::min(m.count, kShownModes); ++i) m.entries[i] = guest::rd<uint32_t>(m.stack + 4 + i * 4);
    }
    if (m == g_mode) return;
    const bool was = g_mode.stack && g_mode.word == L::kModeRest, is = m.stack && m.word == L::kModeRest;
    NXLOG_I(kTag, "request watch: host player's mode %s -> %s%s; host player %s; %s; %s", mode_text(g_mode).c_str(), mode_text(m).c_str(),
            is && !was   ? " (PUT ON a rest object: ordinary requests stand still)"
            : was && !is ? " (OFF the rest object)"
                         : "",
            bodies::slot0_seated() ? "seated by a player" : "idle", scenes().c_str(), rest_text().c_str());
    g_mode = m;
}

// The game's script dispatcher (track, command): runs once a frame while a command is under way. Never changes anything.
int on_script(::Ctx* c, uint64_t, void*) {
    const uint64_t track = c->x[0], cmd = c->x[1];
    if (!g_base || !guest::ok(cmd, 4)) return 0;
    const uint32_t id = guest::rd<uint32_t>(cmd);
    if (id != L::kRestCommandA && id != L::kRestCommandB) return 0;
    const uint32_t step = guest::ok(track + L::kTrackHandlerStep, 4) ? guest::rd<uint32_t>(track + L::kTrackHandlerStep) : 0;
    const bool same = g_rest.track == track && g_rest.command == id && g_frame - g_rest.last_frame <= 1;
    if (!same || g_rest.step != step) {
        const uint64_t runner = guest::deref(track + L::kTrackRunner);
        NXLOG_I(kTag, "request watch: script rest command 0x%x %s: step %u, event %u, scene %d, lane %d, acting slot %d; host player's mode %s", id,
                same ? "goes on" : "STARTS", step, runner ? guest::rd<uint16_t>(runner + L::kRunnerEvent) : 0,
                runner ? static_cast<int32_t>(guest::rd<uint32_t>(runner + L::kRunnerScene)) : -1,
                runner ? static_cast<int>(guest::rd<uint8_t>(runner + L::kRunnerSlot)) : -1, acting::current_slot(), mode_text(g_mode).c_str());
    }
    g_rest = {track, id, step, g_frame};
    return 0;
}

const char* meaning(uint32_t from, uint32_t to) {
    if (to == 0) return "reset by an area load or unload: the hour starts again";
    if (from == 2 && to == 3) return "the hour is over";
    if (from == 3) return to == 4 ? "fewer than two requests open: go on" : "two requests are already open (or this game may not offer): wait again";
    if (from == 4) return to == 5 ? "a creature was picked" : "NO CREATURE passed the game's test: wait again";
    if (from == 5) return to == 6 ? "a request type was picked" : "NO REQUEST TYPE fits: wait again";
    if (from == 6) return to == 7 ? "a target was picked" : "NO TARGET: wait again";
    if (from >= 7 && from <= 9) return to == from + 1 ? "the step passed" : "the step FAILED: wait again";
    if (from == 10) return "the offer was made or refused: compare the open count";
    if (from == 11) return "armed again";
    return "start";
}

uint32_t open_requests() {
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    if (!r) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < L::kGeneralRequestCount; ++i) n += guest::rd<uint8_t>(r + L::kGeneralRequests + i * L::kGeneralRequestSize + L::kGeneralState) != 0;
    return n;
}

void watch_machine(double now) {
    const uint64_t owner = guest::deref(g_base + L::kRequestManager);
    if (!owner || !guest::ok(owner + L::kDailyMachine, L::kDailyTimer + 4)) return;
    const uint64_t m = owner + L::kDailyMachine;
    const uint32_t state = guest::rd<uint32_t>(m);
    const float timer = guest::rd<float>(m + L::kDailyTimer);
    if (!g_have_machine || state != g_state) {
        std::string pick;
        for (uint64_t at = L::kDailyPick; at < L::kDailyTimer; at += 4) {
            char t[16];
            std::snprintf(t, sizeof t, " %08x", guest::rd<uint32_t>(m + at));
            pick += t;
        }
        NXLOG_I(kTag, "request watch: daily routine state %u -> %u (%s); timer %.1f s, %u open, creature 0x%x, pick%s", g_have_machine ? g_state : 0, state,
                g_have_machine ? meaning(g_state, state) : "first look", timer, open_requests(), guest::rd<uint16_t>(m + L::kDailyPick), pick.c_str());
    } else if (timer > g_timer + 1.0f) {
        NXLOG_I(kTag, "request watch: daily routine timer went up %.1f -> %.1f s in state %u: the hour started again", g_timer, timer, state);
    }
    if (now >= g_next_status) {
        g_next_status = now + kStatusSeconds;
        NXLOG_I(kTag, "request watch: status: state %u, timer %.1f s, host player's mode %s, %u open; %s", state, timer, mode_text(g_mode).c_str(),
                open_requests(), !g_mode.stack || g_mode.word < L::kModeCount ? "STANDS STILL (not in normal play)" : "counting");
    }
    g_have_machine = true;
    g_state = state;
    g_timer = timer;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    hooks.add_entry(base + L::kScriptDispatch, &on_script);
}

void stop() {
    g_base = g_frame = 0;
    g_mode = {};
    g_rest = {};
    g_have_machine = false;
    g_next_status = 0;
}

void game_frame(bool stage_up, double now) {
    if (!g_base) return;
    ++g_frame;
    watch_mode();
    if (g_rest.track && g_frame - g_rest.last_frame > 2) {
        NXLOG_I(kTag, "request watch: script rest command 0x%x ENDED at step %u; host player's mode %s", g_rest.command, g_rest.step, mode_text(g_mode).c_str());
        g_rest.track = 0;   // the command and step stay for the next mode line
    }
    if (stage_up) watch_machine(now);
}

}  // namespace nxrt::games::pkp::world::server::request_watch
