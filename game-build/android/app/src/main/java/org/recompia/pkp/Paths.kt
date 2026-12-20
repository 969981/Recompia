package org.recompia.pkp

import android.content.Context
import android.os.Environment
import java.io.File

/** Where everything lives (contract: data root on shared storage, game library in app-private storage). */
object Paths {
    const val TAG = "Recompia"

    /** `/sdcard/Recompia` (resolved through the primary external storage, same directory). */
    val dataRoot: File get() = File(Environment.getExternalStorageDirectory(), "Recompia")
    val dumpDir: File get() = File(dataRoot, "dump")
    val exefsDir: File get() = File(dumpDir, "exefs")
    val romfsDir: File get() = File(dumpDir, "romfs")
    val shaderCacheDir: File get() = File(dataRoot, "shader_cache")
    val assetsDir: File get() = File(dataRoot, "assets")
    val saveDir: File get() = File(dataRoot, "save")
    val logsDir: File get() = File(dataRoot, "logs")
    /** Work area of the on-device build, and the dev shortcut location of a PC-built `libpkpgame.so`. */
    val buildDir: File get() = File(dataRoot, "build")
    val pkpIni: File get() = File(dataRoot, "pkp.ini")
    val controlsIni: File get() = File(dataRoot, "controls.ini")
    val profilesFile: File get() = File(dataRoot, Profiles.FILE)
    val profilesDir: File get() = File(dataRoot, Profiles.DIR)
    val devGameLibrary: File get() = File(buildDir, GAME_LIBRARY)
    /** The player's Modtopia mods (game::ModHost mods_dir, relative to the data root, the game's working directory). */
    val modsDir: File get() = File(dataRoot, "mods")
    /** The names mods use for places in the game (ModHost mappings_dir): written by the runtime and the plan tool from their own copy. */
    val mappingsDir: File get() = File(dataRoot, "modtopia/mappings")

    const val GAME_LIBRARY = "libpkpgame.so"

    /** `<filesDir>/game`: the only place the game library is loaded from (dlopen refuses shared storage). */
    fun gameDir(context: Context): File = File(context.filesDir, "game")
    fun gameLibrary(context: Context): File = File(gameDir(context), GAME_LIBRARY)
    /** The optimized build's test version while its play-test session runs (GameLauncher.launchSession). */
    fun sessionLibrary(context: Context): File = File(gameDir(context), "libpkpgame-test.so")
    /** `<filesDir>/modtopia`: the mods core's cache_dir for every start ([mods] cache_dir, GameActivity): unpacked packages, whose code
     *  libraries Android loads only from app storage, and known-code.toml, the code the player allowed (Mods). */
    fun modsCacheDir(context: Context): File = File(context.filesDir, "modtopia")
    /** The mods' hook points the installed game library has (pkp_build.py's record), beside it: [Mods.builtRecord]. */
    fun modHooksBuilt(context: Context): File = File(gameDir(context), MOD_HOOKS_BUILT)
    const val MOD_HOOKS_BUILT = "mod-hooks-built.tsv"

    /** Extracted APK native libs (libSDL3.so, libpkp_rt.so and its 2.0.1a twin libpkp_rt201.so, on-device tools named lib*.so). */
    fun nativeLibraryDir(context: Context): File = File(context.applicationInfo.nativeLibraryDir)
}
