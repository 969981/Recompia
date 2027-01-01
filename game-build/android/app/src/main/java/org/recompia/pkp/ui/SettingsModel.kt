// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.content.Context
import androidx.annotation.StringRes
import org.json.JSONObject
import org.recompia.pkp.Paths
import org.recompia.pkp.Profiles
import org.recompia.pkp.R
import org.recompia.pkp.hdrDisplayCapabilities
import org.recompia.pkp.reportedHdrPeak

/**
 * The short, phone-safe set of settings, grouped and labelled as in the PC launcher (launcher/src/settings-schema.js). Keys and
 * defaults come from the runtime's generated schemas (runtime/docs/controls_schema.json, pkp_ini_schema.json): a key the file
 * lacks reads as the game's own default, and nothing is written until the player changes it. Gameplay rows are every
 * `group: gameplay` key of the schema in its order (extras keep the schema's default, ON unless the row is opt_in).
 */
object SettingsModel {
    enum class File { PKP, CONTROLS }

    data class Option(val value: String, @StringRes val label: Int = 0, val text: String = "", val experimental: Boolean = false)

    sealed interface Row {
        val id: String
    }

    data class Toggle(override val id: String, val file: File, val section: String, val key: String, @StringRes val label: Int,
                      val def: Boolean, val parent: String? = null, @StringRes val note: Int = 0, val text: String = "") : Row

    data class Choice(override val id: String, val file: File, val section: String, val key: String, @StringRes val label: Int,
                      val def: String, val options: List<Option>, val parent: String? = null, val text: String = "",
                      @StringRes val note: Int = 0, val slider: Boolean = false) : Row

    data class Group(@StringRes val title: Int, val rows: List<Row>, @StringRes val note: Int = 0)

    // labels of the gameplay mods, from launcher/src/settings-schema.js GAMEPLAY; a key without one shows its name (never hidden)
    private val GAMEPLAY_LABELS = mapOf(
        "jump_momentum" to R.string.ui_mod_jump_momentum,
        "camera_aim" to R.string.ui_mod_camera_aim,
        "camera_aim_reach" to R.string.ui_mod_camera_aim_reach,
        "inventory_sort" to R.string.ui_mod_inventory_sort,
        "inventory_autosort" to R.string.ui_mod_inventory_autosort,
        "box_tabs" to R.string.ui_mod_box_tabs,
        "box_tab_pages" to R.string.ui_mod_box_tab_pages,
        "big_box_tabs" to R.string.ui_mod_big_box_tabs,
        "craft_search" to R.string.ui_mod_craft_search,
        "save_now" to R.string.ui_mod_save_now,
        "item_editor" to R.string.ui_mod_item_editor,
    )
    private val GAMEPLAY_NOTES = mapOf(
        "camera_aim" to R.string.ui_mod_camera_aim_note,
        "item_editor" to R.string.ui_mod_item_editor_note,
        "box_tabs" to R.string.ui_mod_big_box_tabs_note,
    )

    /** Game languages by the runtime's names (runtime/src/services/common.cpp kLangs); labels are the languages' own names. */
    private val LANGUAGES = listOf(
        "AmericanEnglish" to "English (US)", "BritishEnglish" to "English (UK)", "Japanese" to "日本語", "French" to "Français",
        "CanadianFrench" to "Français (Canada)", "German" to "Deutsch", "Italian" to "Italiano", "Spanish" to "Español (España)",
        "LatinAmericanSpanish" to "Español (Latinoamérica)", "Korean" to "한국어", "SimplifiedChinese" to "简体中文",
        "TraditionalChinese" to "繁體中文", "Dutch" to "Nederlands", "Russian" to "Русский", "Portuguese" to "Português",
        "BrazilianPortuguese" to "Português (Brasil)",
    )

