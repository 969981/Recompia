// SPDX-License-Identifier: GPL-3.0-or-later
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
