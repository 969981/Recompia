// SPDX-License-Identifier: GPL-3.0-or-later
// World server: script commands of a talk that wait on the causer's own UI (modding-docs world-server/P5-NOTES.md P5b; the census
// re/R4-SCRIPT-COMMANDS.md, class W). A W command's handler opens a game screen for the lane's player (an item picker, a count window
// that takes items, a menu, a pad or keyboard wait, ...) and waits until that screen is done; on the server it would open the screen for
// nobody and wait for good (P5a run 11: command 0x42). Every W command falls in one of four kinds:
//   window   the message body 0x44f820 (0x03 0x04 0x1e 0x68 0xa4 0xb3): the talk window answers it (pkp_world_talk_window.h).
//   server   0x79 / 0x7e (StartPoll / WaitPoll): solo on the server, which owns the session; they run here.
//   stub     0x44 (the new-game name entry: a player's name is its join name), 0x82 / 0x83 (Link Play screens inside a script: no Link
//            Play in server play): not run; the command ends at once (result 0), logged.
//   remote   every other W command (kRemote): not run here. The causer gets a Ui present with the lane's runner (the script's work area
//            and its tracks) and the command's arguments; its game runs the same handler on its own screen until it ends
//            (pkp_world_talk_ui.h on the client) and answers UiDone: the runner bytes the handler changed (outside its own track), the
//            causer's bag change (a take window removes inside the window class, R4 hard case 7) and the body fields of
//            layout::kUiBodyFields. Here they are applied (the runner patched, the bag changed inside the causer's acting scope, the
//            fields written on the lane's body) and the command ends with the handler's own last result.
// A remote wait not answered within kUiSeconds, or of an orphaned talk, ends with result 0 and no change (logged).
// P6d (LOCAL-REVIEW change #4): the lane's camera and the screen fade (R4 class P, kCue in the .cpp) are cues, not waits: not run here
// (the server has no view and never waits on a presentation), the command ends at once and the causer gets a Cue present with the
// runner and the arguments; its game plays the command on its own lane 0 (client pkp_world_talk_ui.h). Game thread only.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::talk_ui {

inline constexpr double kUiSeconds = 120.0;

enum class Kind : uint8_t { Window, Server, Stub, Remote, Cue, Other };
Kind kind(uint32_t command);
const char* kind_name(Kind k);

using Emit = std::function<void(proto::Present)>;
// The dispatcher's call of a stub, remote or cue command `id` (record `cmd`) on `track` for talk `talk` (its lane's runner; the causer's
// scope is in): what the dispatcher returns (1: the command waits). `emit` sends the Ui or Cue present to the causer.
uint64_t dispatch(uint64_t base, uint32_t talk, unsigned lane, uint64_t track, uint64_t cmd, uint32_t id, const Emit& emit);
// The talk's open Ui wait (its seq, command, since when).
bool waiting(uint32_t talk, uint32_t* seq, uint32_t* command, double* since);
// The causer's UiDone; applied at the command's next dispatch. False with *why when it answers no open wait.
bool answer(uint32_t talk, const proto::Answer& a, std::string* why);
// The open wait ends with result 0 and no change at its next dispatch (`why` logged).
void give_default(uint32_t talk, const std::string& why);
void forget(uint32_t talk);
void stop();

}  // namespace nxrt::games::pkp::world::server::talk_ui