    private class Schema(json: String) {
        val keys: List<JSONObject> = if (json.isBlank()) emptyList() else buildList {
            val sections = JSONObject(json).getJSONArray("sections")
            for (i in 0 until sections.length()) {
                val s = sections.getJSONObject(i)
                val ks = s.getJSONArray("keys")
                for (j in 0 until ks.length()) add(ks.getJSONObject(j).put("_section", s.getString("name")))
            }
        }
        fun key(section: String, key: String) = keys.firstOrNull { it.getString("_section") == section && it.getString("key") == key }
        fun def(section: String, key: String): String = key(section, key)?.optString("default") ?: ""
    }

    fun groups(ctx: Context): List<Group> {
        val controls = Schema(AppViewModel.readText(ctx, "controls_schema.json"))
        val pkp = Schema(AppViewModel.readText(ctx, "pkp_ini_schema.json"))
        val c = File.CONTROLS
        val display = Group(R.string.ui_set_display, listOf(
            // [pkp] resolution: the one resolution, percent of the screen per side, 15 to 100 in 5 % steps (more than 8 options: a stepper);
            // the game's Display tab moves the same key live. PhoneDefaults writes it (a value from older keys can sit between the steps).
            Choice(RESOLUTION, File.PKP, "pkp", "resolution", R.string.ui_set_render_scale, "100", (15..100 step 5).map { Option("$it", text = "$it%") },
                note = R.string.ui_set_render_note),
            // [display] dynamic_resolution: off by default (it overrides the player's resolution); capped by the row above
            Toggle("dynamic_resolution", c, "display", "dynamic_resolution", R.string.ui_set_dynres, false, note = R.string.ui_set_dynres_note),
            Choice("fps_limit", c, "display", "fps_limit", R.string.ui_set_fps_limit, controls.def("display", "fps_limit"), fpsOptions(ctx),
                note = R.string.ui_set_fps_limit_note),
            // [gfx] shadow_map_scale (runtime 0.25..1, default 1 = the game's 2048 map, read once at the first shadow map)
            Choice("shadow_map_scale", File.PKP, "gfx", "shadow_map_scale", R.string.ui_set_shadow, "1", listOf(
                Option("1", R.string.ui_set_shadow_high), Option("0.75", R.string.ui_set_shadow_medium), Option("0.5", R.string.ui_set_shadow_low)),
                note = R.string.ui_set_shadow_note),
            Toggle("fps_show", c, "fps", "show", R.string.ui_set_fps_show, truthy(controls.def("fps", "show"))),
            // [fps] detail: Full (2) also shows heat and load on a phone (the separate [fps] thermal key is retired)
            Choice("fps_detail", c, "fps", "detail", R.string.ui_set_fps_detail, controls.def("fps", "detail").ifEmpty { "1" }, listOf(
                Option("0", R.string.ui_set_fps_detail_0), Option("1", R.string.ui_set_fps_detail_1), Option("2", R.string.ui_set_fps_detail_2))),
            // the phone's one Upscaler row (runtime pkp_options_rows phone_upscaler_get/set): Off / SGSR = pkp.ini [pkp] scene_upscaler 0/1,
            // SGSR 2 / FSR 3 = controls.ini [upscale] mode sgsr2 / fsr3 (readOne / write keep the two keys exclusive, as the in-game row does)
            // SGSR 2 and FSR 3 are not offered on the low-memory profile (lowMemoryProfile; the runtime runs a stored one as SGSR there)
            Choice(PHONE_UPSCALER, File.PKP, "pkp", "scene_upscaler", R.string.ui_set_upscale, "1", listOf(
                Option("0", R.string.ui_set_upscale_off), Option("1", text = "SGSR")) + if (lowMemoryProfile()) emptyList()
                    else listOf(Option("2", text = "SGSR 2"), Option("3", R.string.ui_set_upscale_fsr3)),
                note = R.string.ui_set_upscale_note),
            // [upscale] skip_game_fxaa: auto (only under SGSR 2 and FSR 3), on (every Upscaler choice) or off, as in the in-game row
            Choice("skip_game_fxaa", c, "upscale", "skip_game_fxaa", R.string.ui_set_skip_fxaa, "auto", listOf(
                Option("auto", R.string.ui_set_automatic), Option("on", R.string.ui_set_hdr_on), Option("off", R.string.ui_off)),
                note = R.string.ui_set_skip_fxaa_note),
            // our frame generation, Experimental and off by default (runtime pkp_options_rows "Frame Generation (Experimental)"): Off / Fast /
            // Smooth = controls.ini [upscale] frame_generation off / 2x with frame_generation_smooth 0 / 1 (readOne / write keep the two keys)
            Choice(FRAME_GEN, c, "upscale", "frame_generation", R.string.ui_set_framegen, "0", listOf(
                Option("0", R.string.ui_off), Option("1", R.string.ui_set_framegen_fast), Option("2", R.string.ui_set_framegen_smooth)),
                note = R.string.ui_set_framegen_note),
        ), note = R.string.ui_set_display_note)
        val hdr = hdrDisplayCapabilities(ctx.display)?.let { caps ->
            val reportedPeak = reportedHdrPeak(caps)
            val peak = reportedPeak ?: 1000
            // Mirrors hdr_auto_peak_nits and hdr_peak_limit_nits in the runtime.
            val peakLimit = 4000
            val autoPeak = ctx.getString(
                if (reportedPeak != null) R.string.ui_set_hdr_auto_peak else R.string.ui_set_hdr_fallback_peak, (peak * 2).coerceAtMost(peakLimit)
            )
            val peaks = 200..peakLimit step 50
            listOf(Group(R.string.ui_set_hdr, listOf(
                Choice("hdr_mode", c, "hdr", "mode", R.string.ui_set_hdr_mode, "auto", listOf(
                    Option("off", R.string.ui_off), Option("auto", R.string.ui_set_automatic),
                    Option("on", R.string.ui_set_hdr_on), Option("native", R.string.ui_set_hdr_native))),
                Choice("hdr_format", c, "hdr", "format", R.string.ui_set_hdr_format, controls.def("hdr", "format"), listOf(
                    Option("auto", R.string.ui_set_automatic), Option("hdr10", text = "HDR10"), Option("scrgb", text = "scRGB"))),
                Choice("hdr_peak", c, "hdr", "peak_nits", R.string.ui_set_hdr_peak, controls.def("hdr", "peak_nits"),
                    listOf(Option("0", text = autoPeak)) + peaks.map { Option("$it", text = "$it nits") }, slider = true),
                Choice("hdr_white", c, "hdr", "paper_white_nits", R.string.ui_set_hdr_white, controls.def("hdr", "paper_white_nits"),
                    listOf(Option("0", R.string.ui_set_automatic)) + (80..500 step 10).map { Option("$it", text = "$it nits") }, slider = true),
                Choice("hdr_boost", c, "hdr", "highlight_boost", R.string.ui_set_hdr_boost, controls.def("hdr", "highlight_boost"),
                    (0..200 step 5).map { val n = it.toBigDecimal().movePointLeft(2); Option(n.stripTrailingZeros().toPlainString(), text = n.toPlainString()) }, slider = true),
            ), note = R.string.ui_set_hdr_note))
        }.orEmpty()
        val game = Group(R.string.ui_set_game, listOf(
            Choice("language", c, "tweaks", "language", R.string.ui_set_language, controls.def("tweaks", "language"),
                listOf(Option("auto", R.string.ui_set_automatic)) + LANGUAGES.map { Option(it.first, text = it.second) }),
            // the game's rumble, on a pad with motors or else the phone's own vibrator; the in-game row is Controls > Rumble Strength
            Choice("rumble_scale", c, "pad", "rumble_scale", R.string.ui_set_vibration, controls.def("pad", "rumble_scale"),
                (0..200 step 10).map { val n = it.toBigDecimal().movePointLeft(2).stripTrailingZeros().toPlainString()
                    if (it == 0) Option("0", R.string.ui_off) else Option(n, text = "$it%") }, slider = true),
            // the in-game camera's photos also in the phone's gallery (runtime pkp_photo_shot.cpp, PhotoStore)
            Toggle("photo_gallery", File.PKP, "pkp", "photo_gallery", R.string.ui_set_photos, true, note = R.string.ui_set_photos_note),
        ))
        val rows = pkp.keys.filter { it.getString("_section") == "pkp" && it.optString("group") == "gameplay" && !it.optBoolean("hidden") }
        val gameplay = Group(R.string.ui_set_gameplay, rows.map { k ->
            val key = k.getString("key")
            val label = GAMEPLAY_LABELS[key] ?: 0
            val parent = k.optString("parent").ifEmpty { null }
            if (k.optString("type") == "bool") Toggle(key, File.PKP, "pkp", key, label, truthy(k.optString("default")), parent, GAMEPLAY_NOTES[key] ?: 0, key)
            else {
                val min = k.optInt("min", 0); val max = k.optInt("max", min)
                Choice(key, File.PKP, "pkp", key, label, k.optString("default"),
                    (min..max).map { n -> if (n == 0 && key == "camera_aim_reach") Option("0", R.string.ui_off) else Option(n.toString(), text = n.toString()) },
                    parent, key)
            }
        }.sortedForParents(), note = R.string.ui_set_gameplay_note)
        // a headset: GameLauncher, stereo_show.cpp, vr_view.cpp and os_android_xr.cpp read these at the game's start; the game's Display tab changes the view, the
        // depth and the screen's width and distance while it runs (the same ranges, pkp_options_rows.cpp)
        fun metres(cm: IntProgression) = cm.map { Option("$it", text = "%.1f m".format(it / 100.0)) }
        val headset = if (!org.recompia.pkp.GameLauncher.isHeadset(ctx)) emptyList() else listOf(Group(R.string.ui_set_headset, listOf(   // how to play
            VR_MODE_ROW,
        ), note = R.string.ui_set_headset_note), Group(R.string.ui_set_vr_pads, listOf(
            VR_TIPS_ROW,
            Toggle("vr_build", File.PKP, "vr", "build", R.string.ui_set_vr_build, true, note = R.string.ui_set_vr_build_note),
            Toggle("vr_haptics", File.PKP, "vr", "haptics", R.string.ui_set_vr_haptics, true, "vr_build", R.string.ui_set_vr_haptics_note),
            Toggle("vr_hand_model", File.PKP, "vr", "hand_model", R.string.ui_set_vr_hands, true, note = R.string.ui_set_vr_hands_note),
            Toggle("vr_left_handed", File.PKP, "vr", "left_handed", R.string.ui_set_vr_left, false, note = R.string.ui_set_vr_left_note),
        )), Group(R.string.ui_set_vr_comfort, listOf(
            Choice("vr_snap_turn", File.PKP, "vr", "snap_turn", R.string.ui_set_vr_turn, "30", listOf(
                Option("30", text = "30°"), Option("45", text = "45°"), Option("0", R.string.ui_set_vr_turn_smooth)), note = R.string.ui_set_vr_turn_note),
            Choice("vr_vignette", File.PKP, "vr", "vignette", R.string.ui_set_vr_vignette, "50", listOf(
                Option("0", R.string.ui_off), Option("50", R.string.ui_set_vr_vignette_medium), Option("100", R.string.ui_set_vr_vignette_strong)),
                note = R.string.ui_set_vr_vignette_note),
            Choice("vr_follows", File.PKP, "vr", "camera_follows", R.string.vr_opt_follow, "0", listOf(
                Option("0", R.string.vr_opt_asked), Option("1", R.string.vr_opt_auto)), note = R.string.ui_set_vr_follow_note),
        )), Group(R.string.ui_set_vr_mode_screen, listOf(
            Choice("vr_screen_width", File.PKP, "vr", "screen_width_cm", R.string.ui_set_vr_width, "280", metres(160..600 step 20), slider = true),
            Choice("vr_screen_distance", File.PKP, "vr", "screen_distance_cm", R.string.ui_set_vr_distance, "220", metres(120..600 step 20), slider = true),
            Choice("vr_depth", File.PKP, "vr", "depth", R.string.ui_set_vr_depth, "100", (0..200 step 10).map {
                if (it == 0) Option("0", R.string.ui_off) else Option("$it", text = "$it%") }, slider = true, note = R.string.ui_set_vr_depth_note),
            Toggle("vr_screen_curved", File.PKP, "vr", "screen_curved", R.string.ui_set_vr_curved, false),
            Choice("vr_passthrough", File.PKP, "vr", "passthrough", R.string.ui_set_vr_room, "0", listOf(
                Option("0", R.string.ui_set_vr_room_black), Option("1", R.string.ui_set_vr_room_real)), note = R.string.ui_set_vr_room_note),
        )), Group(R.string.ui_set_vr_mode_flat, listOf(
            Choice("flat_resolution", File.PKP, "pkp", "flat_resolution", R.string.ui_set_render_scale, "65", (15..100 step 5).map { Option("$it", text = "$it%") },
                note = R.string.ui_set_render_note),
        )), Group(R.string.ui_set_vr_sharp, listOf(
            // the resolution row (which a headset has here only) as three choices, the same as on the sheet in the game (nxrt/vr.h kPictures)
            Choice(VR_PICTURE, File.PKP, "pkp", "resolution", R.string.ui_set_vr_sharp, "50", listOf(
                Option("50", R.string.vr_opt_fast), Option("60", R.string.vr_opt_balanced), Option("71", R.string.vr_opt_sharp)), note = R.string.ui_set_vr_sharp_note),
        )), Group(R.string.ui_set_vr_advanced, listOf(
            Choice("vr_picture_height", File.PKP, "vr", "picture_height", R.string.ui_set_vr_picture, "1620",
                listOf("1080", "1440", "1620", "1800", "2160").map { Option(it, text = "${it.toInt() / 9 * 16} x $it") }, note = R.string.ui_set_vr_picture_note),
            Choice("vr_eye_width", File.PKP, "vr", "eye_width", R.string.ui_set_vr_eye, "1600", listOf("1280", "1600", "1920", "2240", "2560").map { Option(it, text = it) },
                note = R.string.ui_set_vr_eye_note),
            Choice("vr_refresh_hz", File.PKP, "vr", "refresh_hz", R.string.ui_set_vr_rate, "72", listOf("72", "90", "120").map { Option(it, text = "$it Hz") },
                note = R.string.ui_set_vr_rate_note),
            Choice("vr_power", File.PKP, "vr", "power", R.string.ui_set_vr_power, "highest", listOf(
                Option("highest", R.string.ui_set_vr_power_highest), Option("low", R.string.ui_set_vr_power_low)), note = R.string.ui_set_vr_power_note),
        )))
        return headset + listOf(if (headset.isEmpty()) display else display.copy(rows = display.rows.filter { it.id != RESOLUTION }), game) + hdr + gameplay
    }

