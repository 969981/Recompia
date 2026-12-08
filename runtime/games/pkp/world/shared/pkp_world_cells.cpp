// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world's cells (pkp_world_cells.h).
#include "world/shared/pkp_world_cells.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::cells {
namespace {

bool word_addr(uint64_t w, uint32_t word, uint64_t* a) {
    *a = addr(w, static_cast<int>(word & 0xfff), static_cast<int>((word >> 12) & 0xff), static_cast<int>(word >> 20));
    return *a != 0;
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

bool serialize(::Ctx* c, uint64_t base, uint32_t word, uint8_t flags, std::vector<uint8_t>* out) {
    const uint64_t w = world(base);
    uint64_t a;
    if (!word_addr(w, word, &a)) return false;
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t stream = sp + 0x10, holder = sp + 0x80, wordp = sp + 0x90, flagsp = sp + 0x94, buf = sp + 0x100;
    std::memset(reinterpret_cast<void*>(stream), 0, layout::kWriterBytes);
    std::memset(reinterpret_cast<void*>(buf), 0, kMaxBytes);
    guest::call(c, base + layout::kWriterInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kWriterSet, stream, buf, 0, kMaxBytes, 0, sp);
    guest::wr<uint64_t>(holder, 0);
    guest::wr<uint64_t>(holder + 8, stream);
    guest::wr<uint32_t>(wordp, word);
    guest::wr<uint8_t>(flagsp, flags);
    guest::call(c, base + layout::kCellSerialize, w, holder, wordp, flagsp, 0, sp);
    const uint64_t n = guest::call(c, base + layout::kWriterUsed, stream, 0, 0, 0, 0, sp);
    if (n > kMaxBytes) return false;
    out->assign(reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + n);
    return true;
}

bool apply(::Ctx* c, uint64_t base, uint32_t word, uint8_t flags, const std::vector<uint8_t>& bytes, uint16_t* after) {
    const uint64_t w = world(base);
    uint64_t a;
    if (!word_addr(w, word, &a) || bytes.size() > kMaxBytes) return false;
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t stream = sp + 0x10, holder = sp + 0x80, cellp = sp + 0x90, flagsp = sp + 0x94, out = sp + 0x98, rec = sp + 0xa0;
    std::memset(reinterpret_cast<void*>(stream), 0, 0x200);
    if (!bytes.empty()) std::memcpy(reinterpret_cast<void*>(rec), bytes.data(), bytes.size());
    guest::wr<uint32_t>(cellp, word);
    guest::wr<uint8_t>(flagsp, flags);
    guest::wr<uint8_t>(out, 0);
    guest::call(c, base + layout::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamSet, stream, rec, 0, bytes.size(), 0, sp);
    guest::wr<uint64_t>(holder, stream);
    guest::wr<uint64_t>(holder + 8, 0);
    guest::call(c, base + layout::kCellApply, w, holder, cellp, flagsp, out, sp);
    guest::call(c, base + layout::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamFree, stream, 0, 0, 0, 0, sp);
    *after = guest::rd<uint16_t>(a);
    return true;
}

}  // namespace nxrt::games::pkp::world::cells
