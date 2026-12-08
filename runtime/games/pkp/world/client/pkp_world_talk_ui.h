// SPDX-License-Identifier: GPL-3.0-or-later
// World client: a server talk's command that waits on this player's own UI, run here (modding-docs world-server/P5-NOTES.md P5b 3; the
// server side pkp_world_talk_ui.h). A Ui present carries the server lane's runner (its work area and tracks), the waiting track's
// offset and the command's arguments. Here the runner is copied into this PC's runner 1 (offline the game never ticks lane 1; its own
// bytes are kept and put back after), its slot byte set to 0 (this PC's own window, own body PM slot 0, own camera), its state words
// the server's (an event runs), the track's runner pointer pointed at it; then each game frame, with the own player held busy
// (layout::kPressBusy and kPlayerLocks: the field's press and action handlers leave the pad to the screen; put back after), the game's own script dispatcher
// (layout::kScriptDispatch) runs
// the command on that track with the record rebuilt (id, arguments, count) until it no longer waits. Its UiDone carries the runner bytes
// the handler changed (outside its own track and below the slot byte), the bag change (items and money, before -> after), the body
// fields of layout::kUiBodyFields for the command, whether the own message window is up, the handler's last result and the command id.
// A command not done within kUiSeconds ends here with result 0 and no change (the server's own deadline is longer). One at a time; a
// new Ui present ends the open one first. Game thread only.
#pragma once
#include <cstdint>
#include <optional>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::talk_ui {

inline constexpr double kUiSeconds = 110.0;   // the server's kUiSeconds 120, less a margin

void start_base(uint64_t base);
void stop();
// A Ui present of talk `talk`: false (logged) when it cannot run here; the caller answers it with result 0 then.
bool begin(::Ctx* c, uint32_t talk, const proto::Present& p);
bool active();
// The command run for this frame; its UiDone once it ended (or was given up).
std::optional<proto::Answer> frame(::Ctx* c);
// The open command ended at once (the talk ended): runner 1 restored, nothing sent.
void abandon(const char* why);

}  // namespace nxrt::games::pkp::world::client::talk_ui
