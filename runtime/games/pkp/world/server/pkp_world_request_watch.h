// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a watch on what decides whether the game offers an ordinary creature request. Logs only: nothing here
// changes the timer, the mode or a scene. The game's own daily routine (layout::kDailyRoutine) waits a full hour, then runs one step a
// frame; it stands still while the server's own player is in any mode but normal play, and a scene that puts that player on a rest
// object opens such a mode. Logged: every change of that player's mode stack; every rest command a script runs, step by step, with its
// scene; once a minute the routine's state, timer and open requests; and each state change with what it means.
// Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::request_watch {

inline constexpr double kStatusSeconds = 60.0;

void install(HookSet& hooks, uint64_t base);
void stop();
// Before mode_stack::game_frame, so the game's own mode word is seen before the server fills an empty one in.
void game_frame(bool stage_up, double now);

}  // namespace nxrt::games::pkp::world::server::request_watch
