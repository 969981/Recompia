// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world's cells as server and client use them (modding-docs world-server/gate0 G0.4, P4-NOTES.md P4b). A cell is
// 3 bytes: u16 (low 11 bits the block id, the bits above the "upper" bits such as water) and byte 2 (the part layer). Reads need no
// call. The server writes a cell out with the game's own cell serializer (layout::kCellSerialize: block, upper bits and the placed part
// anchored at the cell) and a client applies those bytes with the game's own cell apply (layout::kCellApply), which compares with the
// live cell and changes only a difference (block set, part added, removed or turned), as a Link Play member applies its host's cells.
// Game thread only (both call the guest).
#pragma once
#include <cstdint>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::cells {

inline constexpr int kMaxXZ = 2047, kMaxY = 127;
inline constexpr uint8_t kFlagRecord = 1;        // the serializer's record of the cell (block + anchored part)
inline constexpr uint8_t kFlagActivation = 2;    // native part ID + activation byte
inline constexpr size_t kMaxBytes = 0x40;        // what one cell's serialized flags 0..2 can take (0x1c + 3 + 4)
// World units: a cell is kCellUnits wide and x / z run from -kOriginXZ (the same mapping the server's pickup range checks use).
inline constexpr float kCellUnits = 100.0f, kOriginXZ = 102400.0f;
inline void center(int x, int y, int z, float out[3]) {
    out[0] = static_cast<float>(x) * kCellUnits - kOriginXZ + kCellUnits / 2;
    out[1] = static_cast<float>(y) * kCellUnits + kCellUnits / 2;
    out[2] = static_cast<float>(z) * kCellUnits - kOriginXZ + kCellUnits / 2;
}

// The game's receive-gate flag (layout::kSendGateFlag) raised on a Link Play visitor, as the game's own receive pump does: what a receiver
// changes is applied and not sent back. Does nothing on the server.
class ReceiveGate {
public:
    explicit ReceiveGate(uint64_t base);
    ~ReceiveGate();
    ReceiveGate(const ReceiveGate&) = delete;
    ReceiveGate& operator=(const ReceiveGate&) = delete;

private:
    uint64_t addr_ = 0;
    uint8_t prev_ = 0;
};

uint64_t world(uint64_t base);                              // the world, 0 before the game made it
uint64_t addr(uint64_t w, int x, int y, int z);             // the cell's 3 bytes, 0 outside the map or in an unloaded chunk
int chunk_slot(uint64_t w, int x, int z);                   // the chunk slot the map gives the column, -1 outside or unmapped
bool read(uint64_t w, int x, int y, int z, uint16_t* cell, uint8_t* b2);
// The cell's bytes for `flags` as the game's serializer writes them. False outside the map or in an unloaded chunk.
bool serialize(::Ctx* c, uint64_t base, uint32_t word, uint8_t flags, std::vector<uint8_t>* out);
// Those bytes applied through the game's cell apply. False when the cell is not loaded or bytes exceed kMaxBytes;
// *after is the cell's u16 afterwards, and *deferred (optional) receives the native leaf's out byte (1 when deferred).
// On a Link Play visitor, brackets only kCellApply with the native receive-gate flag (layout::kSendGateFlag).
bool apply(::Ctx* c, uint64_t base, uint32_t word, uint8_t flags, const std::vector<uint8_t>& bytes, uint16_t* after,
           uint8_t* deferred = nullptr);

// The state of the placed object at the cell, as the object itself writes it: u16 its type, then the bytes. Empty when there is no such
// object, or none that has a state.
std::vector<uint8_t> object_state(::Ctx* c, uint64_t base, uint32_t word);
// Those bytes read by the object at the cell here, as a Link Play visitor's object reads its host's. False when no object of that type
// is there (yet).
bool apply_object(::Ctx* c, uint64_t base, uint32_t word, const std::vector<uint8_t>& state);

// The loaded 32 x 32 columns of the map, as (x >> 5) + (z >> 5) * 64: the same number on every machine (a chunk slot is not).
void loaded_columns(uint64_t w, std::vector<uint16_t>* out);

}  // namespace nxrt::games::pkp::world::cells
