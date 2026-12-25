// SPDX-License-Identifier: GPL-3.0-or-later
// The own actor's native mode transitions: request log, and the mode mirror store gate (pkp_terminal_mode.h; not diagnostics-only).
#include "world/terminal/pkp_terminal_mode.h"

#include <atomic>
#include <mutex>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::mode {
namespace {

namespace L = layout;

std::atomic<uint64_t> g_base{0};

struct StoreSeen {
    uint32_t hits = 0;
};
std::mutex g_mu;
std::unordered_map<uint64_t, StoreSeen> g_seen;  // key: actor, mode, entry, caller, own, applying

uint64_t own_actor() {
    const auto base = g_base.load(std::memory_order_relaxed);
    return base ? players::in_slot(base, 0) : 0;
}

// Any player's body: another player who sits is moved into that mode by this client's own game too.
bool player_body(uint64_t base, uint64_t actor) {
    for (unsigned s = 0; actor && s < players::kSlots; ++s)
        if (players::in_slot(base, s) == actor) return true;
    return false;
}

}  // namespace

void install(uint64_t base) { g_base.store(base, std::memory_order_relaxed); }

bool may_write(uint64_t off) {
    if (!L::kModeMirror || off < L::kModeMirror + L::kModeMirrorSize) return false;   // entry 0: the players
    const uint64_t at = off - L::kModeMirror;
    return at / L::kModeMirrorSize < L::kModeMirrorEntries && at % L::kModeMirrorSize == L::kModeMirrorByte;
}

void note_request(const ::Ctx* c) {
    const auto base = g_base.load(std::memory_order_relaxed);
    const auto actor = own_actor();
    if (!base || !actor || actor != c->x[0]) return;
    if (!guest::ok(actor + L::kPlayerPickupStateOff, 1) || !guest::ok(actor + L::kPendingPickupMode, 1)) return;
    static std::atomic<uint32_t> last{0xffffffffu};
    const auto current = guest::rd<uint8_t>(actor + L::kPlayerPickupStateOff);
    const auto pending = guest::rd<uint8_t>(actor + L::kPendingPickupMode);
    const uint32_t key = uint32_t(c->x[1] & 0xff) | uint32_t(current) << 8 | uint32_t(pending) << 16;
    if (last.exchange(key, std::memory_order_relaxed) == key) return;
    trace::activity(trace::client, "mode request %u passes to native current=%u pending=%u caller=+%llx action=%u", unsigned(c->x[1] & 0xff),
                    current, pending, static_cast<unsigned long long>(c->x[30] - base), unsigned(anim::action(actor)));
}

// Called from the client lift (recomp/games/pkp/visitor_mode_store_diag_201.py) just before the native mode enter's store of the
// requested mode into the save root. Values by value; reads guest memory only. Returns whether the native store runs: false only for a
// player's body outside replicated apply. One line per distinct (actor, mode, entry, caller, own, applying), then every 64th repeat.
extern "C" bool pkp_diag_mode_store(uint64_t actor, uint64_t component, uint32_t mode, uint64_t entry, uint64_t caller) {
    const auto base = g_base.load(std::memory_order_relaxed);
    if (!base) return true;
    const bool own = actor && actor == own_actor();
    const bool applying = pkp_terminal_applying();
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    const uint64_t r_off = (root && entry >= root) ? entry - root : 0;
    const uint64_t key = (actor * 0x9e3779b97f4a7c15ull) ^ (uint64_t(mode & 0xff) << 56) ^ (entry << 8) ^ caller ^ (own ? 1ull : 0ull) ^
                         (applying ? 2ull : 0ull);
    uint32_t hits;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_seen.size() > 512) g_seen.clear();
        hits = ++g_seen[key].hits;
    }
    const bool run_native_store = applying || !player_body(base, actor);
    if (hits != 1 && hits % 64 != 0) return run_native_store;
    const bool readable = guest::ok(component, 0x14) && guest::ok(actor + L::kPlayerPickupStateOff, 1) && guest::ok(entry, 1);
    trace::activity(trace::client,
                    "mode store actor=0x%llx own=%d applying=%d mode=%u previous=%u pending=%u current=%u index=%u (mirror used when below %u) "
                    "save_byte=R+0x%llx old=%u caller=+%llx action=%u hits=%u native_store=%d",
                    static_cast<unsigned long long>(actor), own, applying, mode,
                    readable ? unsigned(guest::rd<uint8_t>(component + L::kModePrevious)) : 0xffu,
                    readable ? unsigned(guest::rd<uint8_t>(actor + L::kPendingPickupMode)) : 0xffu,
                    readable ? unsigned(guest::rd<uint8_t>(actor + L::kPlayerPickupStateOff)) : 0xffu,
                    readable ? unsigned(guest::rd<uint32_t>(component + L::kModeIndex)) : 0xffffffffu, L::kModeMirrorEntries,
                    static_cast<unsigned long long>(r_off), readable ? unsigned(guest::rd<uint8_t>(entry)) : 0xffu,
                    static_cast<unsigned long long>(caller - base), unsigned(anim::action(actor)), hits, run_native_store);
    return run_native_store;
}

}  // namespace nxrt::games::pkp::world::terminal::mode
