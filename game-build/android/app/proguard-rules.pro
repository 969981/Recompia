# Release (R8) keep rules.
# SDL's Java glue is called from native code by class and method name (JNI), and the overlay reaches its
# package-private members by reflection (SdlVirtualGamepad).
-keep class org.libsdl.app.** { *; }
# GameActivity and the overlay are entered from SDL / the manifest; keep their names for crash traces.
-keepnames class org.recompia.pkp.** { *; }
-dontwarn org.libsdl.app.**
# The runtime polls the app's messages and Android's memory warnings by method name (JNI, runtime/src/os/os_android_app_message.cpp and
# os_android_memory.cpp): no Kotlin caller.
-keepclassmembers class org.recompia.pkp.GameActivity {
    long takeAppMessage();
    int takeMemoryWarning();
}
# zstd-jni's native code reads its Java classes' fields and methods by name (build/Nup.kt decodes .nup files with it).
-keep class com.github.luben.zstd.** { *; }
# The runtime hands over a photo by method name (JNI, runtime/src/os/os_android_photo.cpp): no Kotlin caller.
-keepclassmembers class org.recompia.pkp.GameActivity { boolean savePhoto(java.nio.ByteBuffer, int, int, long, byte[]); }
# The headset session asks for the pointer and the picture of the controllers by method name (JNI, runtime/src/os/os_android_xr.cpp open_art).
-keepclassmembers class org.recompia.pkp.VrActivity { *** drawArt(...); *** guide(...); *** tile(...); }
