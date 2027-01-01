// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: what one controller feels, as plain logic: awake, glad, refused, tired, asleep (xr_hands.cpp feeds it, xr_volt.h makes a look of it).
#pragma once
#include <cstdint>
#include <utility>

namespace nxrt::os::xr {
struct Spirit {
    enum Face { Open, Blink, Happy, No, Drowsy, Asleep };
    static constexpr double kHappy = 0.8, kNo = 0.4, kDrowsy = 60, kAsleep = 150;   // seconds
    struct In {
        bool aims = false;             // `good` and `bad` are known now
        uint32_t good = 0, bad = 0;    // count up: a thing was taken or placed; a press could not do it
        bool busy = false;             // the hand presses, pushes or points
        bool gone = false;             // its controller sleeps
    };
    // The face, and from bit 3 on the step of its movement, 0..3. now: seconds.
    int step(const In& in, double now, bool calm, double drowsy = kDrowsy, double asleep = kAsleep) {   // calm: the one of the left hand, which takes its time
        if (in.busy || !idle_since_) {
            if (now - idle_since_ > asleep && idle_since_) blink_ = now;   // it wakes with a blink
            idle_since_ = now;
        }
        if (in.aims) {
            const bool good = std::exchange(good_, in.good) != in.good, bad = std::exchange(bad_, in.bad) != in.bad;
            if (std::exchange(known_, true) && (good || bad)) mood_ = good ? Happy : No, mood_at_ = now;
        }
        if (in.gone) return Asleep;
        const double t = now - mood_at_;
        if (mood_ == Happy && t < kHappy) return Happy | (t < 0.08 ? 0 : t < 0.2 ? 1 : t < kHappy - 0.12 ? 2 : 3) << 3;
        if (mood_ == No && t < kNo) return No | (t < 0.08 ? 1 : t < 0.16 ? 2 : t < 0.24 ? 3 : 0) << 3;
        mood_ = Open;
        const double idle = now - idle_since_;
        if (idle > asleep) return Asleep;
        if (now >= blink_ + (calm ? 0.2 : 0.12)) {   // the next one in 4 to 9 s, never both hands in step
            seed_ = seed_ * 1664525u + (calm ? 1013904223u : 12345u);
            blink_ = now + 4 + 5 * static_cast<double>(seed_ >> 8) / 16777216.0;
        }
        if (now >= blink_ && !in.busy) return Blink;
        return idle > drowsy ? Drowsy : Open;
    }

private:
    uint32_t good_ = 0, bad_ = 0, seed_ = 1;
    bool known_ = false;
    int mood_ = Open;
    double mood_at_ = -10, idle_since_ = 0, blink_ = -10;
};
}  // namespace nxrt::os::xr
