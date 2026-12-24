// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the creatures that follow players come along to another area. The game has this for its own player only: a small table in
// the save names the followers, and the arrival sets each one beside that player. The host session, which knows the players' followers,
// is closed during a move. So: pack() notes them while the session still runs, the table is filled right before the game's own arrival,
// which brings the creatures, and each player's are handed over once that player stands there: the game's own invite puts a creature on the
// player's list, and the leader the arrival gave it, the save's own player, is changed to that player. One nobody takes over is let go.
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp::world::server::follower_carry {

void reset(uint64_t base);
// Game thread.
void pack(::Ctx* c);                       // just before the session closes for an area move
void game_frame(::Ctx* c, bool stage_up);
bool holds(::Ctx* c, uint16_t creature);   // on its way to a player: not to be let go
// Any thread.
void player_here(unsigned slot);           // the player stands in the area
void player_gone(unsigned slot);
void stayed();                             // the move did not happen: everyone still stands where they were

}  // namespace nxrt::games::pkp::world::server::follower_carry
