// SPDX-License-Identifier: GPL-3.0-or-later
// Over-the-shoulder camera (pkp_shoulder_camera.cpp): the follow camera's view moved sideways and up. [pkp] camera_shoulder_side and
// camera_shoulder_height, in blocks; 0 and 0 (the defaults) is the game's own camera.
#pragma once
#include "core/pkp_feature.h"

struct Ctx;

namespace nxrt::games::pkp {

extern const Feature kShoulderCameraFeature;
bool in_sight(::Ctx* c, const float a[3], const float b[3]);   // game thread: the game's camera could look from one place to the other

}  // namespace nxrt::games::pkp
