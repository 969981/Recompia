// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the votes of the Dream Island scripts (pkp_world_dream_vote.h).
#include "world/shared/pkp_world_dream_vote.h"

#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::dream_vote {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint8_t kEnter = 2, kLeave = 3;   // the kinds of kVoteOpen
uint64_t g_base = 0;
bool (*g_on)() = nullptr;
Role g_role = Role::Server;
std::atomic<uint8_t> g_vote{0};   // the kind of the Dream Island vote that did not open, 0: none
std::atomic<double> g_vote_s{0.0};

// Online, a script asks all players before some trips and holds this player until the host has counted the votes. The dedicated server
// counts none. Told that no vote opened, the script goes on at once with the game's own result for that case, and the player is free.
int on_vote_open(::Ctx* c, uint64_t, void*) {
    const unsigned kind = unsigned(c->x[1] & 0xff);
    const bool dream = g_on() && (kind == kEnter || kind == kLeave);
    if (!dream && g_role == Role::Server) return 0;
    const uint64_t target = c->x[2];
    reset();
    if (dream) {
        g_vote_s.store(qpc::seconds(), std::memory_order_release);
        g_vote.store(static_cast<uint8_t>(kind), std::memory_order_release);
    }
    NXLOG_I(kTag, "travel: the game wanted a vote (kind %u, target %u): none opens, its script goes on", kind,
            guest::ok(target, 1) ? unsigned(guest::rd<uint8_t>(target)) : 0u);
    c->x[0] = 0;
    return 1;
}

// Without a vote the native poll records cancellation. Only a matching, recent Dream vote lets the trip script continue.
int pass(::Ctx* c, uint8_t kind, int reg) {
    if (!g_on()) return 0;
    uint8_t want = kind;
    if (!g_vote.compare_exchange_strong(want, 0, std::memory_order_acq_rel)) return 0;
    const double dt = qpc::seconds() - g_vote_s.load(std::memory_order_acquire);
    g_vote_s.store(0.0, std::memory_order_release);
    if (dt < 0.0 || dt > 1.0) {
        NXLOG_W(kTag, "travel: Dream vote (kind %u) is too old (%.2f s since it was wanted): not applied", unsigned(kind), dt);
        return 0;
    }
    if ((c->x[reg] & 0xff) == 0) {
        c->x[reg] = 1;
        NXLOG_I(kTag, "travel: Dream vote (kind %u) counts as agreed, %.3f s after it was wanted: the game's own trip script runs", unsigned(kind), dt);
    }
    return 0;
}
int on_enter_result(::Ctx* c, uint64_t, void*) { return pass(c, kEnter, 9); }
int on_leave_result(::Ctx* c, uint64_t, void*) { return pass(c, kLeave, 8); }

// Run the trip request for visitors too and omit the duplicate native IslandCommand packet.
int on_script_clear_x0(::Ctx* c, uint64_t, void*) {
    if (g_on()) c->x[0] = 0;
    return 0;
}

// The script locks the player after requesting travel. The server may refuse, so leave the player free until departure.
int on_script_skip_lock(::Ctx* c, uint64_t, void*) {
    if (!g_on()) return 0;
    if (L::kDreamEventLockRoot) {
        const uint64_t obj = guest::deref(g_base + L::kDreamEventLockRoot);
        if (obj && guest::ok(obj + L::kDreamEventLockOff, 1)) guest::wr<uint8_t>(obj + L::kDreamEventLockOff, 0);
    }
    c->x[0] = 0;
    return 0;
}

}  // namespace

void reset() {
    g_vote.store(0, std::memory_order_release);
    g_vote_s.store(0.0, std::memory_order_release);
}

void install(HookSet& hooks, uint64_t base, bool (*on)(), Role role) {
    g_role = role;
    g_base = base;
    g_on = on;
    reset();
    if (L::kVoteOpen) hooks.add_entry(base + L::kVoteOpen, &on_vote_open);
    if (L::kDreamVoteResult0) hooks.add_mid(base + L::kDreamVoteResult0, &on_enter_result);
    if (L::kDreamVoteResult1) hooks.add_mid(base + L::kDreamVoteResult1, &on_enter_result);
    if (L::kDreamVoteResult2) hooks.add_mid(base + L::kDreamVoteResult2, &on_enter_result);
    if (L::kDreamLeaveVoteResult) hooks.add_mid(base + L::kDreamLeaveVoteResult, &on_leave_result);
    if (L::kDreamEnterVisitor) hooks.add_mid(base + L::kDreamEnterVisitor, &on_script_clear_x0);
    if (L::kDreamEnterNetSend) hooks.add_mid(base + L::kDreamEnterNetSend, &on_script_clear_x0);
    if (L::kDreamEnterLock) hooks.add_mid(base + L::kDreamEnterLock, &on_script_skip_lock);
    if (L::kDreamLeaveVisitor) hooks.add_mid(base + L::kDreamLeaveVisitor, &on_script_clear_x0);
    if (L::kDreamLeaveNetSend) hooks.add_mid(base + L::kDreamLeaveNetSend, &on_script_clear_x0);
    if (L::kDreamLeaveLock) hooks.add_mid(base + L::kDreamLeaveLock, &on_script_skip_lock);
}
}  // namespace nxrt::games::pkp::world::dream_vote
