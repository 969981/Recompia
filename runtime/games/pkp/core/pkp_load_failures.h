// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: names the resource the game failed to create (pkp_load_failures.cpp).
#pragma once
#include <cstdint>

#include "core/pkp_feature.h"

namespace nxrt::games::pkp {
extern const Feature kLoadFailuresFeature;

// The game could not create a resource and loads nothing more until it is started again. Always false on 2.0.1a.
bool loading_stopped(uint64_t base);
// A graphics pool was full when the first resource could not be created: the known way to get there, helped by a smaller render resolution.
bool loading_stopped_pool_full();
}
