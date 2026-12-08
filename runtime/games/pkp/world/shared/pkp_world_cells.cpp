// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world's cells (pkp_world_cells.h).
#include "world/shared/pkp_world_cells.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::cells {
namespace {

uint32_t cell_word(int x, int y, int z) {
    return (static_cast<uint32_t>(x) & 0xfff) | ((static_cast<uint32_t>(y) & 0xff) << 12) | (static_cast<uint32_t>(z) << 20);
}

}  // namespace

uint64_t world(uint64_t base) {
    const uint64_t w = base ? guest::deref(base + layout::kWorld) : 0;
    return guest::ok(w, layout::kWorldChunkMap + 8) ? w : 0;
}

uint64_t addr(uint64_t w, int x, int y, int z) {
    if (!w || x < 0 || x > kMaxXZ || z < 0 || z > kMaxXZ || y < 0 || y > kMaxY) return 0;
    const uint64_t map = guest::rd<uint64_t>(w + layout::kWorldChunkMap), cells = guest::rd<uint64_t>(w + layout::kWorldCells);
    if (!guest::ok(map, 0x2000) || !cells) return 0;
    const uint16_t chunk = guest::rd<uint16_t>(map + static_cast<uint64_t>((x >> 5) + (z >> 5) * 64) * 2);
    if (chunk >= layout::kChunkSlots) return 0;
    const uint64_t a = cells + chunk * layout::kChunkBytes + static_cast<uint64_t>((x & 31) | ((z & 31) << 5) | (y << 10)) * 3;
    return guest::ok(a, 3) ? a : 0;
}

bool read(uint64_t w, int x, int y, int z, uint16_t* cell, uint8_t* b2) {
    const uint64_t a = addr(w, x, y, z);
    if (!a) return false;
    *cell = guest::rd<uint16_t>(a);
    *b2 = guest::rd<uint8_t>(a + 2);
    return true;
}

bool apply(::Ctx* c, uint64_t base, int x, int y, int z, uint16_t cell, uint16_t* after) {
    const uint64_t w = world(base);
    const uint64_t a = addr(w, x, y, z);
    if (!a) return false;
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t stream = sp + 0x10, holder = sp + 0x80, cellp = sp + 0x90, flags = sp + 0x94, out = sp + 0x98, rec = sp + 0xa0;
    std::memset(reinterpret_cast<void*>(stream), 0, 0x200);
    guest::wr<uint16_t>(rec + 8, static_cast<uint16_t>(cell & 0x7ff));
    guest::wr<uint8_t>(rec + 0xc, static_cast<uint8_t>(cell >> 11));
    guest::wr<uint16_t>(rec + 0x18, 0xff);
    guest::wr<uint32_t>(cellp, cell_word(x, y, z));
    guest::wr<uint8_t>(flags, 1);
    guest::wr<uint8_t>(out, 0);
    guest::call(c, base + layout::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamSet, stream, rec, 0, layout::kCellRecordSize, 0, sp);
    guest::wr<uint64_t>(holder, stream);
    guest::wr<uint64_t>(holder + 8, 0);
    guest::call(c, base + layout::kCellApply, w, holder, cellp, flags, out, sp);
    guest::call(c, base + layout::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamFree, stream, 0, 0, 0, 0, sp);
    *after = guest::rd<uint16_t>(a);
    return true;
}

}  // namespace nxrt::games::pkp::world::cells
