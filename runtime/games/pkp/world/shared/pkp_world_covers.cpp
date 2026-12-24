// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: rugs, mats and posters (pkp_world_covers.h).
#include "world/shared/pkp_world_covers.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_game_event.h"

namespace nxrt::games::pkp::world::covers {
namespace {

namespace L = layout;

uint64_t list(uint64_t base) {
    const uint64_t fm = base ? guest::deref(base + L::kFieldMgr) : 0;
    const uint64_t p = fm ? fm + L::kWorldItemList : 0;
    return p && guest::ok(p + L::kCoverFirst, uint64_t{L::kCoverRows} * L::kCoverSize) ? p : 0;
}

// The object alone tells whether the row is taken: the game clears it with the row. Its flag byte is off for everything that hangs on a wall.
uint16_t object_at(uint64_t list, uint32_t row) {
    return guest::rd<uint16_t>(list + L::kCoverFirst + uint64_t{row} * L::kCoverSize + L::kCoverObject);
}

}  // namespace

uint16_t object(uint64_t base, uint32_t row) {
    const uint64_t p = row < L::kCoverRows ? list(base) : 0;
    return p ? object_at(p, row) : 0;
}

bool any_at(uint64_t base, int x, int y, int z) {
    const uint64_t p = list(base), root = guest::deref(base + L::kSaveRoot);
    if (!p || !root) return false;
    for (uint32_t row = 0; row < L::kCoverRows; ++row) {
        const uint64_t a = root + L::kCoverSave + uint64_t{row} * L::kCoverSaveSize;
        if (object_at(p, row) && guest::rd<uint16_t>(a) == x && guest::rd<uint16_t>(a + 2) == y && guest::rd<uint16_t>(a + 4) == z) return true;
    }
    return false;
}

uint16_t object_in(const std::vector<uint8_t>& bytes) {
    return bytes.size() >= 3 && bytes[0] ? static_cast<uint16_t>(bytes[1] | bytes[2] << 8) : 0;
}

bool write_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, std::vector<uint8_t>* out) {
    const uint64_t p = list(base);
    return p && game_event::write(c, base, {{L::kCoverWrite, p}}, row, parts, out);
}

bool read_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes) {
    const uint64_t p = list(base);
    if (!p) return false;
    // The reader compares place, turn and colours, not the object. Another object at the same spot would stay, so it goes first, with the
    // record the game's writer makes for an empty row.
    const uint16_t here = object_at(p, row), wanted = object_in(bytes);
    if (here && wanted && here != wanted) game_event::read(c, base, {{L::kCoverRead, p}}, row, parts, std::vector<uint8_t>{0});
    // It clears the save record of the number in the row before it fills the row. An unused row says 0, and the thing in row 0 would lose its record.
    if (wanted && row < L::kCoverRows) guest::wr<uint32_t>(p + L::kCoverFirst + uint64_t{row} * L::kCoverSize + L::kCoverRow, row);
    return game_event::read(c, base, {{L::kCoverRead, p}}, row, parts, bytes);
}

Summary summary(uint64_t base) {
    Summary s;
    const uint64_t p = list(base), root = guest::deref(base + L::kSaveRoot);
    if (!p || !root) return s;
    uint32_t h = 2166136261u;
    const auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
    for (uint32_t row = 0; row < L::kCoverRows; ++row) {
        const uint16_t object = object_at(p, row);
        if (!object) continue;
        const uint64_t a = root + L::kCoverSave + uint64_t{row} * L::kCoverSaveSize;
        ++s.rows;
        mix(row);
        mix(object);
        for (unsigned i = 0; i < 3; ++i) mix(guest::rd<uint16_t>(a + 2 * i));
        mix(guest::rd<uint8_t>(a + L::kCoverSaveTurn));
        for (unsigned i = 0; i < 3; ++i) mix(guest::rd<uint8_t>(a + L::kCoverSaveColours + i));
    }
    s.hash = h;
    return s;
}

}  // namespace nxrt::games::pkp::world::covers
