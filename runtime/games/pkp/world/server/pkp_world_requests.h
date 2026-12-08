// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the requests and quests as the server's game keeps them (modding-docs world-server/P6-NOTES.md P6b; coop-v2/
// REQUESTS-RE.md). Requests and quests are world state: the game's own code offers, accepts, tracks and completes them on the server
// (talks run there in the causer's acting scope, pkp_world_talks.h), and their records sit in the shared save regions, so every change
// reaches the clients as field deltas (pkp_world_regions.h). This module only watches and answers:
//   - every kWatchFrames game frames it compares the general request entries (one per chara), the unique request records (ids 1..200)
//     and the story quest words (ids 1..1000) with the last look and logs each change (who talked last is in the talks' log);
//   - the console's `requests` lists what is open now: general entries with a request today (active) and a state, unique records in
//     2..4 with the resident they are bound to, quests whose state is neither 0 nor done.
// Game thread for game_frame; lines() reads guest memory only (main thread, a census for the operator).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nxrt::games::pkp::world::server::requests {

inline constexpr int kWatchFrames = 30;

void start(uint64_t base);
void stop();
void game_frame(bool stage_up);
std::vector<std::string> lines();

}  // namespace nxrt::games::pkp::world::server::requests
