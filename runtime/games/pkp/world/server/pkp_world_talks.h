// SPDX-License-Identifier: GPL-3.0-or-later
// World server: talks. The server's game runs a creature's talk itself, on its first event lane, with the talking player acting: the
// game's own talk start, selector, script, rewards and callbacks. That player's game only shows the window (pkp_world_talk_window.h).
// One talk at a time in the world, and everyone hears whether the line is free (proto::PresentType::Line).
//   whose events   The world's own events use the same lane. Every event the game queues while the talk's scope is open belongs to the
//                  talk, also the ones its callback queues; only those run in the scope. The talk is over when none of them is left.
//   the story's    An event the world's story starts, with a window or a view in it, becomes a talk of the player it is about
//   scenes         (pkp_world_story_players.h): that player sees and answers it, the others see what it does to the world. One without
//                  anything to see stays the world's. Whatever happens, it ends (pkp_world_scene_limits.h).
//   commands       Before the first command of an event runs, all of its commands are looked up (pkp_world_talk_commands.h). One that is
//                  not possible yet ends the talk with nothing of that event run; a scene of the story goes on without it.
//   the player     A player who leaves, or does not answer in time, gets default answers and the talk plays to its natural end, so what it
//   leaves         records and gives still happens. The seat stays theirs until then (running).
//   a newcomer     The scene at shaking grass is a talk too: the player got the grass from the game's own receiver (meet), the game's own start
//                  queues it, and the grass is given back when it is over. The first talk and the move-in follow from its callback.
//   forced end     Only for a closed command, an event that hangs or an area that goes away. The game skips the event's record and
//                  callback then: nothing is recorded. A scene of the story plays on without a player and is recorded, or the story would
//                  wait for it for ever.
// Every wait has a limit, an outcome and a log line. push, answer, leaving, running, finish, resume, busy and take may come from any
// thread; the rest is the game thread's.
// While the game copies the world for a save, about a second, no answer is taken: nothing of a talk is half in that save.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::talks {

inline constexpr int kEveryone = -1;
struct Out {
    int slot = kEveryone;   // the player it goes to
    proto::Present present;
};

void install(HookSet& hooks, uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);

// A player asked for a talk. Always answered: Start, or End with the reason.
void push(unsigned slot, const proto::Intent& in);
void answer(unsigned slot, const proto::Answer& a);
// Game thread: the game gave this player the shaking grass of that row. Its scene starts with the next frame, or the row is given back.
void meet(unsigned slot, uint8_t row);
// Game thread: why no talk can start now, empty when one can.
std::string taken();
// The player is going: asks not started are dropped, and a running talk of theirs gets default answers from now on.
void leaving(unsigned slot, const char* why);
// The seat belongs to a talk (or an ask being started): its body and bag must stay.
bool running(unsigned slot);
// Travel, an area unload or a stop is coming: no new talks, default answers for the running one, a forced end after kFinishSeconds.
void finish(const char* why);
void resume();
// Forces the running talk to its end, as a hang does. Returns what to tell the console.
std::string end_now();
bool busy();
// Game thread: a save may be made although a talk is open. The talk waits for its reader, and its event has not touched the player's bag:
// what an event takes or gives and the record of it are in the same save.
bool at_rest();
// What to send, in order.
std::vector<Out> take();
// The line's state, for a player whose stream just started.
proto::Present line();

inline constexpr double kFinishSeconds = 10.0;

}  // namespace nxrt::games::pkp::world::server::talks
