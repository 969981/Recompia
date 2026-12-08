// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the world objects the player presses (modding-docs world-server/P6-NOTES.md P6c). Their menus (the PC, storage, the
// workbench) open on the client with the game's own per-frame code; what they commit is cut by menu_cuts.h or sent as an outcome
// (outcomes.h). This module only logs: every press (object, its vtable and handler, the comfort tally's pass flag, which the PC's
// open waits on: logic_off.h), and a PC's open after a press, or a warning when it still waits kWatchFrames later.
// Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::client::objects {

inline constexpr int kWatchFrames = 600;

void install(HookSet& hooks, uint64_t base);
void remove();
void game_frame(bool stage_up);

}  // namespace nxrt::games::pkp::world::client::objects
