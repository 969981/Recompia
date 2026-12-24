// SPDX-License-Identifier: GPL-3.0-or-later
// World server co-op: the things a creature keeps for the players (pkp_world_creature_store.h).
#include "world/shared/pkp_world_creature_store.h"

#include <algorithm>
#include <atomic>
#include <iterator>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::creature_store {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
const char* g_who = "";
std::atomic<uint32_t> g_changed{0};
constexpr uint32_t kLogFirst = 8, kLogEvery = 10000;   // open screens ask every frame

template <size_t N>
bool in(const uint8_t (&set)[N], uint8_t type) { return std::find(std::begin(set), std::end(set), type) != std::end(set); }

int on_pick(::Ctx* c, uint64_t, void*) {
    const uint8_t type = static_cast<uint8_t>(c->x[20]);
    const bool cloud = in(L::kCreatureStoresCloud, type);
    if (!cloud && !in(L::kCreatureStores, type)) return 0;
    uint8_t host = 0xff;
    if (!guest::read(guest::deref(guest::deref(g_base + L::kOwnMemberIndexRef)) + L::kNetHostIndex, host) || host >= players::kSlots) return 0;
    const uint8_t seat = static_cast<uint8_t>(c->x[22]);
    if (cloud ? (c->x[8] & 0xffffffffu) != 0 : seat == host) return 0;   // the world's already
    const uint32_t n = ++g_changed;
    if (n <= kLogFirst || n % kLogEvery == 0)
        NXLOG_I(kTag, "creature store: %s: type %u of a creature that seat %d befriended: the world's store, not the seat's (%u times)", g_who, type,
                seat == 0xff ? -1 : static_cast<int>(seat), n);
    if (cloud) c->x[8] = 1;
    else c->x[22] = host;
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base, const char* who) {
    if (!L::kCreatureStorePick) return;
    g_base = base;
    g_who = who;
    g_changed = 0;
    hooks.add_mid(base + L::kCreatureStorePick, &on_pick);
}

}  // namespace nxrt::games::pkp::world::creature_store
