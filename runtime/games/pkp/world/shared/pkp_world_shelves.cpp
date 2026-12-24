// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: things that stand inside a shelf (pkp_world_shelves.h).
#include "world/shared/pkp_world_shelves.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_game_event.h"

namespace nxrt::games::pkp::world::shelves {
namespace {

namespace L = layout;

// The event's record: u8 is there, then u16 item, three u8 colours, and from kCellAt u32 cell, u16 whose low bits are the turn.
constexpr size_t kItemAt = 1, kColoursAt = 3, kCellAt = 9, kTurnAt = 13, kRecordBytes = 17;

uint64_t list(uint64_t base) {
    const uint64_t fm = L::kShelfRows && base ? guest::deref(base + L::kFieldMgr) : 0;
    const uint64_t p = fm ? fm + L::kWorldItemList : 0;
    return p && guest::ok(p + L::kShelfFirst, uint64_t{L::kShelfRows} * L::kShelfSize) ? p : 0;
}

uint64_t object(uint64_t list, uint32_t row) { return list + L::kShelfFirst + uint64_t{row} * L::kShelfSize; }

uint64_t save_row(uint64_t base, uint32_t row) {
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    return root ? root + L::kShelfSave + uint64_t{row} * L::kShelfSaveSize : 0;
}

unsigned turn_at(uint64_t save) { return guest::rd<uint32_t>(save + L::kShelfSaveItem) >> 12 & 3; }

bool same(uint64_t object, uint64_t save, const std::vector<uint8_t>& bytes) {
    uint32_t cell = 0;
    std::memcpy(&cell, bytes.data() + kCellAt, sizeof cell);
    if (guest::rd<uint16_t>(object + L::kShelfItem) != item_in(bytes) || guest::rd<uint32_t>(save) != cell || turn_at(save) != (bytes[kTurnAt] & 3u)) return false;
    for (size_t i = 0; i < 3; ++i)
        if (guest::rd<uint8_t>(object + L::kShelfColours + i) != bytes[kColoursAt + i]) return false;
    return true;
}

}  // namespace

uint16_t item(uint64_t base, uint32_t row) {
    const uint64_t p = row < L::kShelfRows ? list(base) : 0;
    return p ? guest::rd<uint16_t>(object(p, row) + L::kShelfItem) : 0;
}

uint16_t item_in(const std::vector<uint8_t>& bytes) {
    return bytes.size() >= kRecordBytes && bytes[0] ? static_cast<uint16_t>(bytes[kItemAt] | bytes[kItemAt + 1] << 8) : 0;
}

bool write_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, std::vector<uint8_t>* out) {
    const uint64_t p = list(base);
    return p && game_event::write(c, base, {{L::kShelfWrite, p}}, row, parts, out);
}

bool read_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes) {
    const uint64_t p = row < L::kShelfRows ? list(base) : 0, save = p ? save_row(base, row) : 0;
    if (!save) return false;
    if (item_in(bytes)) {
        const uint64_t o = object(p, row);
        // The reader compares place, turn and colours, not the item, and it makes a thing without taking away the one that is there. So when
        // the row changed hands between two events, the old thing goes first, with the record the game's writer makes for an empty row.
        if (guest::rd<uint16_t>(o + L::kShelfItem)) {
            if (same(o, save, bytes)) return true;
            game_event::read(c, base, {{L::kShelfRead, p}}, row, parts, std::vector<uint8_t>{0});
        } else {
            // Nothing stands here, so a record in the save is one this game made no thing for. The reader would take it for the thing itself.
            guest::wr<uint32_t>(save, 0);
        }
        // It compares with the save record of the number in the row. An unused row says 0, and that would be the thing in row 0.
        guest::wr<uint32_t>(o + L::kShelfRow, row);
    }
    return game_event::read(c, base, {{L::kShelfRead, p}}, row, parts, bytes);
}

Summary summary(uint64_t base) {
    Summary s;
    const uint64_t p = list(base);
    if (!p || !save_row(base, 0)) return s;
    uint32_t h = 2166136261u;
    const auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
    for (uint32_t row = 0; row < L::kShelfRows; ++row) {
        const uint16_t here = guest::rd<uint16_t>(object(p, row) + L::kShelfItem);
        if (!here) continue;
        const uint64_t a = save_row(base, row);
        ++s.rows;
        mix(row);
        mix(here);
        mix(guest::rd<uint32_t>(a));
        mix(turn_at(a));
    }
    s.hash = s.rows ? h : 0;
    return s;
}

}  // namespace nxrt::games::pkp::world::shelves
