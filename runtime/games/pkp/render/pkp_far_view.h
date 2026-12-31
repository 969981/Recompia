// SPDX-License-Identifier: GPL-3.0-or-later
// The world seen from far away and from any side (a headset's Table view, nxrt/vr.h): while it is on, the game loads and draws the piece of
// the world around a place, whatever the camera's distance, and leaves out what is outside of it. The game's own rules come back after.
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

namespace far_view {
// The game thread, each frame the view is drawn: the middle of the piece, half its side (world units, 100 a block), the camera's eye and
// the height nothing of the piece is above (0: not known).
// It ends by itself a quarter of a second after the last call.
void use(const float middle[3], float half, const float eye[3], float top = 0);

// How far the scene's cameras have to see for the piece, 0 while the view is off.
float far_plane();
}  // namespace far_view

extern const Feature kFarViewFeature;

}  // namespace nxrt::games::pkp
