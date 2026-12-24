// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: ground items (pkp_world_drops.h).
#include "world/shared/pkp_world_drops.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::drops {
namespace {

uint64_t slot_entry(uint64_t mgr, uint16_t net) {
    if (net < layout::kDropImportantCount) return mgr + layout::kDropImportant + net * layout::kDropEntrySize;
    const uint32_t i = net - layout::kDropImportantCount;
    return i < layout::kDropNormalCount ? mgr + layout::kDropNormal + i * layout::kDropEntrySize : 0;
}

bool read_entry(uint64_t entry, Ground* g) {
    if (!guest::ok(entry, layout::kDropEntrySize)) return false;
    const uint64_t el = guest::rd<uint64_t>(entry);
    if (!guest::ok(el, layout::kDropElemPos + 0x10)) return false;
    const uint32_t w = guest::rd<uint32_t>(el + layout::kDropElemItem);
    const uint8_t n = guest::rd<uint8_t>(el + layout::kDropElemCount);
    if (!(w & items::kIdMask) || !n) return false;
    g->entry = entry;
    g->item = w & 0x7fffffff;
    g->count = n;
    g->serial = layout::kDropEntrySerial ? guest::rd<uint32_t>(entry + layout::kDropEntrySerial) : 0;
    for (int k = 0; k < 3; ++k) g->fling[k] = guest::rd<float>(entry + layout::kDropEntryFling + 4 * k);
    for (int k = 0; k < 3; ++k) g->pos[k] = guest::rd<float>(el + layout::kDropElemPos + 4 * k);
    return true;
}

}  // namespace

uint64_t manager(uint64_t base) {
    const uint64_t gm = base ? guest::deref(base + layout::kGameState) : 0;
    const uint64_t m = guest::ok(gm, layout::kDropManager + 8) ? guest::rd<uint64_t>(gm + layout::kDropManager) : 0;
    return guest::ok(m, layout::kDropNormal + layout::kDropNormalCount * layout::kDropEntrySize) ? m : 0;
}

std::vector<Ground> list(uint64_t base) {
    std::vector<Ground> v;
    const uint64_t m = manager(base);
    if (!m) return v;
    for (uint32_t n = 0; n < layout::kDropImportantCount + layout::kDropNormalCount; ++n) {
        Ground g;
        if (!read_entry(slot_entry(m, static_cast<uint16_t>(n)), &g)) continue;
        g.net = static_cast<uint16_t>(n);
        v.push_back(g);
    }
    return v;
}

bool read(uint64_t base, uint16_t net, Ground* g) {
    const uint64_t m = manager(base);
    if (!m || !read_entry(slot_entry(m, net), g)) return false;
    g->net = net;
    return true;
}

uint64_t entry_of(uint64_t base, uint16_t net) {
    Ground g;
    return read(base, net, &g) ? g.entry : 0;
}

int net_of(uint64_t base, uint64_t entry) {
    const uint64_t m = manager(base);
    if (!m || entry < m) return -1;
    const uint64_t imp = m + layout::kDropImportant, nor = m + layout::kDropNormal;
    if (entry >= imp && entry < imp + layout::kDropImportantCount * layout::kDropEntrySize && (entry - imp) % layout::kDropEntrySize == 0)
        return static_cast<int>((entry - imp) / layout::kDropEntrySize);
    if (entry >= nor && entry < nor + layout::kDropNormalCount * layout::kDropEntrySize && (entry - nor) % layout::kDropEntrySize == 0)
        return static_cast<int>(layout::kDropImportantCount + (entry - nor) / layout::kDropEntrySize);
    return -1;
}

uint64_t spawn(::Ctx* c, uint64_t base, uint32_t item, uint8_t count, const float pos[3], const float motion[3]) {
    const uint64_t m = manager(base);
    if (!m) return 0;
    const uint64_t sp = guest::scratch(c, 0x200);
    // 0x74f7a0: x2 = the position (16 bytes read), x3 = the fling vector (12 bytes read; zero: the item lies where it is put)
    const uint64_t slot = sp + 0x40, at = sp + 0x60, fling = sp + 0x70;
    std::memset(reinterpret_cast<void*>(sp), 0, 0x80);   // the stack argument [sp], the slot, the position and the fling
    guest::wr<uint64_t>(slot, base + layout::kItemSlotVtable);
    guest::wr<uint32_t>(slot + items::kSlotPayload, item & 0x7fffffff);
    guest::wr<uint8_t>(slot + items::kSlotPayload + 4, count);
    for (int k = 0; k < 3; ++k) guest::wr<float>(at + 4 * k, pos[k]);
    guest::wr<float>(at + 12, 1.0f);
    std::memcpy(reinterpret_cast<void*>(fling), motion, 3 * sizeof(float));
    return guest::call_n<8>(c, base + layout::kDropSpawn, {m, slot, at, fling, 0, 0, 0, 0}, sp);
}

