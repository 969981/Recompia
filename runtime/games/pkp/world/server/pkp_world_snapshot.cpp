// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the join snapshot and the world save (pkp_world_snapshot.h).
#include "world/server/pkp_world_snapshot.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "world/server/pkp_world_backups.h"
#include "world/server/pkp_world_event_lane.h"
#include "world/server/pkp_world_pause.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_scene_limits.h"
#include "world/server/pkp_world_talk_photo.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_travel.h"
#include "world/shared/pkp_world_dream.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::server::snapshot {
namespace {

using proto::kTag;
namespace L = layout;
namespace fsapi = nxrt::services::fsapi;

constexpr const char* kCaptureDir = "/G00/";   // the game's save of the world (G0.3-RUNTIME 1): the autosave writes only there
constexpr const char* kSaveKey = "account/";   // the user's save data (fs.cpp save_key)
constexpr double kStartSeconds = 10.0;         // the autosave must leave idle this soon after the ask
constexpr double kRunSeconds = 60.0;           // and be back at idle this soon after that
constexpr int kTries = 3;
constexpr double kSampleSeconds = 0.5;         // while a start is waited for: how often the gate is read again
constexpr int kSampleLines = 12;               // and how many changes of it are logged per ask
// The game does not save while a scene is queued or plays, and a talk between taking something and recording it must not be saved either.
// Both have limits of their own. Only when the server stops or a scene is stuck the save is asked for anyway after this long.
constexpr double kTalkWaitSeconds = 90.0;
constexpr double kAboutToSeconds = 1.0, kCopySeconds = 5.0;   // from the ask to the copy, usually one frame; the copy, usually 0.9 s
constexpr double kFlagsWaitSeconds = 30.0;     // the longest wait for the autosave to be switched on before asking anyway
constexpr double kWaitLogSeconds = 15.0;       // while an ask is held before starting: how often the wait is logged

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- capture (the save writer's thread) ----
std::mutex g_cap_mu;
bool g_capturing = false;
std::map<std::string, std::vector<uint8_t>> g_cap;   // path -> bytes written (by offset)
uint64_t g_cap_writes = 0;
std::atomic<bool> g_wrote{false};   // a world file was written since the running save began
std::atomic<uint32_t> g_written{0};
uint32_t g_copied = 0, g_seen_step = 0;   // watch(), game thread
// How long the running save takes, and the longest time between two game frames in it, next to that of the frames before it.
struct Timing {
    double last_s = 0, began_s = 0, copied_s = 0;
    unsigned frames = 0;                             // game frames the copy took
    double longest = 0, usual = 0, usual_new = 0, usual_s = 0;   // usual: the longest of the 5 to 10 s before the save
    uint32_t from = 0, to = 0;                       // the save's steps around its longest frame
};
Timing g_timing;
constexpr double kUsualSeconds = 5.0;
constexpr uint32_t kStepCopied = 2;       // the autosave's step 1 copies the world over many frames and the rest in its last one

void tap(const std::string& key, const std::string& path, int64_t offset, const void* data, uint64_t n) {
    if (key.rfind(kSaveKey, 0) != 0 || path.rfind(kCaptureDir, 0) != 0 || offset < 0) return;
    g_wrote = true;
    std::lock_guard<std::mutex> lk(g_cap_mu);
    if (!g_capturing) {
        NXLOG_I(kTag, "snapshot: %s written outside a capture (%llu bytes at %lld): the game saved on its own", path.c_str(),
                static_cast<unsigned long long>(n), static_cast<long long>(offset));
        return;
    }
    std::vector<uint8_t>& b = g_cap[path];
    const uint64_t end = static_cast<uint64_t>(offset) + n;
    if (end > b.size()) b.resize(static_cast<size_t>(end));
    if (n) std::memcpy(b.data() + offset, data, static_cast<size_t>(n));
    ++g_cap_writes;
    NXLOG_D(kTag, "snapshot: captured %s @%lld +%llu", path.c_str(), static_cast<long long>(offset), static_cast<unsigned long long>(n));
}

// ---- the request (main thread asks, game thread runs) ----
enum class Phase { Idle, Asked, Running };
std::mutex g_mu;
uint64_t g_base = 0;
bool g_wanted = false;              // an ask not yet started
std::string g_why;
uint64_t g_mark = 0;                // the pending ask's mark (g_mu)
bool g_join = false;                // the pending ask is for a joining player too (g_mu)
double g_held_s = 0;                // game thread: since when a talk or a scene keeps the pending ask waiting, 0: none does
uint64_t g_running_mark = 0;        // the mark of the save now running (game thread)
std::atomic<Phase> g_phase{Phase::Idle};   // written on the game thread
double g_ask_s = 0, g_phase_s = 0;  // game thread
int g_tries = 0;
std::string g_gate;                 // game thread: the gate as last logged for this ask, when it was read and how often
double g_sample_s = 0;
int g_samples = 0, g_open_samples = 0, g_gate_lines = 0;
double g_up_since_s = 0;            // game thread: the world came up (0: it is not up)
uint32_t g_next_id = 1;
uint32_t g_gen = 0;                 // game thread: the asks so far (the current one's number)
bool g_baselined = false;           // game thread: regions::baseline_copied taken at kStepCopied for g_gen
bool g_have = false;
Result g_result;
bool g_waited_logged = false;       // also: the wait for the world / autosave started (g_wait_s)
double g_wait_s = 0, g_wait_log_s = 0;

void finish(Result r) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_result = std::move(r);
    g_have = true;
}

void fail(const std::string& why) {
    {
        std::lock_guard<std::mutex> lk(g_cap_mu);
        g_capturing = false;
        g_cap.clear();
    }
    g_phase = Phase::Idle;
    NXLOG_W(kTag, "snapshot: %s (try %d of %d)", why.c_str(), g_tries, kTries);
    if (g_tries < kTries) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_mark = g_wanted ? std::min(g_mark, g_running_mark) : g_running_mark;   // an ask made meanwhile keeps its older claim
        g_wanted = true;   // try again at the next idle frame
        return;
    }
    g_tries = 0;
    Result r;
    r.why = why;
    r.mark = g_running_mark;
    finish(std::move(r));
}

