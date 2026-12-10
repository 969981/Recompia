// SPDX-License-Identifier: GPL-3.0-or-later
// World server: script command classification for talks.
//   window   the message body 0x44f820 (0x03 0x04 0x1e 0x68 0xa4 0xb3): answered by talk_window (pkp_world_talk_window.h).
//   server   0x79 / 0x7e (StartPoll / WaitPoll): runs on the server.
//   stub     0x44, 0x76, 0x82, 0x83: ends immediately with result 0.
//   remote   other script UI commands (kRemote): ends immediately with result 0 (no remote runner-image execution, no UiDone).
//   cue      lane camera and screen fade commands (kCue): ends immediately with result 0 and emits Present::Cue to the speaker.
// Game thread only.
#pragma once
#include <cstdint>
#include <functional>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::talk_ui {

enum class Kind : uint8_t { Window, Server, Stub, Remote, Cue, Other };
Kind kind(uint32_t command);
const char* kind_name(Kind k);

using Emit = std::function<void(proto::Present)>;
// Handles a stub, remote, or cue command `id` (record `cmd`) on `track` for talk `talk`.
// Always returns 0 (never blocks waiting on the client); `emit` sends Present::Cue for presentation cues.
uint64_t dispatch(uint32_t talk, unsigned lane, uint64_t track, uint64_t cmd, uint32_t id, const Emit& emit);
void stop();

}  // namespace nxrt::games::pkp::world::server::talk_ui
