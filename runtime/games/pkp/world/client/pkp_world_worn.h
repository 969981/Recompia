// SPDX-License-Identifier: GPL-3.0-or-later
// Client: when a creature is drawn with what it wears. The world's record of it changes as soon as the player gives the accessory away, but
// the game draws it only later, at the moment of the animation in which the creature puts it on. Only the server's game plays that, so a
// changed record waits here for the server's word (MomentType::Looks).
// Game thread only.
#pragma once
#include <cstddef>
#include <cstdint>

namespace nxrt::games::pkp::world::client::worn {

void start(uint64_t base);
void stop();
void world_up();                            // the snapshot's world is in: every creature is drawn from its record
void written(uint32_t at, size_t n, bool at_once);   // the save bytes root + [at, at + n) were written. at_once: a catch-up, nothing to wait for
void on_server(uint32_t chara);             // the server's creature has it on now
void game_frame();

}  // namespace nxrt::games::pkp::world::client::worn
