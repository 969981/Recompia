// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the talking player's selected item (pkp_world_talk_hand.h).
#include "world/server/pkp_world_talk_hand.h"

#include <algorithm>

#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"

namespace nxrt::games::pkp::world::server::talk_hand {
namespace {
constexpr char kTag[] = "world";
}

item_out::Hand of(unsigned slot, const proto::Intent& in) {
    item_out::Hand h;
    bag::Contents b;
    if (in.item && actions::bag_of(slot, &b)) {
        const auto same = [&in](const proto::BagSlot& s) { return s.count && s.item == in.item; };
        const auto it = std::find_if(b.slots.begin(), b.slots.end(), same);
        if (in.bar < b.slots.size() && same(b.slots[in.bar])) h.place = in.bar;
        else if (it != b.slots.end()) h.place = static_cast<uint16_t>(it - b.slots.begin());
    }
    h.out = h.place != item_out::kNoPlace && in.count ? 1 : 0;
    NXLOG_I(kTag, "talks: ask %u: slot %u has bag place %u selected, item 0x%x, %s; here that is place %d", in.seq, slot, in.bar, in.item,
            in.count ? "held out" : "not held out", h.place == item_out::kNoPlace ? -1 : static_cast<int>(h.place));
    return h;
}

}  // namespace nxrt::games::pkp::world::server::talk_hand
