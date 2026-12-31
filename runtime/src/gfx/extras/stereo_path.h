// SPDX-License-Identifier: GPL-3.0-or-later
// The room's way between the game's pictures, as plain logic (stereo_show.cpp glide).
//
// A picture is seen 80 to 200 ms after its camera was set, so the cameras of the next frames are known by then: the room moves along them, at the time
// they were set plus a delay that changes only slowly. Even at every refresh, however unevenly the pictures come, and it never goes past where the
// character really stopped.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "nxrt/vr.h"

namespace nxrt::extras::stereo {

struct Seat { bool set = false; uint64_t frame = 0; double at = 0; vr::Stage stage; };   // at: when that frame of the game began, seconds

class RoomWay {
public:
    bool moves = false;   // the room is on its way somewhere: the eyes are worth drawing at every refresh

    // Where the room is at `now`. mine: of the picture that is shown, first seen now if `fresh`; known: the seats set last, in any order; head: in the
    // room, metres, what a turn goes about.
    vr::Stage step(const Seat& mine, const Seat* known, int n, const float head[3], double now, bool fresh) {
        const double age = now - mine.at;
        if (fresh) {
            const bool anew = !seen_ || mine.stage.id != id_ || std::fabs(age - delay_) > 0.12;
            delay_ = anew ? age : delay_ + 0.1 * (age - delay_);
            if (!anew && now - came_ < 0.3) gap_ += 0.15 * (now - came_ - gap_);
            seen_ = true, id_ = mine.stage.id, came_ = now;
        }
        // Not far from the picture's own moment: what its camera did not see is missing at the rims. In a freeze it comes to rest within 40 ms.
        const double most = std::clamp(1.3 * gap_, 0.05, 0.1);
        double t = std::max(now - delay_ - mine.at, -0.06);
        if (t > most) t = most + 0.04 * (1.0 - std::exp((most - t) / 0.04));
        t += mine.at;

        Seat a = mine, b = mine;   // the ones before and after t; one that was cut to is not on the way
        for (bool on = true; on;) {   // forward, frame by frame
            on = false;
            for (int i = 0; i < n; ++i)
                if (b.at < t && follows(b, known[i])) { a = b, b = known[i], on = true; break; }
        }
        if (t < mine.at)
            for (int i = 0; i < n; ++i)
                if (follows(known[i], mine)) a = known[i];
        moves = false;
        if (b.at <= a.at) return mine.stage;
        const float k = static_cast<float>(std::clamp((t - a.at) / (b.at - a.at), 0.0, 1.0));
        vr::Stage out = mine.stage;
        const float turn = std::remainder(std::atan2(b.stage.fx, b.stage.fz) - std::atan2(a.stage.fx, a.stage.fz), 6.2831853f);
        const float yaw = std::atan2(a.stage.fx, a.stage.fz) + k * turn;
        if (turn != 0) out.fx = std::sin(yaw), out.fz = std::cos(yaw);
        else out.fx = a.stage.fx, out.fz = a.stage.fz;
        float ha[3], hb[3], h[3], far_off = 0;
        a.stage.turn(head, ha), b.stage.turn(head, hb), out.turn(head, h);
        for (int i = 0; i < 3; ++i) {
            const float from = a.stage.at[i] + ha[i] * out.units, to = b.stage.at[i] + hb[i] * out.units;
            out.at[i] = from + k * (to - from) - h[i] * out.units;
            far_off += (to - from) * (to - from);
        }
        moves = std::sqrt(far_off) > 0.05f * out.units * static_cast<float>(b.at - a.at) || std::fabs(turn) > 1e-3f;   // 5 cm a second
        return out;
    }

private:
    static bool follows(const Seat& a, const Seat& b) {
        return a.set && b.set && b.frame == a.frame + 1 && b.at > a.at && a.stage.id == b.stage.id && a.stage.cut == b.stage.cut && a.stage.units == b.stage.units;
    }
    bool seen_ = false;
    uint32_t id_ = 0;
    double delay_ = 0, came_ = 0, gap_ = 0.05;
};

}  // namespace nxrt::extras::stereo
