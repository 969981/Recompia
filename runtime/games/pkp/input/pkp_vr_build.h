// SPDX-License-Identifier: GPL-3.0-or-later
// Building with a headset's controllers (pkp_vr_build.cpp): a hand's ray in the world, the game's Y takes what it rests
// on (on a headset's controllers the grip of the main hand gives it), the game's A places there.
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {
extern const Feature kVrBuildFeature;
bool vr_build_on();   // a hand is tracked and builds: the aim's pointer is this module's
}  // namespace nxrt::games::pkp
