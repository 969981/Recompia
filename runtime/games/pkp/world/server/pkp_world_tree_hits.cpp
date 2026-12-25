// SPDX-License-Identifier: GPL-3.0-or-later
// World server: hits on fruit trees (pkp_world_tree_hits.h).
#include "world/server/pkp_world_tree_hits.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_player_data.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::tree_hits {
namespace L = layout;

void run(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in) {
    const auto left_out = [&](const char* why) {
        NXLOG_W(proto::kTag, "tree hit: %s at (%d,%d,%d) kind %u left out: %s", player_data::who(slot).c_str(), in.cell[0], in.cell[1], in.cell[2],
                unsigned(in.block), why);
    };
    const uint64_t body = players::in_slot(base, slot);
    if (!body) return left_out("the player has no body here");
    const uint64_t sp = guest::scratch(c, 0x400), key = sp + 0x200;
    if (!guest::ok(sp, 0x400) || !fn_lookup(base + L::kWaterFindObject)) return left_out("the game's object search is not available");
    guest::wr<uint64_t>(key, 0);
    std::memcpy(reinterpret_cast<void*>(key), in.cell, sizeof in.cell);
    const uint64_t tree = guest::call(c, base + L::kWaterFindObject, key, 0, 0, 0, 0, sp);
    const uint64_t vt = tree ? guest::deref(tree) : 0;
    if (!vt) return left_out("no object stands there now");
    const uint64_t hit = guest::deref(vt + L::kObjectHitSlot);
    if (L::kCropHit != 0 && hit == base + L::kCropHit) {
        auto ripe = [&] {
            unsigned n = 0;
            for (unsigned i = 0; i < L::kCropSlotCount; ++i) n += guest::rd<int32_t>(tree + L::kCropSlots + i * 4) >= 0;
            return n;
        };
        const unsigned before = ripe();
        const uint64_t ans = guest::call(c, base + L::kCropHit, tree, in.block & 0xff, body, 0, 0, sp);
        NXLOG_I(proto::kTag, "crop hit: %s at (%d,%d,%d) kind %u, row %d, ripe %u -> %u, answer %u", player_data::who(slot).c_str(), in.cell[0], in.cell[1],
                in.cell[2], unsigned(in.block), guest::rd<int32_t>(tree + L::kCropRow), before, ripe(), unsigned(ans & 0xff));
        return;
    }
    if (hit != base + L::kFruitTreeHit) return left_out("the object there is neither a fruit tree nor a crop");
    unsigned hanging = 0;
    for (unsigned i = 0; i < L::kFruitTreeSpots; ++i) hanging += guest::rd<int32_t>(tree + L::kFruitTreeHanging + i * 4) >= 0;
    const float cooldown = guest::rd<float>(tree + L::kFruitTreeCooldown);
    const uint32_t before = guest::rd<uint32_t>(tree + L::kFruitTreePending);
    guest::call(c, base + L::kFruitTreeHit, tree, in.block & 0xff, body, 0, 0, sp);
    NXLOG_I(proto::kTag, "tree hit: %s at (%d,%d,%d) kind %u, part %u row %d, %u fruit hanging: %s (cooldown %.2f, pending fall %u -> %u)",
            player_data::who(slot).c_str(), in.cell[0], in.cell[1], in.cell[2], unsigned(in.block), unsigned(guest::rd<uint16_t>(tree + L::kFruitTreePart)),
            guest::rd<int32_t>(tree + L::kFruitTreeRow), hanging, cooldown > 0.f || before ? "still shaking, left out by the game" : "the tree answers",
            cooldown, before, guest::rd<uint32_t>(tree + L::kFruitTreePending));
}

}  // namespace nxrt::games::pkp::world::server::tree_hits