    /** Each mod's settings directly under its switch, in schema order (launcher gameplayRows). */
    private fun List<Row>.sortedForParents(): List<Row> {
        val parentOf = { r: Row -> (r as? Toggle)?.parent ?: (r as? Choice)?.parent }
        return filter { parentOf(it) == null }.flatMap { sw -> listOf(sw) + filter { parentOf(it) == sw.id } }
    }

    fun truthy(v: String?) = v?.trim()?.lowercase() in setOf("1", "true", "yes", "on")

    // The runtime's rule (frame_limiter.h shows_evenly, kRefreshTolerance, kMinFrameLimit, even_frame_limits), kept identical with the
    // same test vectors (selfCheck here, static_assert there): fps is shown evenly at a rate when it is rate / k for a whole k, within
    // 0.5 %; the lists start at 20 fps, where the game still keeps real speed
    private const val REFRESH_TOLERANCE = 0.005
    private const val MIN_FRAME_LIMIT = 20
    private fun showsEvenly(rate: Double, fps: Double): Boolean {
        val k = (rate / fps + 0.5).toLong()
        return k >= 1 && kotlin.math.abs(rate / k - fps) <= fps * REFRESH_TOLERANCE
    }
    /** Every whole fps from 20 that one of these refresh rates (ascending) shows evenly (60 / 120 Hz: 20 24 30 40 60 120); on an adaptive
     *  refresh display ([arr]) every 5 fps from 20 to 60, then its modes above 60. */
    fun evenFrameLimits(modes: List<Float>, arr: Boolean = false): List<Int> {
        val rates = modes.sorted().fold(listOf<Float>()) { l, r -> if (l.any { kotlin.math.abs(it - r) < 0.5f }) l else l + r }   // as the runtime
        val top = rates.lastOrNull() ?: return emptyList()
        if (arr) return (MIN_FRAME_LIMIT..60 step 5).toList() + rates.filter { it > 60.5f }.map { (it + 0.5f).toInt() }
        return (MIN_FRAME_LIMIT..top.toInt() + 1).filter { f -> rates.any { showsEvenly(it.toDouble(), f.toDouble()) } }
    }

