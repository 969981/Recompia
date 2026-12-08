// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: past the title with no press, on the server (nobody is there to press) and on a client (its save is the server's
// world, given before the boot load). The save load sequence polls the title's result getter every frame once the save is loaded and the
// title waits for a press; an entry hook there writes "continue" into the title object (modding-docs coop-v2/P0-RE.md P0RE-9, run
// P0RE-9 verified the write), and clears the save's "did not disconnect correctly" mark in memory (the world's saves are written by
// this process, never online). A save whose player name still needs the name entry is left at the title (logged).
#pragma once
#include <cstdint>

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::title {

void install(HookSet& hooks, uint64_t base, const char* who);   // who: "server" / "client", for the log
void hold();    // from now on the title waits for the player's own press (a client that left its server; any thread)
void reset();

}  // namespace nxrt::games::pkp::world::title
