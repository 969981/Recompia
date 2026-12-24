// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the report-only disagreement alarm.
// Every kCheckSeconds the shared state of the running game is cut into groups (world/shared/pkp_world_state_units.h), hashed and sent to
// each player; the client hashes the same groups in its own running game (client/pkp_world_state_check.h) and reports back. A group that
// stayed different for several checks is logged with both values, the player and the last online messages. It must never write, repair,
// send state again or ask for it: there is no path from a report to anything but the log.
//   saved records  every second check, all shared regions, stamped with the last field delta; blocks the server does not stream are left out
//   ground         kColumns loaded columns at a time, each for kRounds checks in a row, then the next ones
//   cost           a check is spread over frames, at most kSliceSeconds of each. It goes out in parts with the same id: the ground when it is
//                  read, the saved records one part per scan, each stamped with that scan's field delta, so that the bytes of a part and its
//                  stamp always belong together
// Log lines: state-alarm (a difference), state-status (what was compared and what was not, the longest slice), state-not-compared (said once).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::state_check {

inline constexpr double kCheckSeconds = 5.0, kStatusSeconds = 60.0, kSliceSeconds = 0.002;
inline constexpr unsigned kColumns = 8, kRounds = 3;
inline constexpr unsigned kAlarmLines = 12;   // per player and kStatusSeconds; the rest is counted

void start(uint64_t base);
void stop();
void game_frame(bool stage_up);   // game thread, right after regions::game_frame

struct Out {
    unsigned slot = 0;
    proto::StateCheck check;
};
// Main thread. Take these BEFORE regions::take() and send them after its deltas: a check then never overtakes a delta it includes.
std::vector<Out> take();
void on_report(unsigned slot, const std::string& who, proto::StateReport report);
void unseat(unsigned slot);

}  // namespace nxrt::games::pkp::world::server::state_check
