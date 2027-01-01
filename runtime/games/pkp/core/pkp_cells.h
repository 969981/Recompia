// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: a cell of the world's block grid. World units to cells: x and z (v + 102400) / 100, y v / 100.
#pragma once
#include <cstdint>

#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::cells {

constexpr uint64_t kCollisionMeta = M(0x36df706);   // u16[block id]: bit 0 = solid for the tool rays

// The block id of cell (x, y, z): 0 empty, not loaded or outside the world.
inline uint16_t block(uint64_t base, int x, int y, int z) {
    if (x < 0 || x > 2047 || z < 0 || z > 2047 || y < 0 || y > 127) return 0;
    const uint64_t world = guest::rd<uint64_t>(base + layout::kWorld);
    if (!world) return 0;
    const uint64_t map = guest::rd<uint64_t>(world + layout::kWorldChunkMap), cells = guest::rd<uint64_t>(world + layout::kWorldCells);
    if (!map || !cells) return 0;
    const uint16_t chunk = guest::rd<uint16_t>(map + static_cast<uint64_t>((x >> 5) + (z >> 5) * 64) * 2);
    if (chunk >= layout::kChunkSlots) return 0;
    const uint64_t at = static_cast<uint64_t>((x & 31) | ((z & 31) << 5) | (y << 10)) * 3;
    return guest::rd<uint16_t>(cells + chunk * layout::kChunkBytes + at) & 0x7ff;
}

// True when cell (x, y, z) holds a block that is solid for the tool rays.
inline bool solid(uint64_t base, int x, int y, int z) {
    const uint16_t id = block(base, x, y, z);
    return id != 0 && (guest::rd<uint16_t>(base + kCollisionMeta + 2ull * id) & 1);
}

}  // namespace nxrt::games::pkp::cells
