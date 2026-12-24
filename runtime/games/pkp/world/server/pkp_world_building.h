// SPDX-License-Identifier: GPL-3.0-or-later
// World server: building kits and construction tracking (H6).
#pragma once
#include <cstdint>
#include <string>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::building {

void start(uint64_t main_base);

// The game builds a kit house row by row in its own construction step, and takes the step in one of two ways. With a session open each step
// puts down its own row. Without one, a step whose time is already over puts down nothing, because the last step then puts down the whole
// house. After a load the server runs a few frames before its session opens: steps on both sides of that moment lost the rows in between.
// The construction step therefore waits until the session is open. It reads its progress from the clock, so the wait costs no building time worth mentioning.
void install(HookSet& hooks, uint64_t main_base);
void stop();

// The game reserved the object at this cell for a player who pressed it. If it is a kit or a building with a record, the server's record loses
// its "not opened yet" mark, as the press does in the player's own game. Anything else at the cell: nothing.
void granted(uint64_t base, unsigned slot, uint32_t cell);

// A player's kit screen asks for creatures to do the work, or lets them go, before the game's own host code decides; then what it said.
void job_asked(unsigned slot, uint64_t msg);
void job_answered(unsigned slot, uint64_t msg, bool accepted);

// The closing request of the kit at this cell was refused. Its player's game already shows the state it asked for, and the game sends a state
// only when it sets one: the game's own setter with the state the building has. No kit at the cell: nothing.
// A start is two requests: the job, then the closing one with the materials. If only the job got its yes, the creatures are let go again.
void closing_refused(::Ctx* c, uint64_t base, unsigned slot, uint32_t cell);
// The closing request got its yes: the game started the work, or let the creatures go itself.
void closing_accepted(uint32_t cell);

// Called once per game frame on the server: logs every build record state/step/worker change, and ends a start whose closing request never came.
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::server::building
