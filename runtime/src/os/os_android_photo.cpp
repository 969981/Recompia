// SPDX-License-Identifier: GPL-3.0-or-later
// os_android_photo.cpp: a picture of the game to the activity (os_photo.h). The runtime's source glob also hands this file to Windows
// builds (no os_android_ filter there): it compiles to nothing.
#if defined(__ANDROID__)

#include "os_photo.h"

#include <SDL3/SDL_system.h>   // SDL_GetAndroidJNIEnv, SDL_GetAndroidActivity: SDL owns the JVM attachment of each thread
#include <jni.h>

namespace nxrt::os::photo {

// The activity's savePhoto(ByteBuffer, int, int, long, byte[])Z (bytes: NewStringUTF takes no plain UTF-8). The buffer is the
// caller's memory: the activity copies it before it returns.
// Every JNI call is checked for a pending exception before the next one (CheckJNI aborts otherwise); the local frame frees the references
// on this native thread.
bool save(const uint8_t* rgba, uint32_t width, uint32_t height, int64_t taken_ms, std::string_view details) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env || env->PushLocalFrame(8) != 0) { if (env) env->ExceptionClear(); return false; }
    bool kept = false;
    auto ok = [env] { if (!env->ExceptionCheck()) return true; env->ExceptionClear(); return false; };
    do {
        auto* act = static_cast<jobject>(SDL_GetAndroidActivity());
        if (!ok() || !act) break;
        const jmethodID put = env->GetMethodID(env->GetObjectClass(act), "savePhoto", "(Ljava/nio/ByteBuffer;IIJ[B)Z");
        if (!ok() || !put) break;
        jobject buf = env->NewDirectByteBuffer(const_cast<uint8_t*>(rgba), static_cast<jlong>(width) * height * 4);
        if (!ok() || !buf) break;
        jbyteArray text = env->NewByteArray(static_cast<jsize>(details.size()));
        if (!ok() || !text) break;
        env->SetByteArrayRegion(text, 0, static_cast<jsize>(details.size()), reinterpret_cast<const jbyte*>(details.data()));
        const jboolean r = env->CallBooleanMethod(act, put, buf, static_cast<jint>(width), static_cast<jint>(height), static_cast<jlong>(taken_ms), text);
        kept = ok() && r;
    } while (false);
    env->PopLocalFrame(nullptr);
    return kept;
}

}  // namespace nxrt::os::photo

#endif  // __ANDROID__
