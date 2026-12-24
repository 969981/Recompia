// SPDX-License-Identifier: GPL-3.0-or-later
// World server co-op: who befriended a creature (pkp_world_befriended.h).
#include "world/shared/pkp_world_befriended.h"

#include <array>
#include <mutex>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::befriended {
namespace {

using proto::kTag;
namespace L = layout;
using UserId = std::array<uint64_t, 2>;

uint64_t g_base = 0;
const char* g_who = "";

// The compares run from the creatures' own updates too: the first few changed answers of each place, then one in kLogEvery.
constexpr uint32_t kLogFirst = 3, kLogEvery = 20000;
std::mutex g_log_mu;
std::unordered_map<uint64_t, uint32_t> g_changed;   // by the place that asked (main-relative)

constexpr const char* kBefriended = "counts as befriended by the world, another player met it";
constexpr const char* kFinishedWork = "has finished work that another player paid for: this player may collect it";

void log_changed(uint64_t place, int creature, const char* what) {
    uint32_t n;
    {
        std::lock_guard lock(g_log_mu);
        n = ++g_changed[place];
    }
    if (n <= kLogFirst || n % kLogEvery == 0)
        NXLOG_I(kTag, "befriended: %s: creature %d %s (asked at +0x%llx, %u times there)",
                g_who, creature, what, static_cast<unsigned long long>(place), n);
}

UserId null_id() { return guest::rd<UserId>(g_base + L::kNullUserId); }
bool cloud_island(::Ctx* c) { return guest::call(c, g_base + L::kCloudIsland, 0) & 1; }
int creature_of(uint64_t comp) { return static_cast<int>(guest::rd<uint32_t>(comp + L::kFriendGainChara)); }

// The world's answer: true only when it differs from asking about `id` alone, which is then logged.
bool befriended_by_other(::Ctx* c, uint64_t comp, const UserId& id) {
    if (!g_base || comp == g_base + L::kNoComponent || !guest::ok(comp, L::kFriendGainChara + 4)) return false;
    if (cloud_island(c) || !(guest::call(c, g_base + L::kHasParents, comp) & 1)) return false;
    UserId parents{};
    if (!guest::read(guest::call(c, g_base + L::kFriendRecordOf, comp) + L::kFriendParents, parents) || parents == id) return false;
    log_changed(c->x[30] - g_base, creature_of(comp), kBefriended);
    return true;
}

int on_own_creature(::Ctx* c, uint64_t, void*) {
    UserId own{};
    if (!guest::read(guest::deref(g_base + L::kSaveRoot) + L::kOwnUserId, own) || !befriended_by_other(c, c->x[0], own)) return 0;
    c->x[0] = 1;
    return 1;
}

// Asked about any player's id, or about an empty player slot, which has no id and stays the game's.
int on_knows_creature(::Ctx* c, uint64_t, void*) {
    UserId id{};
    if (!guest::read(c->x[1], id) || id == null_id() || !befriended_by_other(c, c->x[0], id)) return 0;
    c->x[0] = 1;
    return 1;
}

// An inline compare: the player's id takes the value of the record's, so the game's own compare finds them equal.
int on_compare(::Ctx* c, uint64_t pc, void* user) {
    const auto& at = *static_cast<const L::ParentCompare*>(user);
    const UserId parents{c->x[at.parent_lo], c->x[at.parent_hi]}, id{c->x[at.id_lo], c->x[at.id_hi]};
    if (parents == id || parents == null_id() || id == null_id() || cloud_island(c)) return 0;
    log_changed(pc - g_base, -1, at.finished_work ? kFinishedWork : kBefriended);
    c->x[at.id_lo] = parents[0];
    c->x[at.id_hi] = parents[1];
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base, const char* who) {
    if (!L::kOwnCreature) return;
    g_base = base;
    g_who = who;
    {
        std::lock_guard lock(g_log_mu);
        g_changed.clear();
    }
    bool ok = hooks.add_entry(base + L::kOwnCreature, &on_own_creature) != 0;
    ok = hooks.add_entry(base + L::kKnowsCreature, &on_knows_creature) != 0 && ok;
    for (const L::ParentCompare& at : L::kParentCompares)
        ok = hooks.add_mid(base + at.at, &on_compare, const_cast<L::ParentCompare*>(&at)) != 0 && ok;
    if (!ok) NXLOG_E(kTag, "befriended: %s: a hook point is missing, so some creatures still count for one player only (old game libraries)", who);
}

}  // namespace nxrt::games::pkp::world::befriended
