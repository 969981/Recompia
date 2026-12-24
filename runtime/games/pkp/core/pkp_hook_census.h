// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the world programs' start-up census of their hooks (recompia-server, recompia-world), logged once after every feature
// installed. It lists each replacement (pkp_hook_set.h replace_entry) that cannot be the function's whole body: its address has no
// entry site in the lift (it would never run), or another entry hook shares the address (the replacement might not be the one that
// runs). It also counts the lift's declared entry sites that this program left without a handler, naming the first ones. Log only.
#pragma once
#include <cstddef>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp {

void log_hook_census(const char* program, const HookSet* sets, size_t count);

}  // namespace nxrt::games::pkp