// How much of the area's map this save carries: shows whether ground that players walk over is recorded as seen here.
void log_map(::Ctx* c) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (!L::kMapTable || !root) return;
    const uint32_t area = guest::rd<uint8_t>(guest::rd<uint64_t>(g_base + L::kGameState) + L::kStateStage);
    uint64_t last = 0;
    for (uint32_t layer = 1; layer <= 2; ++layer) {
        const uint64_t table = guest::call(c, g_base + L::kMapTable, root + L::kMapData, area, layer, 0, 0, guest::scratch(c));
        if (table == last || !guest::ok(table + 8, L::kMapCells * L::kMapCellSize)) return;   // most areas have one layer
        last = table;
        uint32_t seen = 0, drawn = 0;
        for (uint32_t i = 0; i < L::kMapCells; ++i) {
            const uint16_t cell = guest::rd<uint16_t>(table + 8 + i * L::kMapCellSize);
            seen += (cell & L::kMapUncovered) != 0;
            drawn += (cell & (L::kMapUncovered - 1)) != 0;
        }
        NXLOG_I(kTag, "map: area %u layer %u in this save: %u of %u cells uncovered, %u drawn", area, layer, seen, L::kMapCells, drawn);
    }
}

// What the autosave's start gate (layout::kAutosaveGate) reads, for the "did not start" line: its answer now, the own player's
// save-block byte, the scene object's state and hold pointer, GM + kStateSaveReady and the world-dirty byte.
std::string gate_state(::Ctx* c, uint64_t gm) {
    const uint64_t scene = guest::rd<uint64_t>(gm + L::kStateSceneObj);
    const bool sc = guest::ok(scene + L::kSceneHold, 8);
    const uint64_t own = players::in_slot(g_base, 0);
    const uint64_t mgr = guest::rd<uint64_t>(g_base + L::kSaveManager), sys = guest::rd<uint64_t>(g_base + L::kSaveSystem);
    const int sys_ready = guest::ok(sys, 8) ? static_cast<int>(guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(sys) + 0x30), sys) & 1) : -1;
    const uint64_t sp = guest::scratch(c);
    auto ask = [&](uint64_t fn) { return static_cast<unsigned>(guest::call(c, g_base + fn, 0, 0, 0, 0, 0, sp) & 1); };
    const uint64_t isl = guest::rd<uint64_t>(guest::rd<uint64_t>(g_base + L::kIslandRoot));
    const uint64_t ps = guest::rd<uint64_t>(g_base + L::kLocalPlayerStates);
    const int pst = guest::ok(ps + L::kLocalPlayerState, 4) ? static_cast<int>(guest::rd<uint32_t>(ps + L::kLocalPlayerState)) : -1;
    // slot 0's queue records holding a scene (the gate refuses while any does): "scene/event" pairs
    char scenes[96] = "none";
    int len = 0;
    for (const event_lane::Queued& q : event_lane::scenes(g_base)) {
        if (len >= static_cast<int>(sizeof scenes) - 16) break;
        len += std::snprintf(scenes + len, sizeof scenes - len, "%s%u/%u", len ? " " : "", q.scene, q.event);
    }
    // the mode stack of slot 0 (*(main + kLocalPlayerStates), 0xa0 bytes per slot): count +0, entries +4.., default +0x90
    char stack[96] = "none";
    if (guest::ok(ps + V300(0xb0, 0xa0), 4)) {
        const uint32_t n = guest::rd<uint32_t>(ps);
        int k = std::snprintf(stack, sizeof stack, "n %u default %u:", n, guest::rd<uint32_t>(ps + V300(0xa0, 0x90)));
        for (uint32_t i = 0; i < n && i < 8 && k > 0 && k < static_cast<int>(sizeof stack) - 8; ++i)
            k += std::snprintf(stack + k, sizeof stack - k, " %u", guest::rd<uint32_t>(ps + 4 + 4 * i));
    }
    // every local player the gate asks about: its mode word, save-block byte and whether what it is busy with holds the save back
    char locals[192] = "none";
    const uint64_t lp = guest::rd<uint64_t>(g_base + L::kPlayerManager);
    const uint64_t count = guest::call(c, g_base + L::kLocalPlayerCount, 0, 0, 0, 0, 0, sp) & 0xff;
    for (uint64_t i = 0, k = 0; guest::ok(lp, L::kLocalPlayerPtr + 16) && i < count && i < 2 && k + 80 < sizeof locals; ++i) {
        const uint64_t p = guest::rd<uint64_t>(lp + L::kLocalPlayerPtr + 8 * i);
        const bool live = guest::ok(p, L::kActorOffEdgeFlags + 1);
        const uint64_t with = live ? guest::rd<uint64_t>(p + L::kPlayerBusyWith) : 0;
        const bool used = guest::ok(with, L::kBusyBits + 1) && (guest::rd<uint8_t>(with + L::kBusyBits) & 2) &&
                          (guest::rd<uint8_t>(p + L::kActorOffEdgeFlags) & 0x80);
        const uint32_t id = used ? guest::rd<uint16_t>(with + L::kBusyKind) : 0xffff;
        const bool holds = used && (guest::call(c, g_base + L::kKindHoldsSave, id, 0, 0, 0, 0, sp) & 0xffffffff) != 0 &&
                           (guest::call(c, g_base + L::kFlagTest, L::kBusySaveFlag, 0, 0, 0, 0, sp) & 1) == 0;
        k += std::snprintf(locals + k, sizeof locals - k, "%s%llu: %s mode %d block %d busy with kind %d%s", k ? "; " : "",
                           static_cast<unsigned long long>(i), live ? "here" : "absent",
                           guest::ok(ps + L::kLocalPlayerState + 4 * i, 4) ? static_cast<int>(guest::rd<uint32_t>(ps + L::kLocalPlayerState + 4 * i)) : -1,
                           live ? guest::rd<uint8_t>(p + L::kPlayerSaveBlock) : -1, used ? static_cast<int>(id) : -1, holds ? " HOLDS THE SAVE" : "");
    }
    char b[800];
    std::snprintf(b, sizeof b,
                  "gate %u (player 0 state %d [mode stack %s], queued scenes (scene/event) %s, busy %u, island phase %d, mask bit 30 %u, bit 28 %u), save system ready %d, "
                  "save manager state %d, "
                  "own player block byte %d, scene state %u hold 0x%llx, save-ready byte %u, world dirty %u, "
                  "local players %llu [%s], the server's pause %s",
                  ask(L::kAutosaveGate), pst, stack, scenes, ask(L::kWorldBusy),
                  guest::ok(isl + L::kIslandPhase, 4) ? static_cast<int>(guest::rd<uint32_t>(isl + L::kIslandPhase)) : -1, ask(L::kMaskBit30),
                  ask(L::kMaskBit28), sys_ready,
                  guest::ok(mgr + L::kSaveManagerState, 4) ? static_cast<int>(guest::rd<uint32_t>(mgr + L::kSaveManagerState)) : -1,
                  own ? guest::rd<uint8_t>(own + L::kPlayerSaveBlock) : -1, sc ? guest::rd<uint32_t>(scene + L::kSceneState) : 0,
                  sc ? static_cast<unsigned long long>(guest::rd<uint64_t>(scene + L::kSceneHold)) : 0,
                  guest::rd<uint8_t>(gm + L::kStateSaveReady), guest::rd<uint8_t>(g_base + L::kWorldDirty),
                  static_cast<unsigned long long>(count), locals, pause::paused() ? "ON" : "off");
    return b;
}

