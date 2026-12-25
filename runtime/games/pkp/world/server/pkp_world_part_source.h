// SPDX-License-Identifier: GPL-3.0-or-later
// World server: log lines naming where a placed part that no player's request asked for comes from. Changes nothing.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::part_source {

void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::server::part_source
