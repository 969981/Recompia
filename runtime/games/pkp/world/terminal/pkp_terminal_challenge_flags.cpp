// SPDX-License-Identifier: GPL-3.0-or-later
// The challenge list-state flag setter cuts (pkp_terminal_challenge_flags.h).
#include "world/terminal/pkp_terminal_challenge_flags.h"

#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_trace.h"
#include "world/terminal/pkp_terminal_marks.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::challenge_flags {
namespace {

namespace L = layout;
using proto::kTag;

uint64_t g_base = 0;
std::atomic<uint32_t> g_flag_cuts{0}, g_area_cuts{0}, g_applied{0};

// One line for each of the first calls, then every 100th, each with the running totals so the dropped count is always known.
bool should_log(uint32_t n) { return n <= 24 || n % 100 == 0; }

// The kinds that belong to this world: 0 its host's, and the one a visitor's lists use for the visitor's own set. Players share one set.
bool world_kind(uint32_t kind, uint32_t visitor) { return kind == 0 || kind == visitor; }

// kChallengeFlagSet(x0 CM, w1 id, w2 bit, w3 value, w4 kind): outside OwnerScope the change goes to the server as a mark, or is cut when it
// cannot (the client never owns R); inside it (apply) the native setter runs. Both setters are void natively (no caller in the lift uses the result before redefining x0), so a cut leaves x0 = 0 instead of the caller's CM pointer.
int on_flag_set(::Ctx* c, uint64_t, void*) {
    if (pkp_terminal_applying()) {
        const uint32_t n = g_applied.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 4) trace::activity(trace::client, "challenge flags: set runs inside apply id=%u bit=%u value=%u kind=%u (applied=%u)",
                                    unsigned(c->x[1] & 0xffffu), unsigned(c->x[2] & 0xffu), unsigned(c->x[3] & 1u), unsigned(c->x[4] & 0xffu), n);
        return 0;
    }
    const uint32_t id = c->x[1] & 0xffffu, bit = c->x[2] & 0xffu;
    if (id && id <= L::kChallengeMax && bit < 8 && world_kind(c->x[4] & 0xffu, 2) &&
        marks::store(guest::deref(g_base + L::kSaveRoot), L::kChallengeFlags + id, (c->x[3] & 1u) << bit, 1u << bit)) {
        c->x[0] = 0;
        return 1;
    }
    const uint32_t n = g_flag_cuts.fetch_add(1, std::memory_order_relaxed) + 1;
    if (should_log(n))
        trace::activity(trace::client,
                        "challenge flags: cut set outside owner scope id=%u bit=%u value=%u kind=%u caller=+%llx cuts=%u area_cuts=%u",
                        unsigned(c->x[1] & 0xffffu), unsigned(c->x[2] & 0xffu), unsigned(c->x[3] & 1u), unsigned(c->x[4] & 0xffu),
                        static_cast<unsigned long long>(c->x[30] - g_base), n, g_area_cuts.load(std::memory_order_relaxed));
    c->x[0] = 0;
    return 1;
}

// kChallengeAreaFlagSet(x0 CM, w1 area, w2 value bit 0, w3 kind): the per-area counterpart.
int on_area_flag_set(::Ctx* c, uint64_t, void*) {
    if (pkp_terminal_applying()) return 0;
    const uint32_t area = c->x[1] & 0xffu;
    if (area && area <= L::kChallengeAreaMax && world_kind(c->x[3] & 0xffu, L::kChallengeAreaVisitorKind) &&
        marks::store(guest::deref(g_base + L::kSaveRoot), L::kChallengeAreaFlags + area * 2, c->x[2] & 1u, 1)) {
        c->x[0] = 0;
        return 1;
    }
    const uint32_t n = g_area_cuts.fetch_add(1, std::memory_order_relaxed) + 1;
    if (should_log(n))
        trace::activity(trace::client,
                        "challenge flags: cut area set outside owner scope area=%u value=%u kind=%u caller=+%llx area_cuts=%u cuts=%u",
                        unsigned(c->x[1] & 0xffu), unsigned(c->x[2] & 1u), unsigned(c->x[3] & 0xffu),
                        static_cast<unsigned long long>(c->x[30] - g_base), n, g_flag_cuts.load(std::memory_order_relaxed));
    c->x[0] = 0;
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_flag_cuts.store(0, std::memory_order_relaxed);
    g_area_cuts.store(0, std::memory_order_relaxed);
    g_applied.store(0, std::memory_order_relaxed);
    if (!base || !L::kChallengeFlagSet || !L::kChallengeAreaFlagSet) return;
    const uint32_t a = hooks.add_entry(base + L::kChallengeFlagSet, &on_flag_set);
    const uint32_t b = hooks.add_entry(base + L::kChallengeAreaFlagSet, &on_area_flag_set);
    NXLOG_I(kTag, "write-wall: challenge list-state flag setters go to the server outside owner scope (flag hook %u, area hook %u)", a, b);
}

}  // namespace nxrt::games::pkp::world::terminal::challenge_flags
