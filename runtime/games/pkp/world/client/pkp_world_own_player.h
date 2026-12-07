// SPDX-License-Identifier: GPL-3.0-or-later
// World client: this player's own body (modding-docs world-server/gate0 G0.6-RUNTIME.md). A client's own player stays in PM slot 0 (input,
// camera and HUD follow slot 0) but carries the member index the server gave it (the welcome's slot), so its actor id is the one the
// server knows it by: once each stage is up and settled, slot 0 is made again with that member index where it stood. Member 0 (a 4th
// player, in the server's own body) is what the game made already. Game thread.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::client::own_player {

inline constexpr double kSettleSeconds = 1.0;   // after the stage comes up, before slot 0 is made again

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up, int member);   // member: the welcome's slot, -1 before the welcome

}  // namespace nxrt::games::pkp::world::client::own_player
