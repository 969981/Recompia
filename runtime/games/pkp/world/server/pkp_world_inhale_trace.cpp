// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/server/pkp_world_inhale_trace.h"

#include <atomic>

#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::inhale_trace {
namespace {
namespace L = layout;
using proto::kTag;

constexpr uint8_t kModeFan38 = 38;                 // 0x26 walk-over, 0x28 inhale: the states the pickup gate (3fb9e0) tests
constexpr uint64_t kLineSpacingNs = 1000000000ull; // per-frame lines: at most one a second per body, with the count since the last

uint64_t g_base = 0;

struct Body {
    std::atomic<uint64_t> last_ns{0};
    std::atomic<uint32_t> skipped{0};
    std::atomic<uint32_t> last_key{0xffffffffu};
};
Body g_body[players::kSlots];

// The PM slot (0..3) a body sits in outside any scope, or -1. Slots 1..3 hold the other players' bodies; slot 0 the server's own.
int pm_slot_of(uint64_t actor) {
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (actor && players::in_slot(g_base, i) == actor) return static_cast<int>(i);
    return -1;
}

// The pickup mode bytes of a body. False when unreadable.
bool modes(uint64_t actor, uint8_t* current, uint8_t* pending) {
    if (!actor || !guest::ok(actor + L::kPlayerPickupStateOff, 1) || !guest::ok(actor + L::kPendingPickupMode, 1)) return false;
    *current = guest::rd<uint8_t>(actor + L::kPlayerPickupStateOff);
    *pending = guest::rd<uint8_t>(actor + L::kPendingPickupMode);
    return true;
}

// What the is-local virtual (vt+0x200) answers from its fields, with no scope. The player logic skips its interaction query for a
// body that answers 0; the acting scope makes the answer 1 for its body only.
bool fields_local(uint64_t a) {
    const uint32_t mode = guest::rd<uint32_t>(a + L::kPlayerMode);
    return mode == 0 || (mode == 1 && guest::rd<uint8_t>(a + L::kPlayerModeByte) == 1);
}

bool interesting(uint8_t current, uint8_t pending) {
    return current == L::kInhaleMode || pending == L::kInhaleMode || current == kModeFan38 || current == 0x26 || current == 0x28;
}

// The native player logic (vt+0x108) of every body. Logged for a body in the pickup states, on a change of its mode pair and then once
// a second. This is the natural update the server runs for a retained visitor body; the line says whether it is in a scope, what
// the local virtual would answer from the fields, and the mode pair.
int on_player_logic(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t actor = c->x[0];
    const int pm = pm_slot_of(actor);
    uint8_t current = 0, pending = 0;
    if (pm < 0 || !modes(actor, &current, &pending)) return 0;
    Body& b = g_body[pm];
    const uint32_t key = uint32_t(current) | uint32_t(pending) << 8 | uint32_t(acting::acting_body() == actor) << 16;
    const bool changed = b.last_key.exchange(key, std::memory_order_relaxed) != key;
    if (!changed && !interesting(current, pending)) return 0;
    const uint64_t now = qpc::now_ns();
    if (!changed && now - b.last_ns.load(std::memory_order_relaxed) < kLineSpacingNs) {
        b.skipped.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    b.last_ns = now;
    NXLOG_I(kTag, "inhale trace: player logic pm=%d actor=%llx mode=%u pending=%u fields_local=%d in_scope=%d acting_slot=%d (frames skipped %u)",
            pm, static_cast<unsigned long long>(actor), current, pending, fields_local(actor), acting::acting_body() == actor,
            acting::current_slot(), b.skipped.exchange(0, std::memory_order_relaxed));
    return 0;
}

// The native mode request owner (mode, arg2, arg3): every request on a body that is not the server's own, or made inside a scope.
int on_mode_request(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t actor = c->x[0];
    const int pm = pm_slot_of(actor);
    uint8_t current = 0, pending = 0;
    if (!modes(actor, &current, &pending) || (pm <= 0 && acting::acting_body() != actor)) return 0;
    NXLOG_I(kTag, "inhale trace: mode request pm=%d actor=%llx requested=%u current=%u pending=%u in_scope=%d acting_slot=%d caller=+%llx",
            pm, static_cast<unsigned long long>(actor), unsigned(c->x[1] & 0xff), current, pending, acting::acting_body() == actor,
            acting::current_slot(), static_cast<unsigned long long>(c->x[30] - g_base));
    return 0;
}

// The ground pickup gate (3fb9e0): the loop that takes the drops the interaction query listed. x1 is the query's hit list. Logged
// inside a scope, and outside it for a body in the pickup states, with the hit counts the native query produced.
int on_auto_pickup(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t hits = c->x[1];
    const uint16_t drops = hits && guest::ok(hits + L::kHitDropsCountOff, 2) ? guest::rd<uint16_t>(hits + L::kHitDropsCountOff) : 0;
    const uint32_t cells = hits && guest::ok(hits + L::kHitCellsCountOff, 4) ? guest::rd<uint32_t>(hits + L::kHitCellsCountOff) : 0;
    const bool scoped = acting::current_slot() >= 0;
    if (!scoped && !drops && !cells) return 0;
    NXLOG_I(kTag, "inhale trace: auto pickup gate this=%llx hits=%llx drops=%u cells=%u acting_slot=%d acting_body=%llx caller=+%llx",
            static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(hits), drops, cells, acting::current_slot(),
            static_cast<unsigned long long>(acting::acting_body()), static_cast<unsigned long long>(c->x[30] - g_base));
    return 0;
}

// The drop manager's pickup (mgr, entry, player, w3 auto, w4 forced): who took which entry, from which native caller, and whether
// the player is the acting body. This is the call whose bag add the scope must attribute.
int on_drop_pickup(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t player = c->x[2];
    NXLOG_I(kTag, "inhale trace: drop pickup entry=%llx player=%llx pm=%d auto=%u forced=%u in_scope=%d acting_slot=%d caller=+%llx",
            static_cast<unsigned long long>(c->x[1]), static_cast<unsigned long long>(player), pm_slot_of(player),
            unsigned(c->x[3] & 1), unsigned(c->x[4] & 1), acting::acting_body() == player, acting::current_slot(),
            static_cast<unsigned long long>(c->x[30] - g_base));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = 0;
    if (kGameBuild != 201 || !base || !L::kPickupModeRequest || !L::kPendingPickupMode) return;
    for (auto& b : g_body) {
        b.last_ns = 0;
        b.skipped = 0;
        b.last_key = 0xffffffffu;
    }
    hooks.add_entry(base + L::kPlayerLogic, &on_player_logic);
    hooks.add_entry(base + L::kPickupModeRequest, &on_mode_request);
    hooks.add_entry(base + L::kAutoPickup, &on_auto_pickup);
    hooks.add_entry(base + L::kDropPickup, &on_drop_pickup);
    g_base = base;
    NXLOG_I(kTag, "inhale trace: installed (player logic, mode request, auto pickup gate and drop pickup, log only)");
}

}  // namespace nxrt::games::pkp::world::server::inhale_trace