    /** fps_limit options: Match display, the panel's even limits (its current rate's when its modes are unknown), Unlimited; a saved
     *  limit outside them stays as the current choice, marked uneven (the ini is never rewritten). */
    private fun fpsOptions(ctx: Context): List<Option> {
        val display = ctx.getSystemService(android.hardware.display.DisplayManager::class.java)?.getDisplay(android.view.Display.DEFAULT_DISPLAY)
        val arr = DeviceFacts.adaptiveRefresh(display)
        val even = evenFrameLimits(DeviceFacts.refreshRates(ctx, display).ifEmpty { listOfNotNull(display?.refreshRate) }, arr)
        val saved = Profiles.playerSettings(ctx).effectiveControls(Paths.dataRoot).get("display", "fps_limit")?.trim()?.toIntOrNull()?.takeIf { it > 0 && it !in even }
        val limits = (even + listOfNotNull(saved)).sorted().map {   // nothing is uneven on an adaptive refresh display
            if (it == saved && !arr) Option("$it", text = ctx.getString(R.string.ui_set_fps_uneven, it)) else Option("$it", text = "$it")
        }
        return listOf(Option("auto", R.string.ui_set_match_display)) + limits + Option("0", R.string.ui_set_unlimited)
    }

    fun selfCheck() {
        // the test vectors of frame_limiter.cpp's static_asserts, kept identical
        check(evenFrameLimits(listOf(60f)) == listOf(20, 30, 60))
        check(evenFrameLimits(listOf(59.94f)) == listOf(20, 30, 60))
        check(evenFrameLimits(listOf(60f, 90f)) == listOf(20, 30, 45, 60, 90))
        check(evenFrameLimits(listOf(60f, 120f)) == listOf(20, 24, 30, 40, 60, 120))
        check(evenFrameLimits(listOf(60f, 90f, 120f)) == listOf(20, 24, 30, 40, 45, 60, 90, 120))
        check(evenFrameLimits(emptyList()).isEmpty())
        check(evenFrameLimits(listOf(60f, 120f), arr = true) == listOf(20, 25, 30, 35, 40, 45, 50, 55, 60, 120))
        // a foldable's real mode set (its 10 Hz mode is below every limit)
        check(evenFrameLimits(listOf(10f, 24.000002f, 30.000002f, 48.000004f, 60.000004f, 80f, 96.00001f, 120.00001f)) ==
            listOf(20, 24, 30, 32, 40, 48, 60, 80, 96, 120))
    }

