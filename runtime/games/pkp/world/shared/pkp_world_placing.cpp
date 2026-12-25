// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: what a bag item places and the placed parts (pkp_world_placing.h).
#include "world/shared/pkp_world_placing.h"

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_cells.h"

namespace nxrt::games::pkp::world::placing {
namespace {

namespace L = layout;

uint64_t got(uint64_t base, uint64_t entry) { return guest::deref(base + entry); }   // the global the GOT entry points at

}  // namespace

ItemPlaces item_places(::Ctx* c, uint64_t base, uint32_t item_id) {
    ItemPlaces p;
    const uint64_t rec = items::record(c, base, item_id & items::kIdMask);
    if (!rec || !guest::ok(rec + L::kItemKindByte, 1)) return p;
    p.kind = guest::rd<uint8_t>(rec + L::kItemKindByte);
    if (p.kind == L::kItemKindBlock) p.block = guest::rd<uint16_t>(rec + L::kItemBlockId);
    return p;
}

uint64_t part_at(uint64_t base, int x, int y, int z, bool anchored_here) {
    const uint64_t w = cells::world(base);
    if (!w || x < 0 || x > cells::kMaxXZ || z < 0 || z > cells::kMaxXZ || y < 0 || y > cells::kMaxY) return 0;
    const uint64_t map = guest::rd<uint64_t>(w + L::kWorldChunkMap);
    if (!guest::ok(map, 0x2000)) return 0;
    const uint64_t chunk = guest::rd<uint16_t>(map + static_cast<uint64_t>((x >> 5) + (z >> 5) * 64) * 2);
    if (chunk >= L::kChunkSlots) return 0;
    const uint64_t local = static_cast<uint64_t>((y << 10) | ((z & 31) << 5) | (x & 31));
    const uint64_t handles = guest::rd<uint64_t>(got(base, L::kPartHandlesGot));
    const uint64_t layer = guest::rd<uint64_t>(w + chunk * L::kPartLayerStride + L::kPartLayer);
    if (!handles || !layer || !guest::ok(handles + (local + chunk * 0x20000) * 2, 2) || !guest::ok(layer + local * 3 + 2, 1)) return 0;
    const uint32_t h = guest::rd<uint16_t>(handles + (local + chunk * 0x20000) * 2) |
                       (static_cast<uint32_t>(guest::rd<uint8_t>(layer + local * 3 + 2) & 0xf) << 16);
    const uint64_t pool = guest::rd<uint64_t>(w + L::kPartPool);
    if (!pool || h - 1 >= 0xc7fff || h >= guest::rd<uint32_t>(pool + L::kPartPoolCap)) return 0;
    const uint64_t recs = guest::rd<uint64_t>(got(base, L::kPartRecordsGot));
    const uint64_t rec = recs + static_cast<uint64_t>(guest::rd<uint32_t>(pool + h * 4ull + L::kPartPoolIndex)) * 0x10;
    if (!recs || !guest::ok(rec, 0x10)) return 0;
    if (anchored_here) {
        const uint32_t v = guest::rd<uint32_t>(rec + 4);
        if (((v >> 13) & 0x1f) != static_cast<uint32_t>(x & 31) || ((v >> 25) & 0x1f) != static_cast<uint32_t>(z & 31) ||
            ((v >> 18) & 0x7f) != static_cast<uint32_t>(y))
            return 0;
    }
    return rec;
}

bool anchored_parts(uint64_t base, int cx, int cz, std::vector<Anchored>* out) {
    out->clear();
    const uint64_t w = cells::world(base);
    const int slot = cells::chunk_slot(w, cx * 32, cz * 32);
    const uint64_t handles = slot < 0 ? 0 : guest::rd<uint64_t>(got(base, L::kPartHandlesGot));
    const uint64_t layer = slot < 0 ? 0 : guest::rd<uint64_t>(w + static_cast<uint64_t>(slot) * L::kPartLayerStride + L::kPartLayer);
    constexpr uint64_t kCells = 0x20000;
    const uint64_t low = handles + static_cast<uint64_t>(slot) * kCells * 2;
    if (!handles || !layer || !guest::ok(low, kCells * 2) || !guest::ok(layer, kCells * 3)) return false;
    const uint64_t pool = guest::rd<uint64_t>(w + L::kPartPool), recs = guest::rd<uint64_t>(got(base, L::kPartRecordsGot));
    if (!pool || !recs) return true;   // as part_at: no part anywhere
    const uint32_t cap = guest::rd<uint32_t>(pool + L::kPartPoolCap);
    // As part_at(anchored_here) for each cell. A column can hold a part in nearly every cell, so what does not change between cells is
    // looked up once, and the memory check, which takes locks, is asked once per page.
    uint64_t checked = 0;
    for (uint32_t i = 0; i < kCells; ++i) {
        const uint32_t h = guest::rd<uint16_t>(low + i * 2ull) | (static_cast<uint32_t>(guest::rd<uint8_t>(layer + i * 3ull + 2) & 0xf) << 16);
        if (h - 1 >= 0xc7fff || h >= cap) continue;
        const uint64_t rec = recs + static_cast<uint64_t>(guest::rd<uint32_t>(pool + h * 4ull + L::kPartPoolIndex)) * 0x10;
        const uint64_t page = rec >> 12;
        if (page != checked || (rec + 0xf) >> 12 != page) {
            if (!guest::ok(rec, 0x10)) continue;
            checked = page;
        }
        const int x = cx * 32 + static_cast<int>(i & 31), y = static_cast<int>(i >> 10), z = cz * 32 + static_cast<int>(i >> 5 & 31);
        const uint32_t v = guest::rd<uint32_t>(rec + 4);
        if (((v >> 13) & 0x1f) != static_cast<uint32_t>(x & 31) || ((v >> 25) & 0x1f) != static_cast<uint32_t>(z & 31) ||
            ((v >> 18) & 0x7f) != static_cast<uint32_t>(y))
            continue;
        out->push_back({static_cast<uint32_t>(x) | static_cast<uint32_t>(y) << 12 | static_cast<uint32_t>(z) << 20, v,
                        static_cast<uint8_t>(guest::rd<uint32_t>(rec + L::kPartActivationWord) >> 31)});
    }
    return true;
}

uint16_t part_id(uint64_t rec) { return rec ? static_cast<uint16_t>(guest::rd<uint32_t>(rec + 4) & 0xfff) : 0; }

bool part_anchor(::Ctx* c, uint64_t base, uint64_t rec, int16_t out[3]) {
    if (!rec) return false;
    const uint64_t sp = guest::scratch(c, 0x100);
    const uint64_t pos = sp + 0x40;
    guest::wr<uint64_t>(pos, 0);
    guest::call(c, base + L::kPartAnchor, rec, pos, 0, 0, 0, sp);
    for (int k = 0; k < 3; ++k) out[k] = static_cast<int16_t>(guest::rd<uint16_t>(pos + 2 * k));
    return true;
}

uint32_t part_item(::Ctx* c, uint64_t base, uint16_t part) {
    if (!part) return 0;
    return static_cast<uint32_t>(guest::call(c, base + L::kPartItem, part, 0, 0, 0, 0, guest::scratch(c, 0x100))) & 0xffff;
}

const char* why_not(::Ctx* c, uint64_t base, uint16_t part, int x, int y, int z, uint8_t facing) {
    if (!part) return "the cell's own block does not fit here";
    if (part_at(base, x, y, z, false)) return "another part covers the cell";
    if (!L::kPartFits) return "not known on this game version";
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t rec = sp + 0x100, look = sp + 0x140;
    for (uint64_t i = 0; i < 0x20; i += 8) guest::wr<uint64_t>(rec + i, 0);
    for (uint64_t i = 0; i < L::kPartFitsLook; i += 4) guest::wr<uint32_t>(look + i, 0);
    guest::wr<uint16_t>(rec, part);
    guest::wr<uint16_t>(rec + 2, static_cast<uint16_t>(x));
    guest::wr<uint16_t>(rec + 4, static_cast<uint16_t>(y));
    guest::wr<uint16_t>(rec + 6, static_cast<uint16_t>(z));
    guest::wr<uint8_t>(rec + L::kPartFitsFacing, facing);
    guest::wr<uint16_t>(look + L::kPartFitsFlags, L::kPartFitsFromRecord);
    switch (static_cast<uint32_t>(guest::call(c, base + L::kPartFits, cells::world(base), rec, look, 0, 0, sp))) {
        case 0: return "there is room, but the game has no free object for it";
        case 1: return "it would reach above the top of the world";
        case 2: return "too many parts in the world";
        case 9: return "something still stands in its place";
        case 0xb: return "a cell under it is not loaded or has no ground";
        default: return "the game's check says no";
    }
}

float reach_distance2(const float body[3], int x, int y, int z) {
    float at[3];
    cells::center(x, y, z, at);
    const float dx = at[0] - body[0], dy = at[1] - body[1], dz = at[2] - body[2];
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace nxrt::games::pkp::world::placing
