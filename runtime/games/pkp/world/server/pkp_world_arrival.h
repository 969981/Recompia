// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: who meets the creature that waits in shaking grass. The game's receiver gives the row to the first who asks; the
// scene is a talk (pkp_world_talks.h). Game thread only.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::arrival {

struct Held {
    unsigned slot = 0;
    int row = -1;
    uint16_t creature = 0;
};

uint8_t holder(uint64_t base, int row);      // the seat that has the row, 0xff nobody
uint16_t creature(uint64_t base, int row);   // who waits there, 0 nobody
// The scene is over, or never began: the game's own way back. A scene that ended well has used the row up, and it may already be another
// arrival's, so only the seat that still has it gives it back. The line says whether the creature is in the world now.
void give_back(::Ctx* c, uint64_t base, const Held& h);

}  // namespace nxrt::games::pkp::world::server::arrival
