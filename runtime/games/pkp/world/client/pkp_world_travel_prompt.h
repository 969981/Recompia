// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the travel vote's prompt (modding-docs world-server/P7-NOTES.md, "the prompt"). A message over the picture
// (nxrt/notices.h) says who asks to go where and how long is left, and the pad answers: L + A yes, L + B no (the edge of the pair, from
// the hid service's newest sample, nxrt/input_source.h; the presses still reach the game too: not checked what L + A / L + B do in the
// field). The game's own yes/no window is not used: it is a script window of the event runner (a talk lane), and a talk or menu the
// player has open would fight it. The time left counts down in the message; at zero the prompt closes with no answer (the server counts
// that as yes, owner O1). Game thread (pad reads); open / close from any thread.
#pragma once
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::travel_prompt {

void open(uint32_t id, const std::string& asker, uint8_t stage, double wait_s, proto::TravelReason reason = proto::TravelReason::Map);
void close(const std::string& message);   // empty: the message goes; else shown for a while
// Game thread, each frame: the player's answer to the open prompt (None while there is none). Returns true once with *id, *vote.
bool poll(uint32_t* id, proto::TravelVote* vote);
bool is_open();

}  // namespace nxrt::games::pkp::world::client::travel_prompt
