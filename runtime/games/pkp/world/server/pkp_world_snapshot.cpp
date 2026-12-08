// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the join snapshot and the world save (pkp_world_snapshot.h).
#include "world/server/pkp_world_snapshot.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "world/server/pkp_world_backups.h"
#include "world/server/pkp_world_regions.h"
#include "world/shared/pkp_world_players.h"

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
constexpr double kFlagsWaitSeconds = 30.0;     // the longest wait for the autosave to be switched on before asking anyway

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- capture (the save writer's thread) ----
std::mutex g_cap_mu;
bool g_capturing = false;
std::map<std::string, std::vector<uint8_t>> g_cap;   // path -> bytes written (by offset)
uint64_t g_cap_writes = 0;

void tap(const std::string& key, const std::string& path, int64_t offset, const void* data, uint64_t n) {
    if (key.rfind(kSaveKey, 0) != 0 || path.rfind(kCaptureDir, 0) != 0 || offset < 0) return;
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
std::atomic<Phase> g_phase{Phase::Idle};   // written on the game thread
double g_ask_s = 0, g_phase_s = 0;  // game thread
int g_tries = 0;
uint32_t g_next_id = 1;
uint32_t g_gen = 0;                 // game thread: the asks so far (the current one's number)
bool g_have = false;
Result g_result;
bool g_waited_logged = false;       // also: the wait for the world / autosave started (g_wait_s)
double g_wait_s = 0;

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
        g_wanted = true;   // try again at the next idle frame
        return;
    }
    g_tries = 0;
    Result r;
    r.why = why;
    finish(std::move(r));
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
    g_tries = 0;
    if (files.empty()) {
        Result r;
        r.why = "the autosave ran but wrote no world file";
        NXLOG_W(kTag, "snapshot: %s (%.2f s)", r.why.c_str(), took);
        finish(std::move(r));
        return;
    }
    proto::Snapshot s;
    s.id = g_next_id++;
    s.tick = static_cast<uint32_t>(tick);
    for (auto& [path, bytes] : files) s.files.push_back({path, std::move(bytes)});
    NXLOG_I(kTag, "snapshot %u: the autosave is back at idle %.2f s after the ask; %zu files from %llu writes; packing", s.id, took, s.files.size(),
            static_cast<unsigned long long>(writes));
    std::thread([s = std::move(s), took, gen = g_gen]() mutable {
        Result r;
        r.ok = true;
        r.id = s.id;
        r.gen = gen;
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

void ask(const std::string& why) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_wanted) {
        g_why += ", " + why;
        return;
    }
    g_wanted = true;
    g_why = why;
    g_waited_logged = false;
    NXLOG_I(kTag, "snapshot: world save asked (%s)", why.c_str());
}

bool busy() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_wanted || g_phase != Phase::Idle;
}

bool take(Result* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_have) return false;
    *out = std::move(g_result);
    g_have = false;
    return true;
}

void game_frame(::Ctx* c, uint64_t tick) {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    if (!guest::ok(gm, L::kStateAutosaveFlags + 4)) return;
    const uint32_t step = guest::rd<uint32_t>(gm + L::kStateAutosave);
    const double t = now_s();
    if (g_phase == Phase::Asked) {
        if (step != 0) {
            g_phase = Phase::Running;
            g_phase_s = t;
            NXLOG_I(kTag, "snapshot: the autosave started (step %u) %.2f s after the ask", step, t - g_ask_s);
        } else if (t - g_phase_s > kStartSeconds) {
            fail("the autosave did not start within " + std::to_string(static_cast<int>(kStartSeconds)) + " s of the ask (flags " +
                 std::to_string(guest::rd<uint32_t>(gm + L::kStateAutosaveFlags)) + ")");
        }
        return;
    }
    if (g_phase == Phase::Running) {
        if (step == 0) done(tick);
        else if (t - g_phase_s > kRunSeconds) fail("the autosave did not finish within " + std::to_string(static_cast<int>(kRunSeconds)) + " s (step " + std::to_string(step) + ")");
        return;
    }
    std::string why;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_wanted) return;
        // The autosave ignores the ask while it is switched off (flags bit 0): the first seconds after a stage comes up (run P2b s2: off
        // 8 s after stage up, on 10 s later). Wait for it, at most kFlagsWaitSeconds, then ask anyway (the retries cover the rest).
        const bool enabled = (guest::rd<uint32_t>(gm + L::kStateAutosaveFlags) & 1) != 0;
        if (!g_waited_logged) g_wait_s = t;
        if (!players::world_up(g_base) || step != 0 || Backups::any_copying() || (!enabled && t - g_wait_s < kFlagsWaitSeconds)) {
            if (!g_waited_logged) {
                g_waited_logged = true;
                NXLOG_I(kTag, "snapshot: waiting for the world (%s), an idle autosave (step %u) and the autosave switched on (%s) before saving",
                        players::world_up(g_base) ? "up" : "not up yet", step, enabled ? "on" : "off");
            }
            return;
        }
        if (g_waited_logged) NXLOG_I(kTag, "snapshot: waited %.2f s for the world and the autosave (autosave %s)", t - g_wait_s, enabled ? "on" : "still off: asked anyway");
        g_waited_logged = false;   // a retry waits (and logs) afresh
        g_wanted = false;
        why = g_why;
    }
    const uint32_t flags = guest::rd<uint32_t>(gm + L::kStateAutosaveFlags);
    ++g_tries;
    {
        std::lock_guard<std::mutex> lk(g_cap_mu);
        g_cap.clear();
        g_cap_writes = 0;
        g_capturing = true;
    }
    regions::baseline(++g_gen);   // P6a: what a joiner of this save catches up from
    guest::wr<uint8_t>(g_base + L::kWorldDirty, 1);   // the autosave's step 1 stops when the world did not change
    guest::call(c, g_base + L::kAutosaveNow, gm + L::kStateAutosaveObj, 1, 0, 0, 0, guest::scratch(c));
    g_phase = Phase::Asked;
    g_ask_s = g_phase_s = t;
    NXLOG_I(kTag, "snapshot: autosave asked now for %s (flags 0x%x%s, tick %llu)", why.c_str(), flags,
            (flags & 1) ? "" : ": the autosave is OFF, it may not start", static_cast<unsigned long long>(tick));
}

}  // namespace nxrt::games::pkp::world::server::snapshot
