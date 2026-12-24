// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: rugs, mats and posters. They lie on a floor or hang on a wall and are not placed parts: the game has a list of its own
// for them and an event of its own about each row. The host's writer makes it, the visitor's reader puts the row in or takes it out. Game
// thread only.
#pragma once
#include <cstdint>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::covers {

uint16_t object(uint64_t base, uint32_t row);                 // what lies there, 0: the row is empty
bool any_at(uint64_t base, int x, int y, int z);              // whether one was laid down or hung up at this cell
uint16_t object_in(const std::vector<uint8_t>& bytes);        // what the event's record says, 0: gone
bool write_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, std::vector<uint8_t>* out);
bool read_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes);

// Rows in use, with a hash over row, place, turn, object and colours: two games with the same line show the same rugs and posters.
struct Summary {
    unsigned rows = 0;
    uint32_t hash = 0;
    bool operator==(const Summary&) const = default;
};
Summary summary(uint64_t base);

}  // namespace nxrt::games::pkp::world::covers
