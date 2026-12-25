// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: past the title with no press, on the server (nobody is there to press) and on a client (its save is the server's
// world, given before the boot load). The save load sequence polls the title's result getter every frame once the save is loaded and the
// title waits for a press; an entry hook there writes "continue" into the title object (modding-docs coop-v2/P0-RE.md P0RE-9, run
// P0RE-9 verified the write), and clears the save's "did not disconnect correctly" mark in memory (the world's saves are written by
// this process, never online). A save whose player name still needs the name entry is left at the title (logged).
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::title {

void install(HookSet& hooks, uint64_t base, const char* who);   // who: "server" / "client", for the log
// Optional callback invoked on the game thread at the title before name-entry checks and handshake identity are applied.
void set_before_identity(void (*fn)(::Ctx*));
// Sets the client's authoritative join-handshake identity (UUID + display name). Once non-empty, kTitleNameMissing (0xf71250)
// is replaced wholesale for this client and the joining player's own name/UUID are applied before title continue. Any thread.
void set_identity(const std::string& uuid_hex, const std::string& name);
// Client, any thread, before the title comes up: this player never chose a name in this world. The title waits for the player's own press
// and the game's own name entry comes, as for a save with no name in this language; `chosen` gets the name on the game thread. Only where
// a player can type (the on-screen keyboard); elsewhere the name from the join stays.
void ask_name(void (*chosen)(const std::string& name));
// Client, game thread, every frame, inside the write wall's owner scope: the world load brings the world owner's name into the places the
// game reads the own player's from, so the own one is written again each time the world comes up.
void game_frame(bool stage_up);
bool can_answer();   // a player sits here who can type and choose (not a test companion without a picture)
void hold();    // from now on the title waits for the player's own press (a client that left its server; any thread)
void reset();

}  // namespace nxrt::games::pkp::world::title
