// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the one bag and the money (pkp_world_bag.h).
#include "world/shared/pkp_world_bag.h"

#include <algorithm>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::bag {
namespace {

constexpr uint32_t kWordKept = 0x7fffffff;   // the bits a bag copy moves (pkp_items.h kMoved)

uint64_t slots_at(uint64_t base) {
    const uint64_t r = base ? guest::deref(base + layout::kSaveRoot) : 0;
    const uint64_t a = r ? r + layout::kSaveCommon + layout::kBagOffline : 0;
    return a && guest::ok(a, layout::kBagWholeSlots * items::kSlotSize) && guest::ok(r + layout::kSaveMoney, 4) ? a : 0;
}

uint64_t online_slots_at(uint64_t base) {
    const uint64_t r = base ? guest::deref(base + layout::kSaveRoot) : 0;
    const uint64_t a = r ? r + layout::kSaveCommon + layout::kBagOnline : 0;
    return a && guest::ok(a, layout::kBagWholeSlots * items::kSlotSize) ? a : 0;
}

uint64_t mirror_slots_at(uint64_t base, unsigned member) {
    if (!base || member >= layout::kMemberCount || !layout::kBagMirrorStride || !layout::kBagMirrorValid) return 0;
    const uint64_t r = guest::deref(base + layout::kSaveRoot);
    if (!r) return 0;
    const uint64_t a = r + layout::kBagMirror + uint64_t{member} * layout::kBagMirrorStride;
    return guest::ok(a, layout::kBagWholeSlots * items::kSlotSize) && guest::ok(r + layout::kBagMirrorValid + member, 1) ? a : 0;
}

void read_slots(uint64_t a, std::vector<proto::BagSlot>* out) {
    out->assign(proto::kBagSlots, proto::BagSlot{});
    for (size_t i = 0; i < proto::kBagSlots; ++i) {
        const uint64_t s = a + i * items::kSlotSize + items::kSlotPayload;
        (*out)[i].item = guest::rd<uint32_t>(s) & kWordKept;
        (*out)[i].count = guest::rd<uint8_t>(s + 4);
    }
}

void write_slots(uint64_t a, const std::vector<proto::BagSlot>& slots) {
    for (size_t i = 0; i < proto::kBagSlots; ++i) {
        const uint64_t s = a + i * items::kSlotSize + items::kSlotPayload;
        const uint32_t w = guest::rd<uint32_t>(s);
        guest::wr<uint32_t>(s, (w & ~kWordKept) | (slots[i].item & kWordKept));
        guest::wr<uint8_t>(s + 4, slots[i].count);
    }
}

}  // namespace

bool read(uint64_t base, Contents* out) {
    const uint64_t a = slots_at(base);
    if (!a) return false;
    out->money = guest::rd<uint32_t>(guest::deref(base + layout::kSaveRoot) + layout::kSaveMoney);
    read_slots(a, &out->slots);
    return true;
}

bool write(uint64_t base, const Contents& in) {
    const uint64_t a = slots_at(base);
    if (!a || in.slots.size() != proto::kBagSlots) return false;
    guest::wr<uint32_t>(guest::deref(base + layout::kSaveRoot) + layout::kSaveMoney, in.money);
    write_slots(a, in.slots);
    return true;
}

bool read_online(uint64_t base, std::vector<proto::BagSlot>* out) {
    const uint64_t a = online_slots_at(base);
    if (!a) return false;
    read_slots(a, out);
    return true;
}

bool write_online(uint64_t base, const std::vector<proto::BagSlot>& slots) {
    const uint64_t a = online_slots_at(base);
    if (!a || slots.size() != proto::kBagSlots) return false;
    write_slots(a, slots);
    return true;
}

bool read_mirror(uint64_t base, unsigned member, std::vector<proto::BagSlot>* out) {
    const uint64_t a = mirror_slots_at(base, member);
    if (!a) return false;
    read_slots(a, out);
    return true;
}

bool write_mirror(uint64_t base, unsigned member, const std::vector<proto::BagSlot>& slots) {
    const uint64_t a = mirror_slots_at(base, member);
    if (!a || slots.size() != proto::kBagSlots) return false;
    write_slots(a, slots);
    const uint64_t r = guest::deref(base + layout::kSaveRoot);
    guest::wr<uint8_t>(r + layout::kBagMirrorValid + member, 1);
    return true;
}

void invalidate_mirror(uint64_t base, unsigned member) {
    const uint64_t a = mirror_slots_at(base, member);
    if (!a) return;
    const uint64_t r = guest::deref(base + layout::kSaveRoot);
    guest::wr<uint8_t>(r + layout::kBagMirrorValid + member, 0);
    // The native getter also has callers that read slots without testing the valid byte.
    write_slots(a, std::vector<proto::BagSlot>(proto::kBagSlots));
}

int used(const std::vector<proto::BagSlot>& s) {
    int n = 0;
    for (const proto::BagSlot& x : s) n += (x.item & items::kIdMask) && x.count;
    return n;
}

int find(const std::vector<proto::BagSlot>& s, uint32_t item) {
    for (size_t i = 0; i < s.size(); ++i)
        if ((s[i].item & kWordKept) == (item & kWordKept) && (s[i].item & items::kIdMask) && s[i].count) return static_cast<int>(i);
    return -1;
}

NormalizeStats normalize_stacks(std::vector<proto::BagSlot>* slots, uint8_t max_stack, size_t usable) {
    NormalizeStats st;
    if (!slots || !max_stack) return st;
    const size_t limit = std::min(usable, slots->size());
    for (size_t i = 0; i < slots->size(); ++i) {
        proto::BagSlot& src = (*slots)[i];
        if (!(src.item & items::kIdMask) || src.count <= max_stack) continue;
        ++st.split;
        uint32_t extra = src.count - max_stack;
        src.count = max_stack;
        const uint32_t word = src.item & kWordKept;
        for (size_t j = 0; extra && j < limit; ++j) {
            if (j == i) continue;
            proto::BagSlot& dst = (*slots)[j];
            if ((dst.item & kWordKept) != word || !(dst.item & items::kIdMask) || !dst.count || dst.count >= max_stack) continue;
            const uint32_t take = std::min<uint32_t>(extra, max_stack - dst.count);
            dst.count = static_cast<uint8_t>(dst.count + take);
            extra -= take;
            st.spilled += take;
        }
        for (size_t j = 0; extra && j < limit; ++j) {
            proto::BagSlot& dst = (*slots)[j];
            if ((dst.item & items::kIdMask) && dst.count) continue;
            const uint32_t take = std::min<uint32_t>(extra, max_stack);
            dst.item = (dst.item & ~kWordKept) | word;
            dst.count = static_cast<uint8_t>(take);
            extra -= take;
            st.spilled += take;
        }
        if (extra) {   // never destroy items: keep what did not fit in its stack so the player can use it up
            src.count = static_cast<uint8_t>(max_stack + extra);
            ++st.still_over;
            st.kept_over += extra;
        }
    }
    return st;
}

}  // namespace nxrt::games::pkp::world::bag
