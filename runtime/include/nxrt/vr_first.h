// SPDX-License-Identifier: GPL-3.0-or-later
// The First view's comfort as plain arithmetic: how the head follows a jump, how far the vignette closes.
#pragma once
#include <algorithm>
#include <cmath>

namespace nxrt::vr {

// The height of the room over the world. On the ground it goes with the character at once, slopes and small steps too; a jump, a fall and a lift onto a new block are
// followed slowly, until it has caught up. World units, 100 a metre.
struct HeadRise {
    static constexpr float kStep = 30, kThere = 3, kQuick = 0.08f, kLag = 200;   // kLag: the most it stays behind
    static constexpr float kLow = 40;                                            // over the feet at least: never inside the block that is climbed
    bool slow = false;

    // now: the room's height; eyes, feet: the character's; air: off the ground; seconds: of the slow way (0: none).
    // blocked(y): the head would be in something solid there. Only asked for above the character's own eyes, whom a ceiling has already stopped.
    template <class Blocked>
    float step(float now, float eyes, float feet, bool air, float seconds, float dt, const Blocked& blocked) {
        const float off = std::fabs(eyes - now);
        slow = seconds > 0 && (air || off > kStep || (slow && off > kThere));
        now += (eyes - now) * (1 - std::exp(-dt / (slow ? seconds : kQuick)));
        now = std::max(std::clamp(now, eyes - kLag, eyes + kLag), std::min(feet + kLow, eyes));
        if (now <= eyes + kThere) return now;
        for (int i = 0; i < 6; ++i)
            if (const float y = now + (eyes - now) * static_cast<float>(i) / 6; !blocked(y)) return y;
        return eyes;
    }
};

// How far the vignette closes, 0..1, when the player asked for `set` (0..1): from standing still to walking, on to running, all of it in a jump. speed: metres a second.
inline float closes(float speed, float set, bool jump) {
    constexpr float kWalk = 0.78f;
    if (jump) return 1;
    const float walk = std::max(kWalk, set), run = std::clamp((speed - 3.9f) / 0.7f, 0.f, 1.f);   // a walk is 3.6, a run 5
    return std::clamp((speed - 0.2f) / 1.2f, 0.f, 1.f) * (walk + (1 - walk) * run);
}

}  // namespace nxrt::vr
