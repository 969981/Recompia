// SPDX-License-Identifier: GPL-3.0-or-later
// Log-only observation of the held pickup (inhale) lifecycle on the host, so a tester log says which native owner ran the
// player logic, the interaction query and the ground pickup for a visitor's body, and under which acting scope. Nothing here changes
// a result: every hook passes through to the native function.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::inhale_trace {

void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::server::inhale_trace
