// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: the objects (chairs, boxes, workbenches) the game's host code gave each player. The game never gives one back for a
// player who drops out, so this remembers what each seat holds and, when the seat empties, runs the game's own give-back message for each,
// then the game's own member departure for rooms and for things one player at a time can use. Game thread, except leaving() and moved().
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::reservations {

// After the game's receiver ran a player's message. accepted: what its reply said, or its result for a message without one.
void after_message(::Ctx* c, uint64_t base, unsigned slot, uint32_t type, uint64_t msg, bool accepted);
// The box at `cell` was closed, or the machine there used, with a request the server refused: the player's screen is gone, so it is free again. The game's own
// handler frees it first of all; a request stopped before that handler leaves it taken.
void box_refused(::Ctx* c, uint64_t base, unsigned slot, uint32_t cell);

// Another player than the one in `slot` has the object at `cell`, or a seat of it.
bool taken_by_other(unsigned slot, uint32_t cell);

// Whether a call for Drifloon is held: the member it is held for, -1 none. end_doll_call frees it, whoever holds it: only while no doll talk
// runs, as the game's own host leaves the call held when the player says no.
int doll_call(uint64_t base);
void end_doll_call(uint64_t base, const char* why);

void leaving(unsigned slot);                                 // any thread: the seat emptied; settled at the next frame
// Any thread: a player who stays was put down elsewhere. Its game frees its own copy of what it used, and the give-back it sends meanwhile
// is refused with its old stream. So what the seat holds is given back here, at the next frame; the player keeps its rooms.
void moved(unsigned slot);
void settle(::Ctx* c, uint64_t base);                        // every frame while the host session is up, before any message is run
void release_all(::Ctx* c, uint64_t base, const char* why);  // the stage is about to go down with players still here
void forget_all();                                           // the stage and its objects are gone

}  // namespace nxrt::games::pkp::world::server::reservations
