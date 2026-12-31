// SPDX-License-Identifier: GPL-3.0-or-later
// The Table view's clean edge: around its border the model is no higher than a few blocks over the character's feet, further in it may rise
// like a flat pyramid, so whatever side one looks from no hill or wall stands before what is behind it. The ground over that is pressed down to it: its
// tops stay as they are, only lower, and there are no holes. What stands on such ground is left out. The game layer says where, the replay does it.
#pragma once
#include <algorithm>
#include <cmath>
#include <mutex>

namespace nxrt::vr {
struct Press {
    static constexpr float kSlope = 0.55f;   // a lower eye than this is no longer over the model
    float x = 0, z = 0, half = 0, rim = 0;   // the model's middle, half a side (0: off) and the height at its border, world units
    float in(float at_x, float at_z) const { return std::max(half - std::max(std::fabs(at_x - x), std::fabs(at_z - z)), 0.f); }   // how far inside
    float limit(float at_x, float at_z) const { return rim + kSlope * in(at_x, at_z); }
    // What was higher stays higher, by less and less: 30 units at most at the border, a third of a block, 94 in the middle of a large model.
    float height(float at_x, float y, float at_z) const {
        const float over = y - limit(at_x, at_z);
        return over <= 0 ? y : y - over + (30 + 0.02f * in(at_x, at_z)) * over / (over + 1500);
    }
    bool leaves_out(float at_x, float y, float at_z) const { return half > 0 && y > limit(at_x, at_z) + 20; }
    bool operator==(const Press&) const = default;
};
inline std::mutex press_lock;
inline Press press_is;
inline void set_press(const Press& p) { std::lock_guard<std::mutex> lk(press_lock); press_is = p; }
inline Press press() { std::lock_guard<std::mutex> lk(press_lock); return press_is; }
}  // namespace nxrt::vr
