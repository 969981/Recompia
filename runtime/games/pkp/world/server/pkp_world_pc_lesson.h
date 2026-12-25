// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story's lessons at the computer. In a lesson the computer's menu has one entry left, the challenges or the shop, and the
// story goes on when it is opened. The menu is in the players' games and the story here, so four things pass between them:
// - which entry is left: every player's menu has it for as long as the story waits for that entry, also for who comes later and after a
//   restart. It is asked of the story itself, by its own condition. The first player who opens the entry ends the lesson for everyone.
// - that the entry was opened: a notice like the others (pkp_world_story_notices.h).
// - whether a player has the menu open, which the story asks before some of its steps. It holds when it holds for anyone.
// - that a player used the computer, which one quest asks for. The game tells its quests at the press, so the server does when the menu opens.
// The game's own lock on the server's menu is taken off at once: nobody can open that menu, and the world does not save while it is on.
// Game thread only, but for seat.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::pc_lesson {

void install(HookSet& hooks, uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);
// Main thread: this seat's player has the computer's menu open.
void seat(unsigned slot, bool menu);
// Any thread: whether this seat's player currently has the computer's menu open.
bool in_menu(unsigned slot);

}  // namespace nxrt::games::pkp::world::server::pc_lesson
