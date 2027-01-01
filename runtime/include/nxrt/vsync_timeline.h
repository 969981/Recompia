// SPDX-License-Identifier: GPL-3.0-or-later
// The display's upcoming vsyncs (src/os/os_android_vsync.cpp): Android 13+ Choreographer frame timelines (AChoreographer_postVsyncCallback),
// read on a looper thread of their own. Each callback lists several future vsyncs with their expected presentation time and their deadline
// (when a buffer must be queued and done on the GPU to make that vsync), CLOCK_MONOTONIC ns: the clock of VK_GOOGLE_display_timing's
// desiredPresentTime. The compositor shows a timed buffer on the first vsync whose expected time is after the asked time, so asking
// expected - period / 2 lands on that vsync with up to half a refresh of error either way (AOSP SurfaceFlinger latch rule, Swappy).
// Off Android, and before API 33, there is no timeline: latest() is false and callers keep their own estimate.
#pragma once

#include <cstdint>

namespace nxrt::vsync {

struct Timeline {
    static constexpr int kMax = 8;
    int n = 0;                       // timelines listed (1..kMax)
    int64_t present[kMax] = {};      // expected presentation time of each, ascending
    int64_t deadline[kMax] = {};     // its deadline
    int64_t period = 0;              // present[1] - present[0] (follows a 60 / 120 Hz switch at the next callback)
    int64_t at = 0;                  // when the callback ran
};

inline int64_t floor_div(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
// The vsync slot nearest t (on the grid present[0] + k * period beyond the listed ones), never one at or before not_before.
inline int64_t nearest_present(const Timeline& tl, int64_t t, int64_t not_before) {
    if (tl.n <= 0 || tl.period <= 0) return 0;
    const int64_t p0 = tl.present[0];
    int64_t k = floor_div(t - p0 + tl.period / 2, tl.period);
    if (p0 + k * tl.period <= not_before) k = floor_div(not_before - p0, tl.period) + 1;
    return k >= 0 && k < tl.n ? tl.present[k] : p0 + k * tl.period;
}
// The first vsync slot whose deadline is at or after ready (the earliest a buffer done by then can be shown).
inline int64_t first_reachable(const Timeline& tl, int64_t ready) {
    if (tl.n <= 0 || tl.period <= 0) return 0;
    for (int i = 0; i < tl.n; ++i)
        if (tl.deadline[i] >= ready) return tl.present[i];
    const int64_t lead = tl.present[0] - tl.deadline[0];   // deadline to presentation, the same for every vsync
    const int64_t k = (ready + lead - tl.present[0] + tl.period - 1) / tl.period;
    return tl.present[0] + k * tl.period;
}

#if defined(__ANDROID__)
void start();                        // starts the looper thread (once; a no-op before API 33, logged)
bool latest(Timeline* out);          // the newest timeline; false: none yet, or older than 100 ms (in the background, no vsyncs)
#else
inline void start() {}
inline bool latest(Timeline*) { return false; }
#endif

}  // namespace nxrt::vsync
