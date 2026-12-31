// SPDX-License-Identifier: GPL-3.0-or-later
// The Table view (nxrt/vr.h): a square piece of the world stands as a model in the player's own room. This picks the piece and its place.
#pragma once
#include "render/pkp_vr_stage.h"

namespace nxrt::games::pkp::vr_table {
// Like vr_stage::update. `stage` becomes the model: its foot's middle in the world, its size, the scale.
void update(const vr_stage::Game& g, uint64_t camera, const float eye_look[8], const vr::Pose& head, bool entered, vr::Stage& stage);
// The game's camera for a head at `eye` (metres beside `at`, the stage with the player's hands in it, along the world's axes): it looks at
// the model, wherever the head looks, and stage.reach takes in just that much. Too close for that, it stays the head's own.
void aim(const vr::Stage& at, const float eye[3], vr::Stage& stage, float fwd[3], float up[3]);
}  // namespace nxrt::games::pkp::vr_table
