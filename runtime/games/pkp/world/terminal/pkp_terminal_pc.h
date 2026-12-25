// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: a log of how the PC opens, and the end of a hold a story scene put on it.
// A press on the PC takes the controls at once. The PC's own frame opens the menu when the start sound is over and the area has a level;
// until then it waits, and the game has no limit for that. One line tells the press, one the menu, and one a wait of more than
// kLongWaitSeconds with everything the PC looks at. After kOpenDeadlineSeconds the PC is closed and the player has the controls again.
// The press can be what a scene waited for. In solo the PC then does not open. Here the server's story answers later, so the PC is already
// opening or open: it is closed when the scene starts.
// A scene can open the PC held: it is there to be seen and takes no buttons until the scene lets go. A scene cut short never does.
// In a lesson of the server's story the menu has one entry left and does not close until that is opened. The lock is the game's own; the
// server says when it is on (server/pkp_world_pc_lesson.h).
// Threads: stop() on the main thread, in_menu() on any, everything else on the game thread.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::pc {

inline constexpr double kLongWaitSeconds = 3.0;
inline constexpr double kOpenDeadlineSeconds = 10.0;

void install(HookSet& hooks, uint64_t base);
void game_frame(::Ctx* c, bool stage_up);
void stop();
// The menu is open.
bool in_menu();
// The entries a lesson leaves in the menu, proto::kLesson bits; 0 = no lesson.
void lesson(uint8_t entries);
// Game thread, the scene is over: a PC it still holds is the player's, to use and to close.
void let_go(::Ctx* c);
// Game thread, a talk or scene starts for this player: an open PC closes (unless a lesson expects it), as the game closes it.
void make_way(::Ctx* c);

struct State {
    bool found = false;
    uint8_t waiting = 0, menu = 0, held = 0;
};
State state();
void log_command(uint32_t talk, uint32_t command, uint32_t seq, uint8_t seat, uint32_t open_arg, uint32_t held_arg, State before);

}  // namespace nxrt::games::pkp::world::terminal::pc
