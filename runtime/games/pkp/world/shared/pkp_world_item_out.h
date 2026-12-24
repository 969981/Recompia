// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the bag item a player has selected, and whether it is held out in the hand. A creature offers its work by it ("Make
// me some lumber" with a log in hand), and many of the game's talk conditions read it. Only the player's own game knows it, so the ask for
// a talk carries it and the server's game sees it while that player's talk runs. Game thread only.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::world::item_out {

inline constexpr uint16_t kNoPlace = 0xffff;   // nothing selected
inline constexpr uint8_t kNoPlaceSent = 0xff;  // the same in the ask, whose place is a byte

// The game's own fields.
struct Hand {
    uint8_t out = 0;             // not 0: held out
    uint16_t place = kNoPlace;   // the bag place under the player's cursor
};
bool read(uint64_t base, uint64_t body, Hand* h);
void write(uint64_t base, uint64_t body, const Hand& h);

}  // namespace nxrt::games::pkp::world::item_out
