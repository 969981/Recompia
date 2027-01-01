// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: this player's own name and look. The game's own screens choose them, the server's record keeps them.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::character {

void begin(uint8_t welcome_flags);          // at the join, and again when that changes before the world is up: what this player still has to choose (proto::kWelcomeAsk*)
// Game thread, every frame: a look confirmed in the game's own look editor (any mirror) goes to the server, which shows it to everyone.
// A new player gets that editor once, when it stands in the world for the first time.
void game_frame(::Ctx* c, uint64_t base, bool stage_up);
void interrupted();                         // game thread: a trip cancels the editor; a new player gets it again in the new area
bool choosing();                            // any thread: this player is new and its look is not confirmed yet (proto::kPosChoosing)
bool may_write(uint64_t save_off);          // the write wall, any thread: this player's own look, or the session's member table
std::vector<proto::Character> take();       // chosen since the last call, for the server; main thread
void stop();

}  // namespace nxrt::games::pkp::world::terminal::character