    private fun fileOf(f: File) = if (f == File.PKP) Paths.pkpIni else Paths.controlsIni

    /** The low-memory profile (PhoneDefaults writes [gfx] present_scale below 100 there, the runtime's own test): no SGSR 2. */
    private fun lowMemoryProfile(pkp: Ini = Ini.load(fileOf(File.PKP))) = (pkp.get("gfx", "present_scale")?.trim()?.toIntOrNull() ?: 100) < 100

    const val PHONE_UPSCALER = "phone_upscaler"
    const val FRAME_GEN = "frame_generation"
    const val RESOLUTION = "resolution"
    const val VR_MODE = "vr_mode"
    const val VR_PICTURE = "vr_picture"

    /** On while none of the first steps and hints was done ([vr] steps_done); switched on again they are shown once more. */
    val VR_TIPS_ROW = Toggle("vr_tips", File.PKP, "vr", "steps_done", R.string.ui_set_vr_tips, true, note = R.string.ui_set_vr_tips_note)
    private const val ALL_TIPS = "4611686018427387903"   // two bits a line, xr_tips.h Lessons: every line there is, and those still to come

    /** No way to play was chosen yet on this headset. */
    fun vrFirstStart(pkp: Ini) = pkp.get("vr", "screen").isNullOrBlank() && pkp.get("vr", "view").isNullOrBlank()

