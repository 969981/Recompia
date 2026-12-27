// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: who meets the creature that waits in shaking grass. The game's receiver gives the row to the first who asks; the
// scene is a talk (pkp_world_talks.h). Game thread only.
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp::world::server::arrival {

struct Held {
    unsigned slot = 0;
    int row = -1;
    uint16_t creature = 0;
    bool friend_before = false;   // the scene ran, and the creature was somebody's friend before it (friend_of_any)
};

uint8_t holder(uint64_t base, int row);      // the seat that has the row, 0xff nobody
uint16_t creature(uint64_t base, int row);   // who waits there, 0 nobody
bool friend_of_any(::Ctx* c, uint64_t base, uint16_t creature);
// For the log: "home type T, habitat or house H, stage S" of the creature as the save has it.
std::string home_text(uint64_t base, uint16_t creature);
// The scene is over, or never began: the game's own way back. A scene that ended well has used the row up, and it may already be another
// arrival's, so only the seat that still has it gives it back. The line says whether the creature is in the world now.
// A friend who came out of the grass without a home is settled here (#1620): the game's step for that belongs to the end of a befriending,
// which a friend does not go through again, so it would wait in the grass at every start.
void give_back(::Ctx* c, uint64_t base, const Held& h);

}  // namespace nxrt::games::pkp::world::server::arrival
