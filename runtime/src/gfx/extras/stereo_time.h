// SPDX-License-Identifier: GPL-3.0-or-later
// Which of the last cameras the game set a picture was drawn with, as plain logic (stereo.cpp match_head).
#pragma once
#include <cstdint>

namespace nxrt::extras::stereo {

struct SetCamera {
    double off = 1e9;     // how far it is from the picture's camera, squared
    uint64_t frame = 0;   // the game's frame it was set in
    double when = 0;
};

// The place in c, -1: none within `most`. A head and a character at rest make many the same: then the game's frame decides. The drawing comes a fixed
// number of frames after the setting; `behind` is that number, learned (-1: not yet) from the pictures only one frame's camera fits. Without it the newest.
inline int pick_camera(const SetCamera* c, int n, double most, uint64_t frame, int64_t& behind) {
    constexpr double kSame = 1e-3;   // the camera comes back from the game's matrices, some thousandths of a unit off
    double least = most;
    for (int i = 0; i < n; ++i) least = c[i].off < least ? c[i].off : least;
    if (least >= most) return -1;
    int best = -1;
    bool one = true, before = false;
    const auto due = [&](int i) { return behind >= 0 && c[i].frame + static_cast<uint64_t>(behind) == frame; };
    for (int i = 0; i < n; ++i) {
        if (c[i].off > least + kSame) continue;
        if (best < 0) { best = i; continue; }
        one &= c[i].frame == c[best].frame;
        if (due(i) != due(best) ? due(i) : c[i].when > c[best].when) best = i;
    }
    for (int i = 0; i < n; ++i) before |= c[i].off < 1e9 && c[i].frame + 1 == c[best].frame;   // and it does not fit, or there were two
    if (one && before && frame >= c[best].frame && frame - c[best].frame < 8) behind = static_cast<int64_t>(frame - c[best].frame);
    return best;
}

}  // namespace nxrt::extras::stereo
