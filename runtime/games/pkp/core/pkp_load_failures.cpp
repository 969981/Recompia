// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: a line in the log when the game fails to create a resource (3.0.0).
//
// The game's resource manager sets the top bit of its state word when a resource cannot be created. From then on its loader threads
// skip every waiting resource, so whatever waits for one waits for good: a loading screen that stays black, a scene that never starts
// (#1371). The game has a message for each of these places, but its log is compiled out, so nothing said which resource it was or why.
// These mid hooks sit on the three failure paths only: nothing runs while loading works. They write nothing to the game, and the name
// comes from the lookup the game itself makes at that very place. The graphics pools' fill goes with the first failure, since a full
// pool is the known way to get here (#1305); the state word is a section of the freeze dump, for a hang before the first frames.
#include "core/pkp_load_failures.h"
#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>

#include "nxrt/diag.h"
#include "nxrt/log.h"
#include "nxrt/nvn_backend.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "pkp";

// main offsets of 3.0.0 (install() leaves the feature out of any other build)
constexpr uint64_t kCreateFailed = 0x213c594;    // mid: the factory returned null; x0 = the resource's record, x1 = the manager
constexpr uint64_t kLoadFailedA = 0x21363e0;     // mid: a file's resource failed; w1 = the file's id, x25 = the manager
constexpr uint64_t kLoadFailedB = 0x2136940;     // mid: the same in the other loader path; w1 = the file's id, x20 = the manager + kQueues
constexpr uint64_t kResourceName = 0x213c7e0;    // (record, manager) -> a pointer to the resource's file header, or null
constexpr uint64_t kManager = 0x3732800;         // the manager's pointer

constexpr uint64_t kQueues = 0x208, kState = 0x2c0;
constexpr uint64_t kRequests = 0x2d4;            // u32[3], bits the loader scan passes on at its end: raised, passed on, refused
constexpr uint32_t kStopped = 0x80000000u;       // kState: a resource could not be created
constexpr uint64_t kRecordType = 8;
constexpr uint64_t kHeaderHasName = 0x10, kHeaderNameAt = 0x14;   // u32 each; the name is at header + [kHeaderNameAt]

constexpr uint32_t kMaxLines = 32;
constexpr double kPoolFullPercent = 95.0;   // what did not fit is not placed, so a full pool ends a little below 100

std::atomic<uint64_t> g_base{0};
std::atomic<uint32_t> g_failures{0};
std::atomic<bool> g_pool_full{false};   // at the first failure

uint32_t state_of(uint64_t manager) {
    uint32_t v = 0;
    guest::read(manager + kState, v);
    return v;
}

std::string name_of(::Ctx* c, uint64_t record, uint64_t manager) {
    const uint64_t header = guest::deref(guest::call_n<2>(c, g_base.load(std::memory_order_relaxed) + kResourceName, {record, manager}));
    uint32_t has_name = 0, at = 0;
    if (!header || !guest::read(header + kHeaderHasName, has_name) || !has_name || !guest::read(header + kHeaderNameAt, at)) return "unknown";
    std::string name;
    for (char ch = 0; name.size() < 200 && guest::read(header + at + name.size(), ch) && ch >= 0x20 && ch < 0x7f;) name += ch;
    return name.empty() ? "unknown" : name;
}

// Whether this failure gets a line. The first one also says what it means and how full the graphics pools are.
bool count_failure() {
    const uint32_t n = g_failures.fetch_add(1, std::memory_order_relaxed);
    if (n == 0) {
        NXLOG_W(kTag, "resource loading: the game could not create a resource (next lines) and loads nothing more after that");
        const double fullest = nvn::pool_fullest_percent();
        g_pool_full.store(fullest >= kPoolFullPercent, std::memory_order_relaxed);
        NXLOG_W(kTag, "resource loading: the fullest graphics pool is at %.1f%% (%s)", fullest, fullest >= kPoolFullPercent ? "full: taken as the reason" : "not the reason");
        const std::string pools = nvn::pool_fill();
        for (size_t at = 0; at < pools.size();) {
            const size_t end = pools.find('\n', at), stop = end == std::string::npos ? pools.size() : end;
            NXLOG_W(kTag, "resource loading: %.*s", static_cast<int>(stop - at), pools.c_str() + at);
            at = stop + 1;
        }
    }
    return n < kMaxLines;
}

int hook_create_failed(::Ctx* c, uint64_t, void*) {
    if (!count_failure()) return 0;
    const uint64_t record = c->x[0], manager = c->x[1];
    uint32_t type = 0, flags = 0;
    guest::read(record, flags);
    guest::read(record + kRecordType, type);
    NXLOG_W(kTag, "resource loading: failed to create \"%s\" (type 0x%08x, record flags 0x%08x, manager state before it 0x%08x)",
            name_of(c, record, manager).c_str(), type, flags, state_of(manager));
    return 0;
}

int load_failed(::Ctx* c, uint64_t manager) {
    if (count_failure())
        NXLOG_W(kTag, "resource loading: file %u failed (manager state 0x%08x)", static_cast<uint32_t>(c->x[1]), state_of(manager));
    return 0;
}
int hook_load_failed_a(::Ctx* c, uint64_t, void*) { return load_failed(c, c->x[25]); }
int hook_load_failed_b(::Ctx* c, uint64_t, void*) { return load_failed(c, c->x[20] - kQueues); }

std::string report() {
    const uint64_t base = g_base.load(std::memory_order_relaxed);
    const uint64_t manager = base ? guest::deref(base + kManager) : 0;
    uint32_t state = 0, req[3] = {};
    char b[240];
    if (!manager || !guest::read(manager + kState, state)) return "resource loading: no manager yet\n";
    guest::read(manager + kRequests, req);
    std::snprintf(b, sizeof b, "resource loading: manager state 0x%08x (%s), requests %08x %08x %08x, %u failures seen\n", state,
                  state & kStopped ? "stopped: a resource could not be created" : "not stopped", req[0], req[1], req[2],
                  g_failures.load(std::memory_order_relaxed));
    return b;
}

void install(const FeatureInstall& in) {
    if constexpr (kGameBuild != 300) return;
    g_base = in.base;
    in.hooks.add_mid(in.base + kCreateFailed, &hook_create_failed);
    in.hooks.add_mid(in.base + kLoadFailedA, &hook_load_failed_a);
    in.hooks.add_mid(in.base + kLoadFailedB, &hook_load_failed_b);
    static std::once_flag once;
    std::call_once(once, [] { diag_add_report(&report); });
}

void remove() {
    g_failures = 0;
    g_pool_full = false;
}   // g_base stays: a loader thread may still be inside a hook

}  // namespace

bool loading_stopped(uint64_t base) {
    if constexpr (kGameBuild != 300) return false;
    const uint64_t manager = base ? guest::deref(base + kManager) : 0;
    return manager && (state_of(manager) & kStopped) != 0;
}

bool loading_stopped_pool_full() { return g_pool_full.load(std::memory_order_relaxed); }

const Feature kLoadFailuresFeature = {.name = "load_failures", .install = &install, .remove = &remove};

}  // namespace nxrt::games::pkp
