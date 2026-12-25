// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: which ordinary ability a stronger one belongs to. After a power-up meal the wheel keeps the ordinary ability,
// but the game casts another row of its move table, with actions of its own. What co-op decides about an ability it decides for the ordinary
// one, so each strength takes the same route. Both answers come from the game's own tables, so no list has to be kept here.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::moves {

void learn(::Ctx* c, uint64_t base);          // game thread, any number of times: reads the game's tables once they are there
uint32_t ordinary(uint32_t move);             // the ability on the wheel; the move itself when it is no stronger one
bool cuts(uint8_t hit);                       // a kind of hit made by Cut, of any strength
uint32_t ordinary_action(uint32_t action);    // the action the ordinary ability has; the action itself when it is no stronger one's
void note_cast(uint32_t move, uint32_t wheel);   // logs a move the game casts in place of the wheel's that no table explains

}  // namespace nxrt::games::pkp::world::terminal::moves
