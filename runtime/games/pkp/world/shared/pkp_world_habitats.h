// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: shaking grass (where a new creature waits), habitats, daily finds, buried items and rugs and posters
// (their list is pkp_world_covers): the rows of the game's lists and its own event about each. The host's writers make it, the visitor's
// readers put the row in: the grass shakes, the habitat is there and, when it is new, the game shows the discovery to a player who stands at it
// and leaves its mark for one who does not. A find glows until it is taken, the block with a buried item until it is dug up.
// Game 3.0.0 adds things inside shelves (pkp_world_shelves) and the photo contest, whose rows here are the parts of its one record.
// So does the event the Pokemon Center is decorated for.
// Rooms of buildings go the same way, the wallpaper inside them is in the house's record and comes with the shared state: a visitor's game makes the room of a finished building only when the host's event about it comes.
// Game thread only.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/pkp_layout.h"

struct Ctx;

namespace nxrt::games::pkp::world::habitats {

inline constexpr uint8_t kLive = 1, kQuiet = 3;   // the event's parts: it happened now, or it was there before this player came

uint32_t rows(uint8_t event);                     // 0: not one of these
const char* name(uint8_t event);                  // for the log
bool ready(uint64_t base);                        // the lists are there
bool write_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, uint8_t parts, std::vector<uint8_t>* out);
bool read_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes);

// A daily find in the game's table, and its row in the save. 0: not there.
uint64_t find(uint64_t base, uint32_t row);
uint64_t find_save(uint64_t base, uint32_t row);
bool find_there(uint64_t base, uint32_t row);   // the row has a find, as the game's own event writer asks

uint32_t center_look(uint64_t base);            // the event the Pokemon Center is decorated for, 0 none

// The room this game's player is in, 0 none, and the papers its record has. show_papers: the room takes them over if it shows others.
struct Papers {
    uint32_t room = 0;
    std::array<uint16_t, layout::kRoomPapers> on{};
    bool operator==(const Papers&) const = default;
};
Papers papers_here(uint64_t base);
bool show_papers(::Ctx* c, uint64_t base, const Papers& want, bool* changed);   // false: the room is not there yet

uint32_t rooms(uint64_t base);                  // how many are there
bool has_room(uint64_t base, uint32_t building);

// Rows in use, with a hash over what they are and where: two games with the same line have the same habitats, shaking grass and finds.
struct Summary {
    unsigned habitats = 0, arrivals = 0, finds = 0, shown = 0;   // shown: the finds a player can see and take, not in the hash
    unsigned buried = 0, glowing = 0, spots = 0;                 // buried items, those that glow now, story dig spots of this area; not in the hash
    uint32_t hash = 0;
    bool operator==(const Summary&) const = default;
};
Summary summary(uint64_t base);
std::vector<uint8_t> handcar_rows(uint64_t base);   // the game's rows of rides as they are, to tell whether a request changed one

// For the log: who waits in a row of shaking grass, and the placed habitat it names with its cell. creature 0: nobody.
struct Arrival {
    uint32_t habitat = 0;
    uint16_t creature = 0, cell[3] = {};
    float at[3] = {};                            // where it is in the world; zero where the row's position is not read
    uint8_t marks[3] = {};                       // the row's marks (kArrivalMarkA..C); zero where they are not read
    bool operator==(const Arrival&) const = default;
};
Arrival arrival(uint64_t base, uint32_t row);

// For the log: a daily find's item and cell. item 0: the row is empty.
struct Find {
    uint16_t item = 0, cell[3] = {};
};
Find daily_find(uint64_t base, uint32_t row);

// For the log: a buried item's cell, whether it is still there, and whether its block glows now.
struct Buried {
    bool there = false, glows = false, relic = false, started = false;
    uint16_t cell[3] = {};
    bool operator==(const Buried&) const = default;
};
Buried buried_item(uint64_t base, uint32_t row);

// Clears story dig spots whose found bit is already set in the shared save, ending their glow. Bit (id - 1) set for each spot cleared.
uint32_t clear_found_spots(::Ctx* c, uint64_t base);

}  // namespace nxrt::games::pkp::world::habitats
