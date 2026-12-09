// SPDX-License-Identifier: GPL-3.0-or-later
// World client: a server talk's command that waits on this player's own UI, or a presentation cue, run here on lane 0 (modding-docs
// world-server/P5-NOTES.md P5b 3, P6-NOTES.md P6d; the server side pkp_world_talk_ui.h). A Ui present carries the server lane's runner
// (its work area and tracks), the waiting track's offset and the command's arguments. The client has one player (PM slot 0) and its UI
// reads and answers runner 0 (the runner of the slot byte, layout kRunnerAnswer / kRunnerSubject), so the command runs on this PC's runner 0: the
// image's bytes from kImageFrom up to the slot byte go into it (runner 0's own state words stay idle, so the game's tick of lane 0 runs
// nothing; its slot byte stays 0: own window, own body, own camera), the track's runner pointer pointed at it, the whole runner put
// back after. Each game frame, with the own player held busy (layout::kPressBusy and kPlayerLocks: the field's press and action
// handlers leave the pad to the screen; put back after), the game's own script dispatcher (layout::kScriptDispatch) runs the command
// on that track with the record rebuilt (id, arguments, count) until it no longer waits. Its UiDone carries the runner bytes the
// handler changed (outside its own track and below the slot byte), the bag change (items and money, before -> after), the body fields
// of layout::kUiBodyFields for the command, whether the own message window is up, the handler's last result and the command id.
// A command not done within kUiSeconds ends here with result 0 and no change (the server's own deadline is longer).
// Cue (P6d): a Cue present with a runner image (the lane's camera, the screen fade) is played the same way, with no pad hold and no
// answer (the server did not wait), until it ends or kCueSeconds; the next cue or a Ui present ends it first.
// When lane 0 runs an event of this PC (its states not idle) nothing runs (a Ui is answered result 0 by the caller; logged).
// One at a time. Game thread only.
#pragma once
#include <cstdint>
#include <optional>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::talk_ui {

inline constexpr double kUiSeconds = 110.0;   // the server's kUiSeconds 120, less a margin
inline constexpr double kCueSeconds = 15.0;   // a camera move or a fade is shorter (R4: tween and fade times)

void start_base(uint64_t base);
void stop();
// A Ui present of talk `talk`: false (logged) when it cannot run here; the caller answers it with result 0 then.
bool begin(::Ctx* c, uint32_t talk, const proto::Present& p);
// A Cue present with a runner image: played here (logged when it cannot be).
void cue(::Ctx* c, uint32_t talk, const proto::Present& p);
// A Ui command runs (its answer is due); a playing cue is not counted.
bool active();
// The command or cue run for this frame; a Ui command's UiDone once it ended (or was given up).
std::optional<proto::Answer> frame(::Ctx* c);
// The open command or cue ended at once: runner 0 restored, nothing sent.
void abandon(const char* why);
// The server's talk `talk` ended (#1265): the open command or cue is abandoned, and what this talk's replayed commands left on this
// screen (the game closes it in its own talk end, which runs on the server only) is closed with the game's own close. Logged.
void talk_ended(::Ctx* c, uint32_t talk, const char* why);

}  // namespace nxrt::games::pkp::world::client::talk_ui
