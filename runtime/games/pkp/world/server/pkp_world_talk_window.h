// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the message window of a lane that runs a player's talk (modding-docs world-server/P5-NOTES.md, P5a). The server has no
// screen (null GPU) and the player answering is on another PC, so the window calls the game's message body (layout::kMessageBody) makes
// on such a lane are answered here instead: entry hooks on every one of them (layout::kWin*, the window's slot w0 = the lane) that, for
// a bound lane, keep a small window state of our own and record what the script asked to show; on any other lane they let the game's
// own window code run.
//   open / next / timed   the message object (x1, proto::kMessageBytes) is copied and shown (a Shown of type Message); the window is up
//                         and "showing" until the causer's Advance for that message (or the talk's deadline answer, pkp_world_talks.h).
//   choices               the list (x1, proto::kChoiceListBytes) is read and shown (Choices); the pick waits for the causer's Choice.
//   close / close style   the window goes down (Close).
//   showing, picked, ...  answered from that state; kWinAuto says 0 on a bound lane (the body's step 3 waits for the Advance).
// The handle open returns (kept at runner + 0x1fec) is the message's sequence number. Game thread only (the hooks run inside the lane's
// runner tick).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::talk_window {

inline constexpr unsigned kLanes = 2;

struct Shown {
    unsigned lane = 0;
    proto::PresentType type = proto::PresentType::Message;   // Message, Choices or Close
    uint32_t seq = 0;
    uint8_t mode = 0;
    std::vector<uint8_t> msg;
    std::vector<uint32_t> kinds;
    std::vector<uint16_t> ids;
    uint8_t tail[proto::kChoiceTail] = {};
    uint32_t value = 0;
};
// What a bound lane's window waits on: an Advance for message `seq`, or a Choice of `n` entries for list `seq` (`cancel`: the list's
// cancel index, the default answer).
struct Wait {
    proto::PresentType type = proto::PresentType::Message;
    uint32_t seq = 0;
    size_t n = 0;
    unsigned cancel = 0;
};

void install(HookSet& hooks, uint64_t base);
void stop();
// The lane's window is ours from now (a talk of ours starts there) / the game's again (an emulated window still up is closed: a Close).
void bind(unsigned lane);
void unbind(unsigned lane);
bool bound(unsigned lane);
// What the bound lanes showed since the last call, in order.
std::vector<Shown> take();
bool waiting(unsigned lane, Wait* w);
// The causer's answer to the lane's wait; false with *why when it answers nothing that waits (another seq, a bad index).
bool answer(unsigned lane, const proto::Answer& a, std::string* why);
// The lane's calls answered per window function since its bind, for the talk's end line.
std::string census(unsigned lane);

}  // namespace nxrt::games::pkp::world::server::talk_window
