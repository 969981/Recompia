// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: waits of the own player without a limit of the game's own (pkp_terminal_own_waits.h).
#include "world/terminal/pkp_terminal_own_waits.h"

#include <algorithm>
#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_load_failures.h"
#include "core/pkp_room_wait.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/client/pkp_world_own_player.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::terminal::own_waits {
namespace {

namespace L = layout;
using proto::kTag;

constexpr double kFirstLogSeconds = 5.0;

struct Recovery {
    double since_s = 0;   // 0: none is running
    int state = -1;
    bool logged = false, ended = false;
};

struct Room {
    int step = -1;
    double since_s = 0, next_log_s = 0;   // since_s: the real time, for the log only
    double frame_s = 0, waited = 0;       // the last frame's time; the game time spent in the step
    bool ended = false;
};

double g_lock_s = 0;      // since when the reply lock is set, 0: it is not
double g_rest_s = 0;      // since when the place rested at is gone, 0: it is there, or no rest
Recovery g_recovery;
Room g_room;
std::mutex g_mu;
std::string g_end;        // g_mu

void check_lock(::Ctx* c, uint64_t base, uint64_t own, double t) {
    const uint64_t at = own + L::kPlayerLocks + L::kReplyLock / 8;
    if (!guest::ok(at, 1) || !(guest::rd<uint8_t>(at) >> (L::kReplyLock % 8) & 1)) {
        g_lock_s = 0;
        return;
    }
    if (!g_lock_s) g_lock_s = t;
    if (t - g_lock_s < kLockSeconds) return;
    guest::call_n<6>(c, base + L::kPlayerInputLockCall, {own, 0, L::kReplyLock, 1, L::kReplyRefusedText, 0}, guest::scratch(c, 0x200));
    NXLOG_W(kTag, "own waits: the player's input was locked for %.1f s for an answer of the server that never came: unlocked with the game's own refusal",
            t - g_lock_s);
    g_lock_s = 0;
}

void check_rest(::Ctx* c, uint64_t base, uint64_t own, double t) {
    const uint64_t mode_at = own + L::kPlayerPickupStateOff, cell = own + L::kRestCell;
    const uint8_t mode = guest::ok(mode_at, 1) ? guest::rd<uint8_t>(mode_at) : 0;
    const uint64_t objects = guest::deref(guest::deref(base + L::kGotObjectMgr));
    if ((mode != L::kRestSpotMode && mode != L::kBedMode) || !objects || !guest::ok(cell, 6)) {
        g_rest_s = 0;
        return;
    }
    const uint16_t x = guest::rd<uint16_t>(cell), y = guest::rd<uint16_t>(cell + 4), z = guest::rd<uint16_t>(cell + 2);
    const uint64_t sp = guest::scratch(c, 0x200), key = sp + 0x100;
    guest::wr<uint16_t>(key, x);
    guest::wr<uint16_t>(key + 2, y);
    guest::wr<uint16_t>(key + 4, z);
    if (guest::call(c, base + (mode == L::kBedMode ? L::kBedAt : L::kRestSpotAt), objects, key, 0, 0, 0, sp)) {
        g_rest_s = 0;
        return;
    }
    if (!g_rest_s) {
        g_rest_s = t;
        NXLOG_I(kTag, "own waits: the player rests (mode %u) at (%u,%u,%u), where this game has no place to rest any more", unsigned(mode),
                unsigned(x), unsigned(y), unsigned(z));
    }
    if (t - g_rest_s < kRestSeconds) return;
    const auto locked = [own] { return unsigned(guest::rd<uint8_t>(own + L::kInputLockBytes) >> L::kRestLock & 1); };
    const unsigned before = locked();
    client::own_player::end_rest(c, base, own, mode);
    NXLOG_W(kTag, "own waits: the place rested at (%u,%u,%u) did not come back in %.1f s: the rest is ended as the game's give-back does "
                  "(mode %u, now %u, asked for %u; its input lock %u, now %u)", unsigned(x), unsigned(y), unsigned(z), t - g_rest_s, unsigned(mode),
            unsigned(guest::rd<uint8_t>(mode_at)), unsigned(guest::rd<uint8_t>(own + L::kPendingPickupMode)), before, locked());
    g_rest_s = 0;   // still in the mode: asked again after another kRestSeconds
}

void check_recovery(uint64_t base, double t) {
    Recovery& r = g_recovery;
    const uint64_t gm = guest::deref(guest::deref(base + L::kGameManagerGot));
    if (!gm || !client::own_player::hazard_active()) {
        if (r.since_s) NXLOG_I(kTag, "own waits: recovery from water or a fall over after %.1f s", t - r.since_s);
        r = {};
        return;
    }
    const uint64_t at = gm + L::kGmHazardRespawnOff;
    const int state = guest::rd<uint8_t>(at + L::kHazardStateOff);
    if (!r.since_s) r.since_s = t;
    const double waited = t - r.since_s;
    const bool slow = waited >= kFirstLogSeconds && !r.logged;
    if (state != r.state || slow) {
        const uint64_t states = guest::deref(base + L::kLocalPlayerStates);
        NXLOG_I(kTag, "own waits: recovery from %s: step %d after %.1f s (input mode %d, waits for the ground to load %u)",
                guest::rd<uint8_t>(at + L::kHazardReasonOff) == L::kHazardReasonFall ? "a fall" : "water", state, waited,
                states ? guest::rd<int32_t>(states + L::kLocalPlayerState) : -1, unsigned(guest::rd<uint8_t>(at + L::kHazardGroundWaitOff)));
        r.state = state;
        r.logged = r.logged || slow;
    }
    if (waited < kRecoverySeconds || r.ended) return;
    r.ended = true;
    NXLOG_W(kTag, "own waits: recovery from water or a fall stuck in step %d for %.0f s: the session ends", state, waited);
    std::lock_guard<std::mutex> lk(g_mu);
    g_end = "the game did not put the player back on land";
}

void check_room(uint64_t base, double t) {
    Room& r = g_room;
    const uint64_t rooms = guest::deref(base + L::kRoomMgr), seq = rooms + L::kRoomSeq;   // local player 0
    const bool there = rooms && guest::ok(seq, L::kRoomSeqTimer + 4);
    const uint32_t step = there ? guest::rd<uint32_t>(seq + L::kRoomSeqState) : L::kRoomSeqIdle;
    if (step >= L::kRoomSeqIdle) {
        r = {};
        return;
    }
    if (int(step) != r.step) {
        if (r.next_log_s > kFirstLogSeconds) NXLOG_I(kTag, "own waits: house step %d over after %.1f s", r.step, t - r.since_s);
        r = {int(step), t, kFirstLogSeconds, t, 0, false};
    }
    r.waited += std::min(t - r.frame_s, kRoomFrameSeconds);
    r.frame_s = t;
    const double waited = r.waited;
    const bool stopped = loading_stopped(base), over = waited >= (stopped ? kRoomStoppedSeconds : kRoomSeconds);
    if (r.ended || (!over && waited < r.next_log_s)) return;
    r.next_log_s = waited + 2 * kFirstLogSeconds;
    NXLOG_W(kTag, "own waits: %s a house: step %d for %.1f s, %.1f s with the frames that hung (server's answer %d, room 0x%x); %s; the game %s", step < 10 ? "going into" : "leaving",
            r.step, waited, t - r.since_s, guest::rd<int32_t>(seq + L::kRoomSeqAnswer), guest::rd<uint32_t>(seq + L::kRoomSeqKey),
            r.step == kRoomLoadStep ? room_load_text(base, seq).c_str() : "not the step that loads the inside",
            !stopped ? "still loads" : loading_stopped_pool_full() ? "HAS STOPPED LOADING (a graphics pool is full)" : "HAS STOPPED LOADING (a resource could not be created)");
    if (!over) return;
    r.ended = true;
    std::lock_guard<std::mutex> lk(g_mu);
    // the launcher tells the three apart (world_server.rs client_end_reason)
    g_end = !stopped                    ? "a house did not load in time"
            : loading_stopped_pool_full() ? "a house did not load: the game's graphics memory is full"
                                          : "a house did not load: the game had stopped loading";
}

}  // namespace

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    if constexpr (L::kPlayerInputLockCall == 0 || L::kGmHazardRespawnOff == 0) return;
    const uint64_t own = base && stage_up ? players::in_slot(base, 0) : 0;
    if (!own) {
        g_lock_s = g_rest_s = 0;
        g_recovery = {};
        g_room = {};
        return;
    }
    const double t = qpc::seconds();
    check_lock(c, base, own, t);
    check_rest(c, base, own, t);
    check_recovery(base, t);
    check_room(base, t);
}

bool take_session_end(std::string* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_end.empty()) return false;
    *why = std::exchange(g_end, {});
    return true;
}

}  // namespace nxrt::games::pkp::world::terminal::own_waits
