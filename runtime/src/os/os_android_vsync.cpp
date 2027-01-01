// SPDX-License-Identifier: GPL-3.0-or-later
// os_android_vsync.cpp: the display's upcoming vsyncs from Choreographer frame timelines (nxrt/vsync_timeline.h). Android only (the CMake
// filter on os_android_*.cpp). A thread of its own prepares a looper, takes its AChoreographer and posts a vsync callback that posts
// itself again every vsync, so the timeline is at most one refresh old. AChoreographer_postVsyncCallback and the
// AChoreographerFrameCallbackData_* getters are API 33 and looked up at run time (the app's floor is API 30); getInstance and the looper
// are API 24. Nothing here touches the window or the swapchain: the callback only copies numbers under a mutex.
#if defined(__ANDROID__)
#include "nxrt/vsync_timeline.h"

#include <android/choreographer.h>
#include <android/looper.h>
#include <dlfcn.h>
#include <time.h>

#include <algorithm>
#include <mutex>
#include <thread>

#include "nxrt/log.h"

namespace nxrt::vsync {
namespace {

constexpr const char* kTag = "vsync";

struct Api {
    void (*post)(AChoreographer*, AChoreographer_vsyncCallback, void*) = nullptr;
    size_t (*length)(const AChoreographerFrameCallbackData*) = nullptr;
    int64_t (*expected)(const AChoreographerFrameCallbackData*, size_t) = nullptr;
    int64_t (*deadline)(const AChoreographerFrameCallbackData*, size_t) = nullptr;
    bool load() {
        post = reinterpret_cast<decltype(post)>(dlsym(RTLD_DEFAULT, "AChoreographer_postVsyncCallback"));
        length = reinterpret_cast<decltype(length)>(dlsym(RTLD_DEFAULT, "AChoreographerFrameCallbackData_getFrameTimelinesLength"));
        expected = reinterpret_cast<decltype(expected)>(dlsym(RTLD_DEFAULT, "AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos"));
        deadline = reinterpret_cast<decltype(deadline)>(dlsym(RTLD_DEFAULT, "AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos"));
        return post && length && expected && deadline;
    }
};

Api g_api;
std::mutex g_mu;          // g_tl
Timeline g_tl;
uint64_t g_count = 0;     // callbacks (looper thread only)

int64_t mono_ns() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000ll + ts.tv_nsec;
}

void on_vsync(const AChoreographerFrameCallbackData* d, void* user) {
    auto* choreo = static_cast<AChoreographer*>(user);
    Timeline t;
    t.n = static_cast<int>(std::min<size_t>(Timeline::kMax, g_api.length(d)));
    for (int i = 0; i < t.n; ++i) {
        t.present[i] = g_api.expected(d, static_cast<size_t>(i));
        t.deadline[i] = g_api.deadline(d, static_cast<size_t>(i));
    }
    t.period = t.n > 1 ? t.present[1] - t.present[0] : 0;
    t.at = mono_ns();
    if (t.n > 1 && t.period > 0) {   // one timeline gives no period: the last good one stays
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_tl.period != t.period)
            NXLOG_I(kTag, "choreographer timeline: %d vsyncs listed, period %.3f ms, deadline %.2f ms before presentation",
                    t.n, static_cast<double>(t.period) * 1e-6, static_cast<double>(t.present[0] - t.deadline[0]) * 1e-6);
        g_tl = t;
    }
    if (++g_count == 1) NXLOG_I(kTag, "choreographer timeline: first vsync callback, %d timelines", t.n);
    g_api.post(choreo, on_vsync, choreo);
}

void looper_main() {
    log_set_thread_name("vsync-timeline");
    ALooper_prepare(0);
    AChoreographer* choreo = AChoreographer_getInstance();
    if (!choreo) {
        NXLOG_W(kTag, "choreographer timeline: no AChoreographer on the looper thread");
        return;
    }
    g_api.post(choreo, on_vsync, choreo);
    for (;;) ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
}

}  // namespace

void start() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (!g_api.load()) {
            NXLOG_I(kTag, "choreographer timeline: not on this Android version (API 33+), callers keep their own estimate");
            return;
        }
        NXLOG_I(kTag, "choreographer timeline: looper thread started");
        std::thread(looper_main).detach();
    });
}

bool latest(Timeline* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_tl.n < 2 || mono_ns() - g_tl.at > 100000000ll) return false;
    *out = g_tl;
    return true;
}

}  // namespace nxrt::vsync
#endif  // __ANDROID__
