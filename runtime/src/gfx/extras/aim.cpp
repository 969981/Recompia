// SPDX-License-Identifier: GPL-3.0-or-later
// Building with the controllers (nxrt/vr.h Hand, Aim): what passes between the headset's side and the game's.
#include <chrono>
#include <mutex>
#include <string>

#include "nxrt/config.h"
#include "nxrt/vr.h"
#if defined(__ANDROID__)
#include "../../os/os_android_xr.h"
#else
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../../os/xr_controls.h"
#endif

namespace nxrt::vr {
namespace {
std::mutex g_mu;
Aim g_aim[2];
using Clock = std::chrono::steady_clock;
Clock::time_point g_aim_at[2];
constexpr std::chrono::seconds kStale{1};   // the game says nothing any more (a load, a menu); longer than its slow frames
}  // namespace

bool hand(int side, Hand& out) {
    out = {};
#if defined(__ANDROID__)
    os::XrHand h;
    if (!headset() || placing() || !os::xr_hand(side, h)) return false;   // a hand that puts the Table down does not build
    out.there = true, out.trigger = h.trigger, out.grip = h.grip, out.point = h.point, out.quiet = h.quiet;
    for (int i = 0; i < 3; ++i) out.from[i] = h.from[i], out.dir[i] = h.dir[i];
    return true;
#else
    (void)side;
    return false;   // no hands without a headset
#endif
}

bool on_screen(int side, float uv[2]) {
#if defined(__ANDROID__)
    return headset() && os::xr_on_panel(side, uv);
#else
    (void)side, (void)uv;
    return false;
#endif
}

void aim_set(int side, const Aim& aim) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_aim[side & 1] = aim;
    g_aim_at[side & 1] = Clock::now();
}

bool aim(int side, Aim& out) {
    std::lock_guard<std::mutex> lk(g_mu);
    out = g_aim[side & 1];
    const Clock::time_point at = g_aim_at[side & 1];
    return at != Clock::time_point{} && Clock::now() - at < kStale;
}
}  // namespace nxrt::vr