    const val VR_FLAT = "flat"

    /** How a headset starts the game, by the names its own sheet has: [vr] view, or the flat window ([vr] screen = 0), which keeps the view. */
    val VR_MODE_ROW = Choice(VR_MODE, File.PKP, "vr", "view", R.string.ui_set_vr_mode, "0", listOf(
        Option("0", R.string.ui_set_vr_mode_screen), Option("1", R.string.ui_set_vr_view_stage), Option("2", R.string.ui_set_vr_view_behind),
        Option("3", R.string.ui_set_vr_view_first, experimental = true), Option("4", R.string.vr_view_table, experimental = true), Option(VR_FLAT, R.string.ui_set_vr_mode_flat)),
        note = R.string.ui_set_vr_mode_note)

    fun vrMode(pkp: Ini) = if (pkp.get("vr", "screen")?.trim() == "0") VR_FLAT else "${(pkp.get("vr", "view")?.trim()?.toIntOrNull() ?: 0).coerceIn(0, 4)}"

    fun setVrMode(ps: Profiles.PlayerSettings, dir: java.io.File, mode: String) {
        ps.writeKey(dir, "pkp", "vr", "screen", if (mode == VR_FLAT) "0" else "1")
        if (mode != VR_FLAT) ps.writeKey(dir, "pkp", "vr", "view", mode)
    }

