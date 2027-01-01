// SPDX-License-Identifier: GPL-3.0-or-later
// os_android_memory.cpp: Android's memory warnings (os_android_memory.h). The runtime's source glob also hands this file to Windows
// builds (no os_android_ filter there): it compiles to nothing.
#if defined(__ANDROID__)

#include "os_android_memory.h"

#include <SDL3/SDL_system.h>   // SDL_GetAndroidJNIEnv, SDL_GetAndroidActivity: SDL owns the JVM attachment of each thread
#include <jni.h>

#include <cstdio>

#include "nxrt/log.h"

namespace nxrt::os::memory {

// The activity's takeMemoryWarning()I. An activity without the method (another host app) is asked once; the method id is looked up once
// (stable for the activity's class). Every JNI call is checked for a pending exception before the next one (CheckJNI aborts otherwise);
// the local frame frees the references on this native thread.
int take_warning() {
    static bool absent = false;
    static jmethodID get = nullptr;
    if (absent) return 0;
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env || env->PushLocalFrame(4) != 0) { if (env) env->ExceptionClear(); return 0; }
    jint level = 0;
    auto ok = [env] { if (!env->ExceptionCheck()) return true; env->ExceptionClear(); return false; };
    do {
        auto* act = static_cast<jobject>(SDL_GetAndroidActivity());
        if (!ok() || !act) break;
        if (!get) {
            get = env->GetMethodID(env->GetObjectClass(act), "takeMemoryWarning", "()I");
            if (!ok() || !get) {
                get = nullptr;
                absent = true;
                NXLOG_W("mem", "the app has no takeMemoryWarning: Android's memory warnings are not heard");
                break;
            }
        }
        const jint r = env->CallIntMethod(act, get);
        if (ok()) level = r;
    } while (false);
    env->PopLocalFrame(nullptr);
    return level;
}

unsigned long long available() {
    FILE* f = std::fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[128];
    unsigned long long kb = 0;
    while (std::fgets(line, sizeof line, f))
        if (std::sscanf(line, "MemAvailable: %llu kB", &kb) == 1) break;
    std::fclose(f);
    return kb * 1024ull;
}

}  // namespace nxrt::os::memory

#endif  // __ANDROID__
