// SPDX-License-Identifier: GPL-3.0-or-later
// Camera aim (pkp_aim.cpp): ability and tool targets are aimed where the camera looks, not where the character faces. [pkp] camera_aim,
// on by default.
#pragma once
#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kAimFeature;

namespace aim {

// Native touch (input/pkp_touch.cpp): a finger held on the world aims instead of the camera. Every aim hook takes this ray (origin,
// direction; render/pkp_view_projection.h picture_ray) until clear_pointer, also the aim held for an action that starts meanwhile
// (logged: "camera aim: action N starts aimed by the pointer at cell x,y,z"). Any thread. Only where the hooks aim at all: camera_aim
// on and the follow camera active (outdoors).
void set_pointer(const float origin[3], const float dir[3]);
void clear_pointer();
// The same with the cells already known (a controller's ray, input/pkp_vr_build.cpp): the target query answers `hit`, or `free` to a caller
// that places, exactly as in the game's own mouse mode, whose reach rules then hold. Until clear_pointer. Any thread.
void set_cells(const float origin[3], const float dir[3], const int hit[3], const int free[3]);
// Any thread: a target query that ran after the last set_pointer (with another ray) or clear_pointer walked the pointer's ray, and its
// first solid cell is within the aim's reach (1 + camera_aim_reach cells from the character's column); cell = that cell. Recorded by the
// row and reach hooks where they already walk the pointer's ray, so never true where they do not aim: camera_aim off, indoors (no
// follow camera), the game's mouse mode, and while an ability action runs (its hooks read the aim held at its start).
bool pointer_target(int cell[3]);
// Any thread: the local player's object, 0 when none is loaded (the title, a loading screen).
uint64_t player();
void stand_in(uint64_t character);   // this copy of the local player asks for its target like the player; 0 none
// Any thread: the local player is loaded (player() != 0; indoors too, where no follow camera runs).
bool player_live();

}  // namespace aim

}  // namespace nxrt::games::pkp