    /** Current values by row id: the active player's layered file value, else the schema default. */
    fun read(ctx: Context, groups: List<Group>): Map<String, String> {
        val ps = Profiles.playerSettings(ctx)
        val inis = mapOf(
            File.PKP to ps.effectivePkp(Paths.dataRoot),
            File.CONTROLS to ps.effectiveControls(Paths.dataRoot),
        )
        return groups.flatMap { it.rows }.associate { readOne(it, inis) }
    }

    /** The Upscaler row's value of each temporal [upscale] mode; any other mode leaves the row to [pkp] scene_upscaler. */
    private val TEMPORAL_UPSCALERS = mapOf("sgsr2" to "2", "fsr3" to "3")

    private fun temporalUpscaler(controls: Ini) = TEMPORAL_UPSCALERS[controls.get("upscale", "mode")?.trim()?.lowercase()]

    /** The Frame generation row's value: 0 off, 1 Fast, 2 Smooth ([upscale] frame_generation off / 2x / 3x, or an old boolean). */
    private fun frameGen(controls: Ini): String {
        val on = controls.get("upscale", "frame_generation")?.trim()?.lowercase()?.let { it == "2x" || it == "3x" || truthy(it) } ?: false
        return if (!on) "0" else if (truthy(controls.get("upscale", "frame_generation_smooth") ?: "0")) "2" else "1"
    }

