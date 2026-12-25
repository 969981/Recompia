// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the script commands of the running talk that need the talking player's screen: the bag picker, cards, banners, the camera
// and the fade. The player's game runs its own handler for the command (pkp_terminal_talk_screen.h). Here the script waits on the command
// until that is done; then what the handler left behind is written where the script reads it: the runner's bytes, and a value or two on
// the player's body. No bag and no money come back: the server's script takes and gives, from the server's bag. The one exception is a
// creature's storage, where the player moves things by hand (pkp_world_talk_storage.h).
// A player who leaves or never answers counts as having cancelled: nothing picked, nothing seen.
// Game thread only; run and the answers' effects inside the talking player's scope.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::talk_screen {

struct Wait {
    uint32_t seq = 0, command = 0;
    double since = 0;
};

void start(HookSet& hooks, uint64_t base);
void stop();
// The waits belong to talk `talk` from begin to end; end forgets them.
void begin(uint32_t talk);
void end();
// The script dispatcher's part for a command the player's game runs: 1 while it waits, else what the handler returned.
uint64_t run(::Ctx* c, uint64_t track, uint64_t command);
// Before the server runs a command itself: a step of it that only moves the camera also goes to the player's game. Nothing waits for it.
void also_show(uint64_t track, uint64_t command);
// After the server ran a command of talk_commands::also_seen to its end: the player's game runs it at once. Nothing waits for it.
void also_seen(uint64_t track, uint64_t command);
// The commands to send since the last call.
std::vector<proto::Present> take();
// The wait open longest; false when there is none.
bool waiting(Wait* w);
// The player's answer; false with *why when it answers nothing that waits.
bool answer(const proto::Answer& a, std::string* why);
// Every open wait ends as if the player had cancelled. The number of them.
unsigned cancel(const char* why);

}  // namespace nxrt::games::pkp::world::server::talk_screen
