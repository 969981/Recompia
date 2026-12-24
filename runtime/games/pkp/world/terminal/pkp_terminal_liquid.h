// SPDX-License-Identifier: GPL-3.0-or-later
// contextual liquid uptake and release on the visitor. The game's own cell writer runs its visitor arm for the two liquid origins,
// and the ChangeBlock message it builds goes to the server, whose game receives it as it would from any visitor. The writer's visitor
// cuts stop every local commit, as for every other visitor writer call; the changed cell comes back with the world.
// The transformed writer entry calls pkp_liquid_begin (when pkp_break_writer refused a visitor call) and pkp_liquid_end on every return.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::liquid {

// Records the module base (wall::install).
void install(uint64_t base);

// Writer entry, before any decision: logs the inputs of a liquid-origin writer call, its live cell and reach (rate-limited).
void log_writer(const ::Ctx* c);

// Observation of the writer's online query and visitor check for an admitted liquid call. True if the call is the admitted liquid
// writer's (the caller then returns without its own handling). Neither changes a register: the native results stand.
bool observe_online(const ::Ctx* c);
bool observe_visitor(const ::Ctx* c);

// The native sender, while a liquid call is admitted on this context: true means the caller must not send. A message that matches the
// admitted writer frame is sent to the server, inside the liquid outbound scope, when live terrain is on. Anything else is not sent.
bool capture(const ::Ctx* c);

}  // namespace nxrt::games::pkp::world::terminal::liquid
