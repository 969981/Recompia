// SPDX-License-Identifier: GPL-3.0-or-later
// World server: which side runs a script command of a talk. One row per command that the server's game does not simply run, and nothing
// else: a new command is a new row, never a special case in the talks (pkp_world_talks.h).
//   Server   the server's game runs it as it is: state, creatures, blocks, waits
//   Window   the same, and its message window is the talking player's (pkp_world_talk_window.h)
//   Screen   the talking player's game runs its own handler for it (proto::PresentType::Command)
//   Skip     only something to look at, and nobody can be shown it yet: the script goes on without it
//   Closed   not possible yet: a talk that holds one ends before anything of its event has run
#pragma once
#include <cstdint>
#include <string>

namespace nxrt::games::pkp::world::server::talk_commands {

enum class Run : uint8_t { Server, Window, Screen, Skip, Closed };

// `args`: the command's argument list, two words each (tag, value); null when it cannot be read.
Run command_run(uint32_t id, uint32_t argc, const uint32_t* args);
// The server runs it, and the talking player's game runs it too: music, sounds, a creature that fades (talk_screen::also_seen).
bool also_seen(uint32_t id);
const char* run_name(Run r);
const char* closed_reason(uint32_t id);   // what a closed command does, for the log

Run run_of(uint64_t cmd);   // the same for a command in memory
bool possible(Run r);
// A line that ends in a question: what the script runs next hangs on the answer.
bool asks(uint64_t cmd);
std::string closed_text(uint32_t id, Run r);

// Every command of the event the runner at `runner` has loaded.
struct Scan {
    std::string list, closed;   // closed: the first command that is not possible yet
    bool shown = false;         // the player sees or does something in it
    bool trip = false;          // it moves the players to another area
};
Scan scan(uint64_t runner);

}  // namespace nxrt::games::pkp::world::server::talk_commands
