// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' bodies in the server's game (modding-docs world-server/gate0 G0.1-RUNTIME.md). A player seated in PM slot
// 1..3 gets a player made in that slot with member index = the slot (spawn, init mode cleared, a look, warped beside slot 0); a freed
// seat's player is removed. PM slot 0 is the server's own body: a 4th player takes it as it is, and it stays as an idle body when that
// player leaves (no spawn, no removal). Every area load wipes slots 1..3 (0x288480, G0.1-STATIC 2), so seated slots are made again each
// time the stage comes up (logged as a respawn).
// seat() on the main thread (the session layer), game_frame() on the game thread.
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp::world::server::bodies {

void start(uint64_t base);
void stop();
void seat(unsigned pm_slot, bool taken, const std::string& who);
void game_frame(::Ctx* c, bool stage_up);   // stage_up: players::world_up this frame

}  // namespace nxrt::games::pkp::world::server::bodies