uint64_t spawn_at(::Ctx* c, uint64_t base, uint16_t net, uint32_t item, uint8_t count, const float pos[3], const float motion[3], uint32_t serial) {
    if (!layout::kDropInsertAtSlot) return spawn(c, base, item, count, pos, motion);
    const uint64_t m = manager(base);
    if (!m || net >= layout::kDropImportantCount + layout::kDropNormalCount) return 0;
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t desc = sp + 0x40;
    std::memset(reinterpret_cast<void*>(desc), 0, 0x40);
    // DropMgr::insert_at_slot (0x9cd978) desc layout:
    // +0x00 float pos[3], +0x0c float fling[3], +0x18 s16 pool_slot, +0x20 ItemSlot {vt, word, count}, +0x30 u32 serial, +0x34 u8 flags
    std::memcpy(reinterpret_cast<void*>(desc + 0x00), pos, 3 * sizeof(float));
    std::memcpy(reinterpret_cast<void*>(desc + 0x0c), motion, 3 * sizeof(float));
    const int16_t pool_slot = static_cast<int16_t>(net < layout::kDropImportantCount ? net : net - layout::kDropImportantCount);
    guest::wr<int16_t>(desc + 0x18, pool_slot);
    guest::wr<uint64_t>(desc + 0x20, base + layout::kItemSlotVtable);
    guest::wr<uint32_t>(desc + 0x20 + items::kSlotPayload, item & 0x7fffffff);
    guest::wr<uint8_t>(desc + 0x20 + items::kSlotPayload + 4, count);
    guest::wr<uint32_t>(desc + 0x30, serial);
    guest::wr<uint8_t>(desc + 0x34, 1);  // overwrite if slot occupied
    guest::call(c, base + layout::kDropInsertAtSlot, m, desc, 0, 0, 0, sp);
    const uint64_t entry = entry_of(base, net);
    if (entry && serial && layout::kDropEntrySerial)
        guest::wr<uint32_t>(entry + layout::kDropEntrySerial, serial);
    return entry;
}

void move(::Ctx* c, uint64_t base, uint64_t entry, const float pos[3]) {
    if (!layout::kDropSetPos || !entry) return;
    const uint64_t sp = guest::scratch(c), at = sp + 0x40;
    std::memcpy(reinterpret_cast<void*>(at), pos, 3 * sizeof(float));
    guest::wr<float>(at + 12, 1.0f);
    guest::call(c, base + layout::kDropSetPos, entry, at, 1, 0, 0, sp);
}

void remove(::Ctx* c, uint64_t base, uint64_t entry) {
    if (entry) guest::call(c, base + layout::kDropRemove, entry, 1);
}

uint8_t taker(uint64_t base, uint16_t net) {
    const uint64_t m = layout::kDropEntryTaker ? manager(base) : 0;
    const uint64_t entry = m ? slot_entry(m, net) : 0;
    if (!entry || !guest::rd<uint8_t>(entry + layout::kDropEntryFlew)) return kNobody;
    const uint8_t member = guest::rd<uint8_t>(entry + layout::kDropEntryTaker);
    return member < players::kSlots ? member : kNobody;
}

bool taken(::Ctx* c, uint64_t base, uint16_t net, uint8_t member) {
    const uint64_t m = layout::kDropEventRead ? manager(base) : 0;
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t stream = sp + 0x20, pair = sp + 0x60, buf = sp + 0x80;
    if (!m || !guest::ok(sp, 0x200)) return false;
    const uint8_t gone[3] = {0, member, 1};   // not there any more, who took it, it flies
    std::memcpy(reinterpret_cast<void*>(buf), gone, sizeof gone);
    std::memset(reinterpret_cast<void*>(stream), 0, layout::kWriterBytes);
    guest::call(c, base + layout::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamSet, stream, buf, 0, sizeof gone, 0, sp);
    guest::wr<uint64_t>(pair, stream);
    guest::wr<uint64_t>(pair + 8, 0);
    guest::call(c, base + layout::kDropEventRead, m, net, pair, 0, 0, sp);
    guest::call(c, base + layout::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamFree, stream, 0, 0, 0, 0, sp);
    return entry_of(base, net) == 0;
}

uint32_t flights(uint64_t base) {
    const uint64_t m = layout::kDropFlights ? manager(base) : 0;
    return m && guest::ok(m + layout::kDropFlights, 4) ? guest::rd<uint32_t>(m + layout::kDropFlights) : 0;
}

}  // namespace nxrt::games::pkp::world::drops
