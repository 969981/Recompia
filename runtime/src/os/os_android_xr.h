// SPDX-License-Identifier: GPL-3.0-or-later
// os_android_xr.h: the game's window as a big screen in a VR headset ([vr] active, set by the app's VrActivity for one start).
#pragma once
#include <cstddef>
#include <cstdint>

#include "nxrt/vr.h"

struct ANativeWindow;

namespace nxrt::os {

// One eye's picture on the virtual screen, which is the game's output: 16:9, [vr] picture_height rows (at 1080 about the panel's own pixels
// at this size and distance; more is supersampling there, and what the views inside the world need, where it covers far more of the view).
struct XrSize { int w, h; };
XrSize xr_screen();
// Both eyes side by side on the surface: the room one eye has there. The screen uses the top left of it, the views inside the world their own size.
XrSize xr_eye_room(int surface = 0);   // the further surfaces (xr_eye_window) are for the views inside the world only: as wide as those

// The surface of the virtual screen, for the game's swapchain in place of the activity's window. The first call starts the headset
// session on its own thread and waits for it. nullptr when [vr] active is off or the session does not start (logged): the caller
// then uses the activity's window as before. `vm` and `activity` are the JavaVM* and the activity (a global reference).
ANativeWindow* xr_window(void* vm, void* activity);
int xr_panel_rows();                // its height: the picture's, and below it the signs'
ANativeWindow* xr_panel_window();   // the 2D's own surface, as large as xr_screen, shown on the panel of xr_shown; nullptr: there is none
constexpr int kXrEyeSurfaces = 3;   // at most; the first is xr_window's
ANativeWindow* xr_eye_window(int i);       // nullptr: not that many
bool xr_active();   // [vr] active, without starting anything
bool xr_away();     // the player was in the game and is not now: headset off, its own menu or a message over the game. The game stands still
bool xr_ready();    // the session gave the surface: the renderer draws for two eyes
// Where the eyes are beside the point between them, in screen widths / heights (x right, y down): left x, y, right x, y.
void xr_eyes(float out[4]);
// The head and the eyes for the next frame of the display, in the room: axes and places in metres; q: the head's turn (x y z w); fov: each
// eye's reach left, right, down, up as tangents.
struct XrPose { float pos[3], right[3], up[3], fwd[3], q[4], eye[2][3], fov[2][4];
    bool clear;          // the picture's own transparency shows the player's room
    uint32_t room = 0;   // xr_recentred() as it was located
};
bool xr_pose(XrPose& out);
bool xr_pose_ahead(XrPose& out);   // where the head will be when a picture made now is seen; xr_lag says how long that takes
void xr_lag(float seconds);
// What `surface` (xr_eye_window) holds now: nullptr the screen, else a picture for this pose, w x h per eye, with the 2D's panel over it or none. Once for every tick.
bool xr_shown(const XrPose* pose, int w, int h, const vr::Panel* panel, int surface);
// A new picture of the game is on the surface: until the first one and whenever the next is long in coming, a floor and a turning ring of dots are shown
// (Session::scene_layers). glow: the colours at the picture's lower left and right, for the light on the floor under the big screen; nullptr: as before.
void xr_fresh(const float glow[2][3]);
bool xr_floor(float& y);      // the floor in the room, metres; false: not known
void xr_head(float out[3]);   // the head beside where it rests, metres: right, up, forward
// Waits for the next frame of the display (100 ms at most, no frames while the headset is off): false when none came.
bool xr_wait_tick();
uint32_t xr_recentred();   // moves with every recentre of the headset: the room's middle is another place now

// Pointing with a controller. The panel the picture's menus are on now, in the room (middle, right and up of unit length, half sizes, metres);
// mid nullptr: the big screen. xr_touches: the game takes touches on it now.
void xr_panel(const float* mid, const float* right, const float* up, float half_w, float half_h);
// In a talk inside the world: where all of the picture would be if it were where the talk's text is; mid nullptr: everything is on the panel.
void xr_panel_low(const float* mid, const float* right, const float* up, float half_w, float half_h);
void xr_touches(bool wanted);
// What the pointer did, as a finger: d down, m moved, u up, c canceled; ns: SDL_GetTicksNS of it. Oldest first; returns how many.
struct XrTouch { char kind; float u, v; uint64_t ns; };
size_t xr_touch(XrTouch* out, size_t max);
// Where a controller (0 left, 1 right) is for the display's next frame, in the room, and what it holds down. False: none there.
struct XrHand { float from[3], dir[3]; bool trigger, grip, point, quiet; };   // point: this one points at the world (xr_controls.h Pointing)
bool xr_hand(int side, XrHand& out);
bool xr_on_panel(int side, float uv[2]);   // where it points on the panel, in its picture (0..1, y down); false: past it, or none there

void xr_rumble(float left, float right);   // each hand's strength 0..1, until it is told otherwise
uint32_t xr_pad();                         // the Touch controllers' gamepad (SDL's instance id), 0 none yet

}  // namespace nxrt::os
