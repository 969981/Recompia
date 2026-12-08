// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world's cells as server and client use them (modding-docs world-server/gate0 G0.4, P4-NOTES.md). A cell is 3
// bytes: u16 (low 11 bits the block id, the bits above the "upper" bits such as water) and byte 2 (the part layer). Reads need no call;
// apply() writes one cell through the game's own replication leaf (layout::kCellApply), which compares with the live cell and changes
// only a difference, as a Link Play member applies the host's cells. Game thread only (apply calls the guest).
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::cells {

inline constexpr int kMaxXZ = 2047, kMaxY = 127;

uint64_t world(uint64_t base);                              // the world, 0 before the game made it
uint64_t addr(uint64_t w, int x, int y, int z);             // the cell's 3 bytes, 0 outside the map or in an unloaded chunk
bool read(uint64_t w, int x, int y, int z, uint16_t* cell, uint8_t* b2);
// The cell set to (block id, upper bits) through the leaf. False when it is not loaded; *after the cell's u16 afterwards.
bool apply(::Ctx* c, uint64_t base, int x, int y, int z, uint16_t cell, uint16_t* after);

}  // namespace nxrt::games::pkp::world::cells
