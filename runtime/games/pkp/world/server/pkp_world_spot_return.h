// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a story dig spot that was dug up while a task still waits for a find there is given back.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::spot_return {

void start(uint64_t base);
void stop();
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::server::spot_return
