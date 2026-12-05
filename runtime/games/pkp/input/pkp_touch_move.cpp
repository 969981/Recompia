// SPDX-License-Identifier: GPL-3.0-or-later
// Touch input, the stick and the camera (pkp_touch_move.h).
//   stick   (touch mode Full) a finger landing in the left kStickZone of the picture, or in the margin beside it (u < kStickMargin),
//           when none is the stick yet: the left stick, centred where it landed and following a thumb that runs past its edge; pushed
//           to the edge it also holds B (run). A thumb meant for the stick lands up to u 0.41, past the zone: in the margin a tap
//           presses nothing (logged, a world A there would be a stray press) and a drag drives the stick, as a thumb there means
//   camera  a world finger that moved past the slop: the right stick by the finger's speed
// The camera's speed and inverts are [pkp] touch_camera_speed / _invert_x / _invert_y in both touch modes, read again when the
// settings' generation moved. Logs: "world touch: camera speed ..." (the camera keys, read at the first touch frame and at every
// settings change).
#include "input/pkp_touch_move.h"
#include "core/pkp_settings.h"
#include "ui/pkp_touch_map.h"

#include <algorithm>
#include <cmath>

#include "nxrt/log.h"

namespace nxrt::games::pkp::touch_move {
namespace {

using play::Act;

constexpr const char* kTag = "touch";
// tuning (distances in picture heights)
constexpr float kStickZone = 0.38f;          // of the picture's width: a finger landing left of it is the stick
constexpr float kStickRadius = 0.11f;        // full deflection
constexpr float kStickDead = 0.18f;          // of the radius
constexpr float kRunAt = 0.97f;              // deflection from which B (run) is held
constexpr float kSlop = touch_map::kTapSlop;   // a finger that moved less than this has not moved
constexpr uint64_t kTapNs = touch_map::kTapNs;
constexpr float kCamFull = 1.2f;             // finger speed (heights per second) of a full right stick at touch_camera_speed 100
constexpr float kCamSmooth = 0.5f, kCamDead = 0.02f, kPadDead = 0.12f;
constexpr float kPhotoDead = 0.26f;          // the photo camera ignores |stick| <= 0.25 (input/pkp_photo_camera.cpp): a slow drag still turns

struct State {
    float cam_x = 0, cam_y = 0;
    uint32_t cam_gen = ~0u;                // settings::generation() the camera keys below were read at
    float cam_speed = 0.f, cam_sx = 1.f, cam_sy = 1.f;   // touch_camera_speed / 100 (0 until the first frame reads the keys); -1 for an inverted axis
};
State g;

}  // namespace

void camera_keys() {
    if (const uint32_t gen = settings::generation(); gen != g.cam_gen) {
        g.cam_gen = gen;
        g.cam_speed = static_cast<float>(settings::get_int(settings::Key::TouchCameraSpeed)) / 100.f;
        g.cam_sx = settings::get_bool(settings::Key::TouchCameraInvertX) ? -1.f : 1.f;
        g.cam_sy = settings::get_bool(settings::Key::TouchCameraInvertY) ? -1.f : 1.f;
        NXLOG_I(kTag, "world touch: camera speed %.0f%%, invert x %d y %d", g.cam_speed * 100.f, g.cam_sx < 0 ? 1 : 0, g.cam_sy < 0 ? 1 : 0);
    }
}

void stick_finger(touch_world::Track& t, const play::Finger& f, touch_world::Out& o) {
    if (!f.down) {
        const bool tap = f.up_ns - t.down_ns <= kTapNs && std::hypot((t.u - t.lu) * f.aspect, t.v - t.lv) <= kSlop;
        if (tap && t.lu >= kStickZone)
            NXLOG_D(kTag, "world touch: tap at %.3f,%.3f -> nothing (beside the stick zone, u < %.2f)", t.lu, t.lv, kStickMargin);
        return;
    }
    const float dx = (t.u - t.u0) * f.aspect, dy = t.v - t.v0, dist = std::hypot(dx, dy);
    if (dist > kStickRadius) {   // the centre follows a thumb that runs past the edge
        const float k = (dist - kStickRadius) / dist;
        t.u0 += dx * k / f.aspect;
        t.v0 += dy * k;
    }
    const float len = std::min(1.f, dist / kStickRadius);
    if (len <= kStickDead || dist <= 0) return;
    o.lx = dx / dist * len;
    o.ly = -dy / dist * len;
    if (len >= kRunAt) o.held |= 1ull << static_cast<int>(Act::BtnB);
}

void camera_drag(const touch_world::Track& t, const play::Finger& f, float pu, float pv, float dt, touch_world::Out& o) {
    o.dragging = true;
    o.tx = (t.u - pu) * f.aspect / dt / kCamFull * g.cam_speed * g.cam_sx;
    o.ty = -(t.v - pv) / dt / kCamFull * g.cam_speed * g.cam_sy;
}

void photo_look(float vx, float vy, touch_world::Out& o) {
    o.dragging = true;
    o.tx = vx / kCamFull * g.cam_speed * g.cam_sx;
    o.ty = -vy / kCamFull * g.cam_speed * g.cam_sy;
}

void camera(const touch_world::Out& o, bool photo, float* rx, float* ry) {
    const float lift = photo ? kPhotoDead : kPadDead;
    float tx = o.dragging ? o.tx : 0.f, ty = o.dragging ? o.ty : 0.f;
    if (const float len = std::hypot(tx, ty); len > 1.f) { tx /= len; ty /= len; }
    g.cam_x += (tx - g.cam_x) * kCamSmooth;
    g.cam_y += (ty - g.cam_y) * kCamSmooth;
    *rx = *ry = 0;
    const float r = std::hypot(g.cam_x, g.cam_y);
    if (r < kCamDead) {
        g.cam_x = g.cam_y = 0;
        return;
    }
    const float k = (lift + (1.f - lift) * r) / r;
    *rx = std::clamp(g.cam_x * k, -1.f, 1.f);
    *ry = std::clamp(g.cam_y * k, -1.f, 1.f);
}

void stop_camera() { g.cam_x = g.cam_y = 0; }

void reset() {
    g.cam_x = g.cam_y = 0;
    g.cam_gen = ~0u;
}

}  // namespace nxrt::games::pkp::touch_move
