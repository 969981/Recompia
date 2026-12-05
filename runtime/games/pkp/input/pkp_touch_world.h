// SPDX-License-Identifier: GPL-3.0-or-later
// Touch input, the world finger (pkp_touch_world.cpp): in touch mode Full a tap (A) and a hold (the move aimed at the finger), in both
// touch modes a drag that turns the camera (input/pkp_touch_move.h camera_drag), and the render view the finger rays go through. Also
// the finger record input/pkp_touch.cpp keeps for every finger (Track) and what the world fingers press in a frame (Out), shared with
// the stick and the camera (input/pkp_touch_move.h). Main thread, except capture().
#pragma once
#include <cstddef>
#include <cstdint>

#include "play_game.h"

namespace nxrt::games::pkp::touch_world {

constexpr uint64_t kMs = 1000000;

// Dead: no gesture (a third world finger, or one whose gesture a screen change ended); Edge: no gesture, landed in the edge band;
// Grown: in the world on a prompt's grown thumb margin, undecided: a tap there is the prompt, anything else its `fallback` side
enum class Side { Menu, Stick, World, Dead, Edge, Grown, Photo };
const char* side_name(Side s);
enum class Gesture { Pending, Camera, Hold };

struct Track {
    uint64_t id = 0;
    Side side = Side::Dead;
    Gesture gesture = Gesture::Pending;
    float u0 = 0, v0 = 0, u = 0, v = 0;   // where it landed (the stick's centre, moved along by a thumb past the edge), now
    uint64_t down_ns = 0;
    float lu = 0, lv = 0;                 // where it landed (kept)
    play::Act act = play::Act::None;      // Grown: the prompt's button
    Side fallback = Side::Dead;           // Grown: the side it would have had without the grown margin
};

// What the world fingers press this frame.
struct Out {
    float lx = 0, ly = 0, tx = 0, ty = 0;
    uint64_t held = 0;
    bool dragging = false, aiming = false;
};

void install(play::GameHost* host);   // the host the taps pulse through (null at remove)
// Game thread, every game-frame tick of a touch mode: the render view the finger rays go through.
void capture(uint64_t base);
// The world finger; pu, pv: its point at the previous frame (the camera turns by the finger's speed). full: touch mode Full (else
// Surfaces: no hold, no tap; a Pending finger stays Pending until it moves past the slop, however long it is down).
void world_finger(Track& t, const play::Finger& f, float pu, float pv, float dt, uint64_t now, bool full, Out& o);
void keep_aim(uint64_t now);          // a hold lifted: the finger's aim is kept for the action's start
void aim_frame(bool aiming, uint64_t now);   // the frame's end: kept while a finger aims, cleared once its keep ran out
void clear_aim();                     // the finger's aim pointer cleared (when set)

}  // namespace nxrt::games::pkp::touch_world
