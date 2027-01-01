// SPDX-License-Identifier: GPL-3.0-or-later
// os_android_memory.h: Android's memory warnings to the app (ComponentCallbacks2.onTrimMemory levels and onLowMemory), for the runtime's
// parts that can give memory back (frame generation's images, extras/framegen.cpp). The host activity keeps the worst warning since the
// last take for takeMemoryWarning()I, read by name over JNI like takeAppMessage (os_android_app_message.cpp); SDL's own low-memory event
// carries no level. Levels as Android's: 5 RUNNING_MODERATE, 10 RUNNING_LOW, 15 RUNNING_CRITICAL, 20 UI_HIDDEN, 40 BACKGROUND,
// 60 MODERATE, 80 COMPLETE; kLowMemory: onLowMemory. Android 14 (API 34) stopped sending the RUNNING_ levels to apps. Off Android
// take_warning() is 0 (no host app).
#pragma once

namespace nxrt::os::memory {

constexpr int kRunningLow = 10;
constexpr int kUiHidden = 20;
constexpr int kLowMemory = 100;

inline const char* warning_name(int level) {
    switch (level) {
        case 5: return "running moderate";
        case 10: return "running low";
        case 15: return "running critical";
        case 20: return "UI hidden";
        case 40: return "background";
        case 60: return "moderate";
        case 80: return "complete";
        case kLowMemory: return "low memory";
        default: return "other";
    }
}

#if defined(__ANDROID__)
// The worst warning since the last call (0: none, or no host app), cleared. One JNI round trip: poll it a few times a second at most.
int take_warning();
// MemAvailable of /proc/meminfo in bytes (0 if it cannot be read): the memory the system can give without swapping or closing apps.
// Android 14 and later send apps no RUNNING_ levels, so this is the warning that still arrives before the low-memory killer acts.
unsigned long long available();
#else
inline int take_warning() { return 0; }
inline unsigned long long available() { return 0; }
#endif

}  // namespace nxrt::os::memory