// While the ask waits for the autosave to leave idle: the gate read again every kSampleSeconds, a line for each change of it. The line of a
// failed ask is one moment only; a gate that opened and closed again, or stayed open without a start, shows here.
void sample(::Ctx* c, uint64_t gm, double t) {
    if (t - g_sample_s < kSampleSeconds) return;
    g_sample_s = t;
    std::string now = gate_state(c, gm);
    ++g_samples;
    g_open_samples += now.rfind("gate 1", 0) == 0;
    if (now == g_gate) return;
    g_gate = std::move(now);
    if (++g_gate_lines <= kSampleLines)
        NXLOG_I(kTag, "snapshot: %.2f s after the ask, not started (flags 0x%x): %s%s", t - g_ask_s,
                guest::rd<uint32_t>(gm + L::kStateAutosaveFlags), g_gate.c_str(), g_gate_lines == kSampleLines ? "; later changes are not logged" : "");
}

// The capture is complete: pack it on a worker thread.
void done(uint64_t tick) {
    std::map<std::string, std::vector<uint8_t>> files;
    uint64_t writes = 0;
    {
        std::lock_guard<std::mutex> lk(g_cap_mu);
        g_capturing = false;
        files.swap(g_cap);
        writes = g_cap_writes;
        g_cap_writes = 0;
    }
    const double took = now_s() - g_ask_s;
    g_phase = Phase::Idle;
    if (files.empty()) {   // a try like a start that never came (P7 run s12: an arrival scene's start raced the save's step 1)
        char why[160];
        std::snprintf(why, sizeof why, "the autosave ran but wrote no world file (%.2f s after the ask, %llu writes)", took,
                      static_cast<unsigned long long>(writes));
        fail(why);
        return;
    }
    g_tries = 0;
    proto::Snapshot s;
    s.id = g_next_id++;
    s.tick = static_cast<uint32_t>(tick);
    for (auto& [path, bytes] : files) s.files.push_back({path, std::move(bytes)});
    // H8/#1270: embed memory-only Dream Island state in snapshots taken on Dream Island so late joiners and Go followers restore it cleanly.
    if (g_base && dream::active(g_base)) {
        dream::State ds;
        if (dream::read_memory(g_base, &ds)) {
            s.files.push_back({dream::kSidecarPath, dream::encode_sidecar(ds)});
            NXLOG_I(kTag, "snapshot %u: embedded %s (%s)", s.id, dream::kSidecarPath, dream::describe(ds).c_str());
        }
    }
    NXLOG_I(kTag, "snapshot %u: the autosave is back at idle %.2f s after the ask; %zu files from %llu writes; packing", s.id, took, s.files.size(),
            static_cast<unsigned long long>(writes));
    std::thread([s = std::move(s), took, gen = g_gen, mark = g_running_mark]() mutable {
        Result r;
        r.ok = true;
        r.id = s.id;
        r.gen = gen;
        r.mark = mark;
        r.save_s = took;
        for (const proto::SnapshotFile& f : s.files) r.files.emplace_back(f.path, f.bytes.size());
        r.body = std::make_shared<const std::vector<uint8_t>>(proto::encode(s, &r.sizes));
        for (const auto& [p, n] : r.files) NXLOG_I(kTag, "snapshot %u: %s %zu bytes (as written)", r.id, p.c_str(), n);
        NXLOG_I(kTag, "snapshot %u: %zu bytes of files packed to %zu (%.1f%%) in %.1f ms", r.id, r.sizes.raw, r.sizes.packed,
                r.sizes.raw ? 100.0 * static_cast<double>(r.sizes.packed) / static_cast<double>(r.sizes.raw) : 0.0, r.sizes.ms);
        finish(std::move(r));
    }).detach();
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    fsapi::set_save_write_tap(&tap);
}

