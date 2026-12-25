// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: fallen fruit and hand-picked plants (pkp_world_items.h).
#include "world/shared/pkp_world_items.h"

#include <cmath>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_game_event.h"

namespace nxrt::games::pkp::world::world_items {
namespace {

namespace L = layout;

constexpr size_t kGoneTail = 3;   // state part: still there, taker, flying item

uint64_t list(uint64_t base) {
    const uint64_t fm = base && L::kWorldItemList ? guest::deref(base + L::kFieldMgr) : 0;
    const uint64_t p = fm ? fm + L::kWorldItemList : 0;
    return p && guest::ok(p + L::kWorldItemUsed, uint64_t{L::kWorldItemRows} * 8) ? p : 0;
}

uint64_t place(uint64_t list, uint32_t row) { return list + L::kWorldItemFirst + uint64_t{row} * L::kWorldItemSize; }

// The row's fruit, 0 when the row is empty.
uint64_t fruit(uint64_t base, uint32_t row) {
    const uint64_t p = row < L::kWorldItemRows ? list(base) : 0;
    return p ? guest::rd<uint64_t>(p + L::kWorldItemUsed + uint64_t{row} * 8) : 0;
}

}  // namespace

bool alive(uint64_t base, uint32_t row) { return fruit(base, row) != 0; }

bool leaving(uint64_t base, uint32_t row) {
    const uint64_t a = fruit(base, row);
    return a && (guest::rd<uint16_t>(a + L::kWorldItemFlags) & L::kWorldItemLeaving);
}

uint16_t item(uint64_t base, uint32_t row) {
    const uint64_t a = fruit(base, row);
    return a ? guest::rd<uint16_t>(a + L::kWorldItemItem) : 0;
}

uint8_t taker(uint64_t base, uint32_t row) {
    const uint64_t p = row < L::kWorldItemRows ? list(base) : 0;
    return p ? guest::rd<uint8_t>(place(p, row) + L::kWorldItemTaker) : 0xff;
}

std::string check(uint64_t base) {
    if (!L::kWorldItemWrite || !L::kWorldItemRead || !L::kGameEventRaise) return "not mapped for this game version";
    const uint64_t p = list(base);
    if (!p || !guest::ok(place(p, 0), uint64_t{L::kWorldItemRows} * L::kWorldItemSize)) return "the list is not there";
    for (uint32_t row = 0; row < L::kWorldItemRows; ++row) {
        const uint64_t a = guest::rd<uint64_t>(p + L::kWorldItemUsed + uint64_t{row} * 8);
        if (a && a != place(p, row)) return "row " + std::to_string(row) + " points elsewhere";
    }
    return {};
}

Summary summary(uint64_t base) {
    Summary s;
    const uint64_t p = list(base);
    if (!p) return s;
    uint32_t h = 2166136261u;
    const auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
    for (uint32_t row = 0; row < L::kWorldItemRows; ++row) {
        const uint64_t a = guest::rd<uint64_t>(p + L::kWorldItemUsed + uint64_t{row} * 8);
        if (!a || (guest::rd<uint16_t>(a + L::kWorldItemFlags) & L::kWorldItemLeaving)) continue;
        ++s.rows;
        mix(row);
        mix(guest::rd<uint16_t>(a + L::kWorldItemObject));
        mix(guest::rd<uint16_t>(a + L::kWorldItemItem));
        mix(static_cast<uint32_t>(std::lround(guest::rd<float>(a + L::kWorldItemPos) / 10.f)));
        mix(static_cast<uint32_t>(std::lround(guest::rd<float>(a + L::kWorldItemPos + 8) / 10.f)));
    }
    s.hash = h;
    return s;
}

bool write_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, std::vector<uint8_t>* out) {
    return row < L::kWorldItemRows && game_event::write(c, base, {{L::kWorldItemWrite, list(base)}}, row, parts, out);
}

bool read_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes) {
    return row < L::kWorldItemRows && game_event::read(c, base, {{L::kWorldItemRead, list(base)}}, row, parts, bytes);
}

std::vector<uint8_t> gone_record() { return {0, 0xff, 0}; }

bool is_create(uint8_t parts, const std::vector<uint8_t>& bytes) { return (parts & kCreate) && !bytes.empty() && bytes[0]; }

bool is_gone(uint8_t parts, const std::vector<uint8_t>& bytes) {
    return (parts & kState) && bytes.size() >= kGoneTail && !bytes[bytes.size() - kGoneTail];
}

bool same_fruit(uint64_t base, uint32_t row, const std::vector<uint8_t>& create) {
    // A create starts: present (1), object (2), packed bits (4), x, y, z (4 each), turn (16), a number (2), item (2). The height is left out: a fruit may be falling.
    const uint64_t a = fruit(base, row);
    if (!a || create.size() < 39) return false;
    uint16_t object = 0, item = 0;
    float x = 0, z = 0;
    std::memcpy(&object, &create[1], 2);
    std::memcpy(&item, &create[37], 2);
    std::memcpy(&x, &create[7], 4);
    std::memcpy(&z, &create[15], 4);
    return object == guest::rd<uint16_t>(a + L::kWorldItemObject) && item == guest::rd<uint16_t>(a + L::kWorldItemItem) &&
           std::fabs(x - guest::rd<float>(a + L::kWorldItemPos)) < 5.f &&
           std::fabs(z - guest::rd<float>(a + L::kWorldItemPos + 8)) < 5.f;
}

}  // namespace nxrt::games::pkp::world::world_items
