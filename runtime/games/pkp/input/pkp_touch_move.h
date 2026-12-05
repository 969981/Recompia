// SPDX-License-Identifier: GPL-3.0-or-later
// Touch input, the stick and the camera (pkp_touch_move.cpp): the floating left stick of touch mode Full, the camera from a world
// finger's drag in both touch modes and from photo mode's look, smoothed into the right stick, and the camera keys ([pkp]
// touch_camera_speed / _invert_x / _invert_y). Main thread.
#pragma once
#include "input/pkp_touch_world.h"

namespace nxrt::games::pkp::touch_move {

// Of the picture's width: a finger landing left of it is the stick (Full), and a world tap that landed there presses nothing.
constexpr float kStickMargin = 0.46f;

void camera_keys();                   // the camera keys, read again when the settings' generation moved (logged)
void stick_finger(touch_world::Track& t, const play::Finger& f, touch_world::Out& o);
// The camera from a world finger that moved: the right stick by its speed since the previous frame (pu, pv).
void camera_drag(const touch_world::Track& t, const play::Finger& f, float pu, float pv, float dt, touch_world::Out& o);
void photo_look(float vx, float vy, touch_world::Out& o);   // photo mode's look (picture heights per second) as the camera
// The right stick from the drag's speed, smoothed, and lifted past the dead zone (photo: the photo camera's) so a slow drag still turns.
void camera(const touch_world::Out& o, bool photo, float* rx, float* ry);
void stop_camera();                   // the smoothing dropped
void reset();                         // feature removed: the smoothing and the keys' generation dropped

}  // namespace nxrt::games::pkp::touch_move
