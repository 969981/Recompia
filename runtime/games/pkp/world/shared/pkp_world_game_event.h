// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the bytes of one of the game's own host events, made by the game's writer and applied by the game's reader. Both take
// (list, row, stream pair {reader, writer}, pointer to the parts as bits). An event may have several, run in order on the same bytes.
// Game thread only.
#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::game_event {

struct Call {
    uint64_t fn = 0;     // main image offset
    uint64_t list = 0;   // guest address
    bool takes_row = true;   // false: the event has one row and the function no argument for it
};

inline constexpr size_t kMaxBytes = 1024;

bool write(::Ctx* c, uint64_t base, std::initializer_list<Call> writers, uint16_t row, uint8_t parts, std::vector<uint8_t>* out);
bool read(::Ctx* c, uint64_t base, std::initializer_list<Call> readers, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes);

}  // namespace nxrt::games::pkp::world::game_event
