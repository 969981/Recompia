// SPDX-License-Identifier: GPL-3.0-or-later
// The headset's views that go with the character, First and Third (nxrt/vr.h, pkp_vr_follow.cpp): where the player's room is in the world.
#pragma once
#include "core/pkp_feature.h"
#include "nxrt/vr.h"

namespace nxrt::games::pkp::vr_follow {

using Blocked = bool (*)(::Ctx* c, float x, float y, float z, float w);   // the camera's sphere there is in solid geometry
// The follow camera's view write (game thread): `cam` the follow camera, `view` the eye and look-at it chose. Puts the room; false: this is a
// moment for the big screen (a menu, a talk, no character).
bool place(::Ctx* c, uint64_t cam, const float view[8], vr::View kind, const vr::Pose& head, Blocked blocked, vr::Stage& out);
// The camera stick since the last call, taken from the game in the Stage view too (up is +). False: the game did not read it.
bool stick(float& x, float& y);
bool walk_stick(float out[2]);   // the left stick as the game has it, right and up; false: at rest
void veil(::Ctx* c, const float* eye);   // every update of the follow camera, the Stage view's too: hides whoever stands in the player's eyes; null: shows all again
void install(const FeatureInstall& in);
void game_frame(::Ctx* c);
void remove();

}  // namespace nxrt::games::pkp::vr_follow