void stop() {
    fsapi::set_save_write_tap(nullptr);
    std::lock_guard<std::mutex> lk(g_cap_mu);
    g_capturing = false;
    g_cap.clear();
}

void ask(const std::string& why, uint64_t mark, bool join) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_join = join || (g_wanted && g_join);
    if (g_wanted) {
        g_why += ", " + why;
        g_mark = std::min(g_mark, mark);
        return;
    }
    g_wanted = true;
    g_why = why;
    g_mark = mark;
    g_waited_logged = false;
    NXLOG_I(kTag, "snapshot: world save asked (%s)", why.c_str());
}

bool busy() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_wanted || g_phase != Phase::Idle;
}

Held held() {
    if (g_held_s == 0) return {};
    std::lock_guard<std::mutex> lk(g_mu);
    return {now_s() - g_held_s, g_join};
}

bool copying() {
    const double t = now_s();
    if (g_seen_step != 0) return g_seen_step < kStepCopied && t - g_timing.began_s < kCopySeconds;
    return g_phase == Phase::Asked && t - g_ask_s < kAboutToSeconds;
}

bool take(Result* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_have) return false;
    *out = std::move(g_result);
    g_have = false;
    return true;
}

static void time_frame(uint32_t before, uint32_t step) {
    Timing& m = g_timing;
    const double t = now_s(), frame = m.last_s > 0 ? t - m.last_s : 0;
    m.last_s = t;
    if (before == 0 && step == 0) {
        m.usual_new = std::max(m.usual_new, frame);
        if (t - m.usual_s < kUsualSeconds) return;
        m.usual = std::exchange(m.usual_new, 0);
        m.usual_s = t;
        return;
    }
    if (before == 0) {
        m.began_s = m.copied_s = t;
        m.frames = 0;
        m.longest = 0;
    }
    if (before < kStepCopied) ++m.frames;
    if (before < kStepCopied && step >= kStepCopied) m.copied_s = t;
    if (frame > m.longest) m.longest = frame, m.from = before, m.to = step;
    if (step != 0) return;
    if (before < kStepCopied) return;   // given up by the game before it had its copy
    NXLOG_I(kTag, "save timing: %.2f s in all: the copy %.2f s over %u frames, the files %.2f s; longest server frame %.0f ms (save step %u to %u), "
                  "before the save %.0f ms", t - m.began_s, m.copied_s - m.began_s, m.frames, t - m.copied_s, m.longest * 1000, m.from, m.to,
            std::max(m.usual, m.usual_new) * 1000);
    m.usual = m.usual_new = 0;
    m.usual_s = t;
}

