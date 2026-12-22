// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: native AArch64 NEON + O(1) sliding-window replacements for hot guest-122 audio DSP kernels (3.0.0).
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kAudioDspFeature;

}  // namespace nxrt::games::pkp
