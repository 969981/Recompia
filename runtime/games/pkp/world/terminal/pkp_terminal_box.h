// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the storage box open on this player's screen. The game's own box screen, in its own online play too, moves
// items in this game's copy of the box and of the bag at once and sends both to the host when the box closes. So while that screen is up
// the write wall lets the game write exactly these slots, and this module keeps the server's version of them: every way an edit can end
// without the server accepting it puts that version back. So does a yes: the server sends only what is different from before, and what it
// took out again at once, such as materials that are used up as they are handed in, was never different there. The screens of a building kit
// and of the story's materials drop move their materials the same way.
#pragma once
#include <cstddef>
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::box {

void install(uint64_t base);
void reset();

// Game thread, once per frame, right after the server's shared data was applied: finds the open box's slots. True when they differ from
// the server's, so the player changed the box and nothing was sent for it yet.
bool update(::Ctx* c);
void restore(const char* why);   // game thread: the server's version of the slots again
void accepted();                 // game thread: the server took the closed box: its version again, the edit comes with its next changes
void settled();                  // game thread: the box is closed and its request answered; stop following it

bool may_write(uint64_t save_off);         // the write wall, any thread: a slot of the box on the screen, or of the bag beside it
bool unsent_edit(uint32_t at, size_t n);   // game thread: these shared bytes belong to a box being edited

}  // namespace nxrt::games::pkp::world::terminal::box
