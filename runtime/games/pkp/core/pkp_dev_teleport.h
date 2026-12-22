// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, the developer teleport (pkp_dev_teleport.cpp), [pkp] dev_teleport, off by default. While the player is in the game it
// logs the local player's place every 2 s (tag testpos) and moves the player to the place written in warp.txt in the game folder
// each time that file changes, so tests and benchmarks start at the same spot. A port() feature of the registry (pkp_game.cpp).
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kDevTeleportFeature;

}  // namespace nxrt::games::pkp
