// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: fallen fruit and hand-picked plants, the rows of the game's own list and the game's own event about them. The host's
// writer makes the event, the visitor's reader creates, drops or removes the fruit at the same row. Items dropped from a bag are another list
// (pkp_world_drops). Game thread only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::world_items {

inline constexpr uint8_t kCreate = 1, kState = 2;   // the event's parts, as the game numbers them

bool alive(uint64_t base, uint32_t row);
bool leaving(uint64_t base, uint32_t row);          // the game is taking it out of the list, or this player's own pick-up runs
uint16_t item(uint64_t base, uint32_t row);
uint8_t taker(uint64_t base, uint32_t row);         // member index, 0xff: nobody

// Empty when the list is there and every row in use points at its own place in it; else what is wrong.
std::string check(uint64_t base);

// Rows in use and not leaving, with a hash over row, object and place: two games with the same line hold the same fruit.
struct Summary {
    unsigned rows = 0;
    uint32_t hash = 0;
    bool operator==(const Summary&) const = default;
};
Summary summary(uint64_t base);

bool write_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, std::vector<uint8_t>* out);
bool read_event(::Ctx* c, uint64_t base, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes);

// The event's record for a row that is empty: gone, no taker, no flying item. The game's reader then takes the row out quietly.
std::vector<uint8_t> gone_record();
bool is_create(uint8_t parts, const std::vector<uint8_t>& bytes);
bool is_gone(uint8_t parts, const std::vector<uint8_t>& bytes);
// Whether the row here holds the fruit a create describes.
bool same_fruit(uint64_t base, uint32_t row, const std::vector<uint8_t>& create);

}  // namespace nxrt::games::pkp::world::world_items
