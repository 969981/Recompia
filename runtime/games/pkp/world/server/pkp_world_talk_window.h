// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the message window of the talk the server runs. The server has no screen and the player who reads is on another PC, so
// the calls the game's message command makes to its window are answered here while the talk's own tick runs: what the script shows is
// recorded for that player, and the window counts as open and showing until the player's answer. The game's message command itself, its
// steps and its texts are the game's. Outside the talk's tick every call goes to the game's own window.
// Game thread only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::talk_window {

// What the window waits on: an Advance for message `seq`, or a Choice of `n` entries for list `seq` (`cancel`: the entry the game takes
// when the player backs out).
struct Wait {
    proto::PresentType type = proto::PresentType::Message;
    uint32_t seq = 0;
    size_t n = 0;
    unsigned cancel = 0;
};

void install(HookSet& hooks, uint64_t base);
void stop();
// The window of talk `talk` exists from begin to end; end closes it if it is still up.
void begin(uint32_t talk);
void end();
// The calls are answered here only while `on` (the talk's own tick).
void live(bool on);
// The next number for something the player answers (messages, choice lists and commands share the count).
uint32_t next_seq();
// What the script showed since the last call, in order: Message, Choices and Close.
std::vector<proto::Present> take();
bool waiting(Wait* w);
// The player's game closed its window by itself, as a command of its screen does first (pkp_world_talk_screen.h).
void closed_by_player();
// Closes an open message window before a screen command (e.g. 0x86 Rotom CD menu) that does not close it itself.
void close_before_screen();
// The answer to the wait; false with *why when it answers nothing that waits.
bool answer(const proto::Answer& a, std::string* why);
// The calls answered per window function, for the talk's last line.
std::string census();

}  // namespace nxrt::games::pkp::world::server::talk_window
