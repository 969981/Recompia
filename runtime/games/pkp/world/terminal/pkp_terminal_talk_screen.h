// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: a script command of the player's talk that needs their screen (the bag picker, a card, the camera, the
// fade). The server's game runs the talk and sends the command with its runner (proto::PresentType::Command). The game's own dispatcher
// runs the game's own handler here, each frame until it is done, on this PC's first event runner. That runner is idle on a client: it
// gets the server's work area for the command and is put back whole afterwards. Its state words stay idle, so the game's queue would start
// this player's own next event in it: queue_step() keeps that one waiting until the command is done. What the handler left behind goes back to the server. Commands run one after the other, in the order they came; only
// music, sounds and a creature that fades (proto::kCommandAtOnce) run as they come, as the script does not wait for the others with them.
// What a command leaves on the screen (camera, black screen, panel) stays until the talk ends, as in the game, and is taken away then.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::talk_screen {

inline constexpr double kPlayerSeconds = 110.0;   // for a command the player answers, since its screen was last seen up
inline constexpr double kShowSeconds = 25.0;      // for one that only shows something
inline constexpr double kPoseSeconds = 8.0;       // for a pose of the player's to begin; one that began has kShowSeconds
inline constexpr double kSettleSeconds = 5.0;     // a picker waits this long for the bag here to be the server's, then nothing is picked

void install(HookSet& hooks, uint64_t base);
void stop();
// Main thread: the talk's Command and End.
void on_present(const proto::Present& p);
std::vector<proto::Answer> take_answers();
void clear();   // the connection is gone
// Game thread, once per frame, after the talk's own frame.
void game_frame(::Ctx* c, bool stage_up);
// Game thread. A command has this PC's first event runner, for as many frames as it takes. The frame then runs the game's queue step through
// queue_step(), which lets the queue see a busy runner, and does not tick the runner.
bool holds_runner();
void queue_step(::Ctx* c, uint64_t queue);

}  // namespace nxrt::games::pkp::world::terminal::talk_screen