    private fun readOne(r: Row, inis: Map<File, Ini>): Pair<String, String> =
            (if (r.id == FRAME_GEN) frameGen(inis[File.CONTROLS]!!) else null)?.let { r.id to it }
            ?: (if (r.id == VR_MODE) vrMode(inis[File.PKP]!!) else null)?.let { r.id to it }
            ?: (if (r.id == VR_TIPS_ROW.id) if ((inis[File.PKP]!!.get("vr", "steps_done")?.trim()?.toLongOrNull() ?: 0L) == 0L) "1" else "0" else null)?.let { r.id to it }
            ?: (if (r.id == PHONE_UPSCALER && !lowMemoryProfile(inis[File.PKP]!!)) temporalUpscaler(inis[File.CONTROLS]!!) else null)?.let { r.id to it }
            ?: when (r) {
                is Toggle -> r.id to (inis[r.file]!!.get(r.section, r.key)?.let { if (truthy(it)) "1" else "0" } ?: if (r.def) "1" else "0")
                is Choice -> {
                    var value = inis[r.file]!!.get(r.section, r.key)?.ifBlank { null } ?: r.def
                    // [upscale] skip_game_fxaa was an on/off switch: its 1 / 0 read as on / off
                    if (r.key == "skip_game_fxaa" && value.lowercase() != "auto") value = if (truthy(value)) "on" else "off"
                    if (r.id == VR_PICTURE) value.toIntOrNull()?.let { v -> value = r.options.minBy { kotlin.math.abs(it.value.toInt() - v) }.value }   // any percentage can be set: the nearest is lit, as on the sheet
                    r.id to if (r.section == "hdr") value.toBigDecimalOrNull()?.stripTrailingZeros()?.toPlainString() ?: value else value
                }
            }

    fun write(ctx: Context, row: Row, value: String) {
        val ps = Profiles.playerSettings(ctx)
        if (row.id == PHONE_UPSCALER) {   // SGSR 2 / FSR 3 are the temporal mode in controls.ini; SGSR / Off are the game ini's key
            val mode = TEMPORAL_UPSCALERS.entries.firstOrNull { it.value == value }?.key
            if (mode != null || temporalUpscaler(ps.effectiveControls(Paths.dataRoot)) != null) {
                ps.writeKey(Paths.dataRoot, "controls", "upscale", "mode", mode ?: "off")
            }
            ps.writeKey(Paths.dataRoot, "pkp", "pkp", "scene_upscaler", if (value == "1") "1" else "0")
            return
        }
        if (row.id == FRAME_GEN) {
            ps.writeKey(Paths.dataRoot, "controls", "upscale", "frame_generation", if (value == "0") "off" else "2x")
            ps.writeKey(Paths.dataRoot, "controls", "upscale", "frame_generation_smooth", if (value == "2") "1" else "0")
            return
        }
        if (row.id == VR_MODE) {
            setVrMode(ps, Paths.dataRoot, value)
            return
        }
        if (row.id == VR_TIPS_ROW.id) return ps.writeKey(Paths.dataRoot, "pkp", "vr", "steps_done", if (value == "1") "0" else ALL_TIPS)
        val (file, section, key) = when (row) {
            is Toggle -> Triple(row.file, row.section, row.key)
            is Choice -> Triple(row.file, row.section, row.key)
        }
        ps.writeKey(Paths.dataRoot, if (file == File.PKP) "pkp" else "controls", section, key, value)
    }

}
