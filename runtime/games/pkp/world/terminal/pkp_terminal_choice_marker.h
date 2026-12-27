// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the house or object a lit answer stands for (proto::kMarksChoice). The server's game asks the question and this
// game's window shows it (pkp_terminal_talk.cpp), so only this game knows which answer is lit. It runs the game's own handler of the
// command in every frame of the list: that looks which answer is lit, moves the camera there, puts the marker on it and takes the marker away.
// One bridge: the handler also shows the text and the list itself, through the game's message body. Here both are up already, so
// that body is not run in our calls. Its answer is "still waiting" until the list has closed, then "done".
// Game thread only.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::choice_marker {

// One call of the game's handler for the command; what its track and kRunnerPlace.. hold afterwards is in the command's image
// (talk_screen's call_once).
using Once = uint64_t (*)(::Ctx* c, uint64_t runner, proto::Present& p);

void install(HookSet& hooks, uint64_t base);
void stop();
void begin(proto::Present p);
bool active();                             // a marker is up, or the camera still looks where it was
bool ends_before(const proto::Present& p);   // `p` is the next command of its script
bool other_event(uint16_t event);
// Both give back the effects the game's handler did not end itself. `busy`: this game plays an event of its own in the runner.
std::vector<uint32_t> frame(::Ctx* c, uint64_t runner, bool busy, Once once);
// The list is gone. `stage_up` false: the marker went with the area.
std::vector<uint32_t> end(::Ctx* c, uint64_t runner, bool busy, bool stage_up, Once once, const char* why);
void keep(uint64_t runner);                // the place the camera looks at, into a runner that has just got the server's image
void forget(uint64_t runner, bool busy);   // the event is over: the runner's own values again

}  // namespace nxrt::games::pkp::world::terminal::choice_marker
