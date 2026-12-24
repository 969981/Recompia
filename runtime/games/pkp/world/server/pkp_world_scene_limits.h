// SPDX-License-Identifier: GPL-3.0-or-later
// World server: no event may cost the world its save. The game does not save while a scene waits or plays, and nobody can talk meanwhile,
// so every event of the world's own, and every scene of the story, comes to its end here at the latest.
//   nobody here    The story waits before a scene until a player is here (pkp_world_story_players.h): nothing is queued, the world saves.
//   queued         A scene the game never starts, though nothing else runs: said in the log, and after kQueuedSeconds it counts as stuck. It is
//                  not taken out of the queue, the story would wait for it for ever; a start from the last save queues it anew.
//   screen         The game starts some scenes only while the player has the computer's menu open, or rests on something. Those screens are in
//                  the players' games, never here: such a scene starts like the others. What it waits for was done on that screen.
//   already        The scene waits at its first command, kWaitSeconds at most.
//   started
//   cut            A scene nobody can finish, or that hangs, plays on without a player: the game runs every command that needs no player;
//                  what only a player could see, and what hangs, is left out. A question gets the default answer, or what follows from
//                  either answer would never run. Its end is the game's own.
//   record         What is still not done after that is given up: the runner is asked for its own next state, which records the scene as
//                  played, so the story goes on. Then its callback, then its clean-up, each with a limit.
//   again          While the server stops, a scene that was brought to its end is not queued a second time. One that its cause asks for again and
//                  again would leave no moment for the last save.
// Every step is logged with the event, what it waited for and what is lost. A trip has limits of its own and only gets a last one here.
// Game thread only, but for stopping, is_stopping, holds_save and stuck.
#pragma once
#include <cstdint>
#include <string>

#include "world/server/pkp_world_talk_commands.h"

namespace nxrt::games::pkp::world::server::scene_limits {

enum class Step : uint8_t { Run, Wait, Skip };   // the game runs the command, it is asked again with the next tick, the script goes on without it

void start(uint64_t base);
void stop();

// Before the game looks for an event to start.
void on_dispatch();
// The lane is asked to queue an event. True: it is refused, as the game itself does with a full queue.
bool refuses(uint64_t rec);
// The lane started an event.
void began(uint16_t event, uint32_t scene);
// The scene cannot play yet; true while it may go on waiting at its first command.
bool wait(const char* why);
// The running event is brought to its end without a player.
void cut(const std::string& why);
bool is_cut();
// For the log: the command each track of the running event stands at, and what it has not run yet.
std::string rest();
Step command(uint64_t track, uint64_t cmd, talk_commands::Run run);
// The running event moves the players: only the last limit is for it.
void is_trip();
// `talk`: the running event is a talk's that still has its own limits. `busy`: a talk runs.
void game_frame(bool stage_up, bool talk, bool busy);

// Any thread. The server stops: no new scene, and shorter limits.
void stopping();
bool is_stopping();
// Any thread. A talk or a scene keeps the game from saving; it has limits, so the wait for it ends.
bool holds_save();
// Any thread. A scene could not be recorded or never starts: the world cannot be saved any more, only a restart from the last save helps.
bool stuck();

inline constexpr double kCutSeconds = 15.0, kStateSeconds = 10.0;
// From cut to idle at the latest.
inline constexpr double kEndSeconds = kCutSeconds + 3 * kStateSeconds;

}  // namespace nxrt::games::pkp::world::server::scene_limits
