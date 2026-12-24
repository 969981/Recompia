// SPDX-License-Identifier: GPL-3.0-or-later
// World server: friendship gains, observed (pkp_world_friends.h).
#include "world/server/pkp_world_friends.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_player_data.h"

namespace nxrt::games::pkp::world::server::friends {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
uint64_t g_gains = 0;
constexpr uint64_t kGainLogMax = 500;

int on_gain(::Ctx* c, uint64_t, void*) {
    if (!g_base || ++g_gains > kGainLogMax) return 0;
    const uint64_t comp = c->x[0];
    const bool real = comp != g_base + L::kNoComponent && guest::ok(comp, L::kFriendGainChara + 4);
    const uint32_t chara = real ? guest::rd<uint32_t>(comp + L::kFriendGainChara) : 0xffffffffu;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const unsigned before = real && root && chara < L::kFriendCount
                                ? guest::rd<uint16_t>(root + L::kFriendOwn + uint64_t{chara} * L::kFriendSize + L::kFriendPoints)
                                : 0;
    const int slot = acting::current_slot();
    NXLOG_I(kTag, "friends: a gain of %d with creature %d (points %u before) from 0x%llx, flag %u: %s (%llu of %llu logged)",
            static_cast<int16_t>(c->x[1]), real ? static_cast<int>(chara) : -1, before,
            static_cast<unsigned long long>(c->x[30] - g_base), static_cast<unsigned>(c->x[2] & 0xff),
            slot >= 0 ? ("by " + player_data::who(static_cast<unsigned>(slot))).c_str() : "no player acting",
            static_cast<unsigned long long>(g_gains), static_cast<unsigned long long>(kGainLogMax));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_gains = 0;
    hooks.add_entry(base + L::kFriendGain, &on_gain);
}

}  // namespace nxrt::games::pkp::world::server::friends