uint32_t watch() {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    if (!guest::ok(gm, L::kStateAutosaveFlags + 4)) return 0;
    const uint32_t step = guest::rd<uint32_t>(gm + L::kStateAutosave), before = std::exchange(g_seen_step, step);
    time_frame(before, step);
    if (step == 0) {
        if (!g_wrote.exchange(false)) return 0;
        if (before == 0) ++g_copied;   // a save without the autosave (an area travel's), with everyone held: it is of this moment
        g_written = g_copied;
        return before == 0 ? g_copied : 0;
    }
    if (before == 0) g_wrote = false;
    return before < kStepCopied && step >= kStepCopied ? ++g_copied : 0;
}

uint32_t written() { return g_written; }

void game_frame(::Ctx* c, uint64_t tick) {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    if (!guest::ok(gm, L::kStateAutosaveFlags + 4)) return;
    const uint32_t step = guest::rd<uint32_t>(gm + L::kStateAutosave);
    const double t = now_s();
    if (!players::world_up(g_base)) g_up_since_s = 0;
    else if (g_up_since_s == 0) g_up_since_s = t;
    if (g_phase == Phase::Asked) {
        if (step != 0) {
            g_phase = Phase::Running;
            g_phase_s = t;
            NXLOG_I(kTag, "snapshot: the autosave started (step %u) %.2f s after the ask", step, t - g_ask_s);
            if (!g_baselined && step >= kStepCopied) {
                regions::baseline_copied(g_gen);
                g_baselined = true;
            }
        } else if (t - g_phase_s > kStartSeconds) {
            fail("the autosave did not start within " + std::to_string(static_cast<int>(kStartSeconds)) + " s of the ask (flags " +
                 std::to_string(guest::rd<uint32_t>(gm + L::kStateAutosaveFlags)) + "; the gate was open in " + std::to_string(g_open_samples) +
                 " of " + std::to_string(g_samples) + " looks; the world is up for " +
                 std::to_string(g_up_since_s > 0 ? static_cast<int>(t - g_up_since_s) : 0) + " s; " + gate_state(c, gm) + ")");
        } else {
            sample(c, gm, t);
        }
        return;
    }
    if (g_phase == Phase::Running) {
        if (!g_baselined && step >= kStepCopied) {
            regions::baseline_copied(g_gen);
            g_baselined = true;
        }
        if (step == 0) done(tick);
        else if (t - g_phase_s > kRunSeconds) fail("the autosave did not finish within " + std::to_string(static_cast<int>(kRunSeconds)) + " s (step " + std::to_string(step) + ")");
        return;
    }
    std::string why;
    bool waiting = false, log_progress = false, join_wait = false, enabled_wait = false, backup_wait = false, holds_wait = false, photo_wait = false;
    double waited_s = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_wanted) {
            g_held_s = 0;
            return;
        }
        const bool photo = talk_photo::held();
        const bool holds = photo || (scene_limits::holds_save() && !(talks::at_rest() && event_lane::scenes(g_base).empty()));
        const bool anyway = (scene_limits::is_stopping() || scene_limits::stuck() || photo) && g_waited_logged && t - g_wait_s >= kTalkWaitSeconds;
        g_held_s = !holds ? 0 : g_held_s == 0 ? t : g_held_s;
        // The autosave ignores the ask while it is switched off (flags bit 0): the first seconds after a stage comes up (run P2b s2: off
        // 8 s after stage up, on 10 s later). Wait for it, at most kFlagsWaitSeconds, then ask anyway (the retries cover the rest).
        const bool enabled = (guest::rd<uint32_t>(gm + L::kStateAutosaveFlags) & 1) != 0;
        const bool backup = Backups::any_copying();
        if (!g_waited_logged) g_wait_s = g_wait_log_s = t;
        if (!players::world_up(g_base) || step != 0 || backup || (!enabled && t - g_wait_s < kFlagsWaitSeconds) ||
            (holds && !anyway) || pause::catching_up() || travel::building_island()) {   // no copy of a half-made island
            waiting = true;
            if (!g_waited_logged) {
                g_waited_logged = true;
                g_wait_log_s = t;
                NXLOG_I(kTag, "snapshot: waiting for the world (%s), an idle autosave (step %u), the autosave switched on (%s) and a free talk line (%s) before saving%s%s",
                        players::world_up(g_base) ? "up" : "not up yet", step, enabled ? "on" : "off",
                        holds ? (photo ? "a photo is held for contest judging" : "a talk or a scene runs") : "free",
                        pause::catching_up() ? "; the world takes over the time it was empty first" : "",
                        travel::building_island() ? "; the Dream Island is made first" : "");
            } else if (t - g_wait_log_s >= kWaitLogSeconds) {
                g_wait_log_s = t;
                log_progress = true;
                join_wait = g_join;
                enabled_wait = enabled;
                backup_wait = backup;
                holds_wait = holds;
                photo_wait = photo;
                waited_s = t - g_wait_s;
            }
        }
        if (!waiting) {
            if (photo || scene_limits::holds_save())
                NXLOG_I(kTag, "snapshot: the save is made %s",
                        anyway ? (photo ? "although a photo is held for contest judging" : "although a talk or a scene runs")
                               : "while a talk waits for its reader");
            if (g_waited_logged) NXLOG_I(kTag, "snapshot: waited %.2f s for the world and the autosave (autosave %s)", t - g_wait_s, enabled ? "on" : "still off: asked anyway");
            g_waited_logged = false;   // a retry waits (and logs) afresh
            g_wanted = false;
            g_held_s = 0;
            g_running_mark = g_mark;
            why = g_why;
        }
    }
    if (waiting) {
        if (log_progress)
            NXLOG_I(kTag, "snapshot: still waiting %.0f s (join=%d, world=%s, step=%u, autosave=%s, backup=%d, talk=%s, catchup=%d, island=%d; %s)",
                    waited_s, join_wait ? 1 : 0, players::world_up(g_base) ? "up" : "down", step,
                    enabled_wait ? "on" : "off", backup_wait ? 1 : 0,
                    holds_wait ? (photo_wait ? "photo" : "scene") : "free",
                    pause::catching_up() ? 1 : 0, travel::building_island() ? 1 : 0,
                    gate_state(c, gm).c_str());
        return;
    }
    const uint32_t flags = guest::rd<uint32_t>(gm + L::kStateAutosaveFlags);
    ++g_tries;
    {
        std::lock_guard<std::mutex> lk(g_cap_mu);
        g_cap.clear();
        g_cap_writes = 0;
        g_capturing = true;
    }
    log_map(c);
    regions::baseline(++g_gen);   // P6a: what a joiner of this save catches up from (plus copy baseline at kStepCopied)
    g_baselined = false;
    guest::wr<uint8_t>(g_base + L::kWorldDirty, 1);   // the autosave's step 1 stops when the world did not change
    guest::call(c, g_base + L::kAutosaveNow, gm + L::kStateAutosaveObj, 1, 0, 0, 0, guest::scratch(c));
    g_phase = Phase::Asked;
    g_ask_s = g_phase_s = g_sample_s = t;
    g_samples = g_open_samples = g_gate_lines = 0;
    g_gate = gate_state(c, gm);
    NXLOG_I(kTag, "snapshot: autosave asked now for %s (flags 0x%x%s, tick %llu; the world is up for %.0f s; %s)", why.c_str(), flags,
            (flags & 1) ? "" : ": the autosave is OFF, it may not start", static_cast<unsigned long long>(tick),
            g_up_since_s > 0 ? t - g_up_since_s : 0.0, g_gate.c_str());
}

}  // namespace nxrt::games::pkp::world::server::snapshot
