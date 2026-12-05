// SPDX-License-Identifier: GPL-3.0-or-later
// Touch input, the world finger (pkp_touch_world.h). One world finger at a time (the stick is input/pkp_touch_move.h):
//   lifted within kTapNs without moving   a tap: A, unless it landed in the stick's margin (a second finger while
//                                          another is the stick), or A is on a prompt (touch_map::a_on_prompt: an in-hand item's actions
//                                          are tapped themselves, a stray tap must not press them), or it was down for
//                                          less than kMinTapNs by its own times (a phantom contact, not a finger)
//   held still kHoldNs                     ZR held while it stays down (use the move), aimed at the block under the finger
//                                          (aim::set_pointer; the ray follows a sliding finger)
//   moved first                            the camera: the right stick by the finger's speed (input/pkp_touch_move.h camera_drag)
// In touch mode Surfaces a world finger that moved past the slop is the camera and nothing else (a tap presses nothing, logged
// "-> nothing (mode 1)"; a hold starts nothing).
// Logs: "world touch: tap ...", "world touch: hold ..."; the aim module logs the cell an action starts aimed at while the finger aims.
#include "input/pkp_touch_world.h"
#include "input/pkp_aim.h"
#include "input/pkp_touch_move.h"
#include "render/pkp_view_projection.h"
#include "ui/pkp_touch_map.h"

#include <cmath>
#include <mutex>

#include "nxrt/log.h"

namespace nxrt::games::pkp::touch_world {
namespace {

using play::Act;

constexpr const char* kTag = "touch";
constexpr float kSlop = touch_map::kTapSlop;   // a finger that moved less than this has not moved
constexpr uint64_t kTapNs = touch_map::kTapNs, kHoldNs = 230 * kMs;
constexpr uint64_t kAimKeepNs = 150 * kMs;   // the finger's aim outlives a hold by this (the action's start reads it)
constexpr uint64_t kMinTapNs = touch_map::kMinTapNs;

struct State {
    play::GameHost* host = nullptr;
    uint64_t aim_until = 0;                // the finger's aim is cleared after aim_until (0: not set)
    std::mutex view_m;
    view_projection::View view;            // captured by the game-frame tick
};
State g;

bool finger_ray(float u, float v, float o[3], float d[3]) {
    view_projection::View vw;
    {
        std::lock_guard<std::mutex> lock(g.view_m);
        vw = g.view;
    }
    return view_projection::picture_ray(vw, u, v, o, d);
}

}  // namespace

const char* side_name(Side s) {
    static const char* const kNames[] = {"menu", "stick", "world", "none", "edge", "grown", "photo"};
    return kNames[static_cast<int>(s)];
}

void install(play::GameHost* host) { g.host = host; }

void capture(uint64_t base) {
    const view_projection::View v = view_projection::capture(base, 0);
    std::lock_guard<std::mutex> lock(g.view_m);
    g.view = v;
}

void world_finger(Track& t, const play::Finger& f, float pu, float pv, float dt, uint64_t now, bool full, Out& o) {
    if (t.gesture == Gesture::Pending && std::hypot((t.u - t.u0) * f.aspect, t.v - t.v0) > kSlop) t.gesture = Gesture::Camera;
    if (full && t.gesture == Gesture::Pending && f.down && now - t.down_ns >= kHoldNs) {
        t.gesture = Gesture::Hold;
        NXLOG_D(kTag, "world touch: hold at %.3f,%.3f -> ZR, the move aimed at the finger", t.u, t.v);
    }
    if (f.down) {
        if (t.gesture == Gesture::Hold) {
            float org[3], dir[3];
            if (finger_ray(t.u, t.v, org, dir)) {
                aim::set_pointer(org, dir);
                o.aiming = true;
            }
            o.held |= 1ull << static_cast<int>(Act::BtnZR);
        } else if (t.gesture == Gesture::Camera) {
            touch_move::camera_drag(t, f, pu, pv, dt, o);
        }
        return;
    }
    const uint64_t held = f.up_ns - t.down_ns;
    if (!full) {
        if (t.gesture == Gesture::Pending && held <= kTapNs) NXLOG_D(kTag, "world touch: tap at %.3f,%.3f -> nothing (mode 1)", t.lu, t.lv);
    } else if (t.gesture == Gesture::Pending && held < kMinTapNs) {
        NXLOG_D(kTag, "world touch: tap at %.3f,%.3f -> nothing (down %.1f ms, under %llu ms)", t.u, t.v, static_cast<double>(held) / kMs,
                static_cast<unsigned long long>(kMinTapNs / kMs));
    } else if (t.gesture == Gesture::Pending && held <= kTapNs && t.lu < touch_move::kStickMargin) {
        NXLOG_D(kTag, "world touch: tap at %.3f,%.3f -> nothing (beside the stick zone, u < %.2f)", t.lu, t.lv, touch_move::kStickMargin);
    } else if (t.gesture == Gesture::Pending && held <= kTapNs) {
        const bool prompt = touch_map::a_on_prompt();
        if (!prompt) g.host->pulse(Act::BtnA);
        NXLOG_D(kTag, "world touch: tap at %.3f,%.3f (down %.0f ms) -> %s", t.u, t.v, static_cast<double>(held) / kMs,
                prompt ? "nothing (A is on a prompt, or no current picture)" : "A");
    }
}

void keep_aim(uint64_t now) { g.aim_until = now + kAimKeepNs; }

void aim_frame(bool aiming, uint64_t now) {
    if (aiming) g.aim_until = now + kAimKeepNs;
    else if (g.aim_until && now > g.aim_until) clear_aim();
}

void clear_aim() {
    if (g.aim_until) aim::clear_pointer();
    g.aim_until = 0;
}

}  // namespace nxrt::games::pkp::touch_world
