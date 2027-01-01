// SPDX-License-Identifier: GPL-3.0-or-later
// The Stage view (nxrt/vr.h): the player sits at a place in the world and the character walks apart from them. This picks the place.
#pragma once
#include <cstdint>

#include "nxrt/vr.h"

struct Ctx;

namespace nxrt::games::pkp::vr_stage {
struct Game {
    ::Ctx* c;
    uint64_t base;
    bool (*blocked)(::Ctx* c, float x, float y, float z, float w);   // a camera there would be in solid geometry; null: nothing to test yet
};
// Every update of the follow camera while the view is on. eye_look: its own eye (vec4) and look-at (vec4, on the character). entered: the
// view was just switched on. Changes `stage` (and its id) when the player is to sit elsewhere, and turns the follow camera to where the
// player looks from, since the game walks by it.
void update(const Game& g, uint64_t camera, const float eye_look[8], const vr::Pose& head, bool entered, vr::Stage& stage);
bool clear(const Game& g, const float a[3], const float b[3]);   // nothing solid between two places in the world
// Turns the follow camera so that the stick walks the way `yaw` faces when it is pushed up (vr::Walk).
void walk_way(uint64_t camera, float yaw);
void leave(uint64_t base);        // before another view takes over: what it changed in the game is put back
void game_frame(uint64_t base);   // every game frame: the same once the follow camera stopped updating (a scene, photo mode)
}  // namespace nxrt::games::pkp::vr_stage
