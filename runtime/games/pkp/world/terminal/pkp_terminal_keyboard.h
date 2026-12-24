// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: a text that a command of the server's script asks this player for. The game's keyboard call waits for the answer, and the
// whole game waits with it: nothing would come from the server or go there, and the server would take the player for gone. So the call only
// says what it asks for and hears "nothing typed". The same keyboard then asks while the game goes on, and the text goes to the server.
// Game thread only.
#pragma once
#include <cstdint>
#include <string>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::terminal::keyboard {

void install(HookSet& hooks, uint64_t base);
// Around a command of the script: its keyboard call comes here. Every other one is the game's as always.
void take_calls(bool on);
// A call came, and nobody took its answer yet.
bool asked();
// True when the player is done: *text is what they typed, empty for nothing. After kTypingSeconds the keyboard closes with nothing typed.
bool typed(std::string* text);
// Takes the keyboard away.
void close();

inline constexpr double kTypingSeconds = 180.0;

}  // namespace nxrt::games::pkp::world::terminal::keyboard
