// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: what a creature offers at its stand. The game keeps it on the creature (is it at a stand, the stand's cell) and in the
// creature's trade record (up to ten wares). A record here is the bytes the game's own host sends its visitors for that part of a creature, and
// a visitor's game reads them with the game's own reader, which tells the stand; the stand lays the goods out itself. Game thread only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_layout.h"

struct Ctx;

namespace nxrt::games::pkp::world::stands {

// 3.0.0 only: u8 the trade record's mark. u8 open, u32 the cell (x 12, y 8, z 12 bits), i8 how many; then each ware: u16 ware, u8 kind, 3.0.0 only: u8 its mark.
inline constexpr size_t kMarkBytes = layout::kTradeMark ? 1 : 0, kHead = kMarkBytes + 6, kWareBytes = layout::kTradeWareSent, kMaxWares = 10;

struct Record {
    bool open = false;             // the creature is at its stand
    bool mark = false;             // 3.0.0: the trade record's mark
    int16_t x = 0, y = 0, z = 0;   // the stand's cell
    std::vector<uint8_t> wares;    // kWareBytes each; ware 0: sold
    bool operator==(const Record&) const = default;
    bool same_stand(const Record& o) const { return open == o.open && x == o.x && y == o.y && z == o.z; }
};

std::vector<uint8_t> bytes(const Record& r);
bool parse(const std::vector<uint8_t>& b, Record* r);
std::string text(const Record& r);
// True when `now` is `was` with nothing changed but wares sold.
bool only_sold(const Record& was, const Record& now);

// The record of the creature `actor` (residents::actor_by_id), as this game has it.
Record read(uint64_t base, uint64_t actor);
// How many goods the stand at the record's cell has laid out, -1 when no stand is there. *owner: the creature it belongs to.
int laid_out(::Ctx* c, uint64_t base, const Record& r, uint16_t* owner);

// Visitor only. The game's reader for the whole record, and the one for wares alone, which takes the sold ones off the stand.
void apply(::Ctx* c, uint64_t base, uint64_t actor, const Record& r);
void apply_wares(::Ctx* c, uint64_t base, uint64_t actor, const Record& r);
// Tells the stand of the record again when it belongs to nobody or was not there yet.
void tell(::Ctx* c, uint64_t base, uint64_t actor);
// Clears the stand of a creature that is gone.
void leave(::Ctx* c, uint64_t base, uint16_t id, const Record& r);

}  // namespace nxrt::games::pkp::world::stands
