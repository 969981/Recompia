// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: what a hand feels, as short rows of pulses: a click at the press, the thump when the thing arrives. Pure logic, no OpenXR.
#pragma once
#include <cstdint>
#include <initializer_list>

namespace nxrt::os::xr {
struct Pulse { int at; float strength; int ms; };   // milliseconds from the beginning

class Pulses {   // of one hand. A new row takes the place of what is left of the one before
public:
    void start(std::initializer_list<Pulse> row, uint64_t now) {
        n_ = i_ = 0, from_ = now;
        for (const Pulse& p : row) if (n_ < kMost) row_[n_++] = p;
    }
    void stop() { n_ = i_ = 0; }
    bool idle() const { return i_ >= n_; }
    const Pulse* due(uint64_t now) {   // the next one whose time has come, once
        if (idle() || now < from_ + static_cast<uint64_t>(row_[i_].at) * 1'000'000) return nullptr;
        return &row_[i_++];
    }

private:
    static constexpr int kMost = 4;
    Pulse row_[kMost]{};
    int n_ = 0, i_ = 0;
    uint64_t from_ = 0;
};

class Notches {   // of a trigger: 1 as it passes the half, 2 as it is all the way in, each again only after it was let out a good way
public:
    int step(float pull) {
        if (pull < .35f) half_ = false;
        if (pull < .70f) full_ = false;
        if (pull >= .95f && !full_) return half_ = full_ = true, 2;
        if (pull > .5f && !half_) return half_ = true, 1;
        return 0;
    }

private:
    bool half_ = false, full_ = false;
};
}  // namespace nxrt::os::xr
