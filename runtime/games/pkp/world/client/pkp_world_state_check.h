// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the client's half of the report-only disagreement alarm (server/pkp_world_state_check.h). It hashes the groups a StateCheck names in this client's RUNNING GAME, never in a
// copy of what the server sent, and reports which differ. It must never write to the game, repair, or ask for state: there is no path
// from here to anything but a StateReport and the log.
//   matching revision  a check waits one frame, so every delta sent before it is in the game; field groups are skipped (counted) once a
//                      newer field delta was applied
//   persistence        a group is reported after it differed in kPersist checks in a row, and again at most every kRepeatSeconds
//   cost               at most kFrameBytes read and about kFrameSeconds spent per frame; the longest slice is in the log
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::state_check {

inline constexpr unsigned kPersist = 3;
inline constexpr double kRepeatSeconds = 60.0, kFrameSeconds = 0.002;
inline constexpr size_t kWaiting = 16;   // parts of checks not started yet; past it the oldest is dropped
inline constexpr size_t kFrameBytes = 512 * 1024, kReportGroups = 8, kReportBytes = 48 * 1024;

void start(uint64_t base);
void stop();
void on_check(proto::StateCheck check);   // main thread
// Game thread, after everything the server sent was applied. online_bag: the game works on the visitor's bag, not the offline one.
void game_frame(bool stage_up, bool online_bag);
std::vector<proto::StateReport> take();   // main thread
// Shared bytes the player is changing in an open screen and has not sent: their groups are not compared until the server answered.
using UnsentEdit = bool (*)(uint32_t at, size_t n);
void set_unsent_edit(UnsentEdit fn);

}  // namespace nxrt::games::pkp::world::client::state_check
