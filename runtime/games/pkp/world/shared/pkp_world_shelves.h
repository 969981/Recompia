// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: things that stand inside a shelf, new in game 3.0.0. The game has a list of its own for them and an event of its own about
// each row. The host's writer makes it, the visitor's reader puts the row in or takes it out. The save's rows are the reader's to write: were they
// shared as bytes too, the reader would take the thing for one that is already there and never make it. Game thread only.
#pragma once
#include <cstdint>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::shelves {

uint16_t item(uint64_t base, uint32_t row);                   // what stands there, 0: the row is empty
uint16_t item_in(const std::vector<uint8_t>& bytes);          // what the event's record says, 0: gone
bool write_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, std::vector<uint8_t>* out);
bool read_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes);

// Rows in use, with a hash over row, item, place and turn: two games with the same line show the same things in shelves.
struct Summary {
    unsigned rows = 0;
    uint32_t hash = 0;
    bool operator==(const Summary&) const = default;
};
Summary summary(uint64_t base);

}  // namespace nxrt::games::pkp::world::shelves
