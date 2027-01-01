# Android only: the headers of the Khronos OpenXR loader (Apache-2.0) for the headset session (src/os/os_android_xr.cpp), out of the
# loader's own Android package. The library itself comes into the APK through Gradle (the same package and version,
# game-build/android/app/build.gradle.kts) and is dlopened only in a headset.
include_guard(GLOBAL)
if(NOT ANDROID)
    return()
endif()

include(FetchContent)
FetchContent_Declare(openxr_aar
    URL https://repo1.maven.org/maven2/org/khronos/openxr/openxr_loader_for_android/1.1.65/openxr_loader_for_android-1.1.65.aar
    URL_HASH SHA256=a298c326085b09181c85235fb04d37510939bd30938ed4322c093c09780e8643
    DOWNLOAD_NAME openxr_loader.zip)
FetchContent_MakeAvailable(openxr_aar)
target_include_directories(nxrt PRIVATE "${openxr_aar_SOURCE_DIR}/prefab/modules/headers/include")
