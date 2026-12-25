// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the player's photo album (pkp_terminal_album.h).
#include "world/terminal/pkp_terminal_album.h"

#include <atomic>
#include <chrono>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::album {
namespace {

namespace L = layout;
using proto::kTag;

constexpr double kCheckSeconds = 1.0;    // between two looks at the album
constexpr double kRetrySeconds = 10.0;   // after a write that failed
constexpr double kLeaveSeconds = 15.0;   // the longest the way out waits for the write

struct SaveReq {   // as the game's own request that saves from live data (kSaveRequest)
    uint32_t type = 5;
    uint8_t stage = 0, home = 0, online = 0, pad = 0;
    uint32_t kind = 2;
};
static_assert(sizeof(SaveReq) == 12);

// Game thread.
uint64_t g_base = 0;
bool g_known = false;     // g_on_disk is set
uint64_t g_on_disk = 0;   // hash of the album as the file holds it
uint64_t g_asked = 0;     // hash of the album when the write was asked for
double g_asked_s = 0, g_next_s = 0;
uint32_t g_refused = 0;   // requests the manager did not take since the last one it took
// All threads: a write was asked for and is not over. The save's own worker packs meanwhile (may_write).
std::atomic<bool> g_writing{false};
// Both threads.
std::atomic<bool> g_leaving{false};
std::atomic<bool> g_settled{false};   // while leaving: nothing is left to write
// Main thread.
double g_leave_s = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool idle(::Ctx* c, uint64_t manager) {
    return guest::call(c, g_base + L::kSaveIdle, manager, 0, 0, 0, 0, guest::scratch(c)) & 1;
}

void ask(::Ctx* c, uint64_t manager, uint64_t root, uint64_t hash, double t) {
    const uint64_t sp = guest::scratch(c), at = sp + 0x10;
    SaveReq req;
    req.home = guest::rd<uint8_t>(root + L::kSaveReqHome);
    guest::wr(at, req);
    g_writing.store(true, std::memory_order_release);   // before the request: the worker may start at once
    if (!(guest::call(c, g_base + L::kSaveRequest, manager, at, L::kSaveModeAlbum, 0, 0, sp) & 1)) {
        g_writing.store(false, std::memory_order_release);
        if (++g_refused == 1 || g_refused % 30 == 0)
            NXLOG_W(kTag, "photo album: the game's save manager did not take the request (%u times, its state %u), asking again", g_refused,
                    guest::rd<uint32_t>(manager + L::kSaveManagerState));
        return;
    }
    g_refused = 0;
    g_asked = hash;
    g_asked_s = t;
    NXLOG_I(kTag, "photo album: changed (%016llx, on disk %016llx), the game writes it to this PC", static_cast<unsigned long long>(hash),
            static_cast<unsigned long long>(g_on_disk));
}

// The write asked for is over: true when it reached the disk.
bool finish(uint64_t manager, double t) {
    g_writing.store(false, std::memory_order_release);
    const uint64_t job = guest::deref(manager + L::kSaveMgrJob);
    uint32_t result = 0;
    if (job) guest::read(job + L::kSaveJobResult, result);
    if (job && !result) {
        g_on_disk = g_asked;
        NXLOG_I(kTag, "photo album: written in %.2f s", t - g_asked_s);
        return true;
    }
    NXLOG_W(kTag, "photo album: NOT written (job %s, result %u, after %.2f s), next try in %.0f s", job ? "there" : "missing", result, t - g_asked_s,
            kRetrySeconds);
    g_next_s = t + kRetrySeconds;
    return false;
}

}  // namespace

void start(uint64_t base) {
    g_base = L::kPhotoAlbumKept ? base : 0;
    g_known = false;
    g_writing.store(false, std::memory_order_release);
    g_refused = 0;
    g_next_s = g_leave_s = 0;
    g_leaving.store(false, std::memory_order_release);
    g_settled.store(!g_base, std::memory_order_release);
}

void stop() { g_base = 0; }

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    const bool leaving = g_leaving.load(std::memory_order_acquire);
    const double t = now_s();
    if (!leaving && (!stage_up || t < g_next_s)) return;
    if (leaving && g_settled.load(std::memory_order_acquire)) return;
    g_next_s = t + kCheckSeconds;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), manager = guest::deref(g_base + L::kSaveManager);
    if (!manager || !guest::ok(root + L::kPhotoAlbum, L::kPhotoAlbumKept)) return;
    if (g_writing.load(std::memory_order_acquire)) {
        if (!idle(c, manager)) return;
        if (!finish(manager, t)) {
            if (leaving) g_settled.store(true, std::memory_order_release);
            return;
        }
    }
    const uint64_t hash = proto::fnv1a_step(proto::kFnvOffset, reinterpret_cast<const void*>(root + L::kPhotoAlbum), L::kPhotoAlbumKept);
    if (!g_known) {   // the album as the game loaded it from the file
        g_known = true;
        g_on_disk = hash;
        NXLOG_I(kTag, "photo album: loaded (%016llx)", static_cast<unsigned long long>(hash));
    }
    if (hash != g_on_disk)
        ask(c, manager, root, hash, t);
    else if (leaving)
        g_settled.store(true, std::memory_order_release);
}

bool may_leave() {
    const double t = now_s();
    if (!g_leaving.exchange(true, std::memory_order_acq_rel)) g_leave_s = t;
    if (g_settled.load(std::memory_order_acquire)) {
        NXLOG_I(kTag, "photo album: nothing left to write, leaving after %.2f s", t - g_leave_s);
        return true;
    }
    if (t - g_leave_s < kLeaveSeconds) return false;
    NXLOG_W(kTag, "photo album: leaving without waiting any longer for its write to this PC (%.0f s): the last photos may be missing", t - g_leave_s);
    return true;
}

bool may_write(uint64_t save_off) {
    if (!L::kSavePackVisits || !g_writing.load(std::memory_order_acquire)) return false;
    return (save_off >= L::kSavePackVisits && save_off < L::kSavePackVisits + L::kSavePackVisitsSize) ||
           (save_off >= L::kSavePackRocket && save_off < L::kSavePackRocket + L::kSavePackRocketSize);
}

}  // namespace nxrt::games::pkp::world::terminal::album
