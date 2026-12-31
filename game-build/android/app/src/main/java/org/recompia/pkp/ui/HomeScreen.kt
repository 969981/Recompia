// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.content.Context
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Image
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Build
import androidx.compose.material.icons.rounded.CheckCircle
import androidx.compose.material.icons.rounded.Description
import androidx.compose.material.icons.rounded.Extension
import androidx.compose.material.icons.rounded.FolderOpen
import androidx.compose.material.icons.rounded.Info
import androidx.compose.material.icons.rounded.Lock
import androidx.compose.material.icons.rounded.Person
import androidx.compose.material.icons.rounded.Memory
import androidx.compose.material.icons.rounded.Palette
import androidx.compose.material.icons.rounded.PlayArrow
import androidx.compose.material.icons.rounded.Save
import androidx.compose.material.icons.rounded.Settings
import androidx.compose.material.icons.rounded.SportsEsports
import androidx.compose.material.icons.rounded.Storage
import androidx.compose.material.icons.rounded.TouchApp
import androidx.compose.material.icons.rounded.Warning
import androidx.compose.material.icons.rounded.Refresh
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.navigation.NavHostController
import org.recompia.pkp.BuildConfig
import org.recompia.pkp.Paths
import org.recompia.pkp.Profiles
import org.recompia.pkp.R
import org.recompia.pkp.Storage

/** Home: the game's state, a large Play button, controller status with the touch controls switch, and the way to everything else. */
@Composable
fun HomeScreen(vm: AppViewModel, nav: NavHostController) {
    val ui by vm.ui.collectAsStateWithLifecycle()
    val job by vm.job.collectAsStateWithLifecycle()
    val wide = isWide()
    val coop = remember { coopSaves() }   // read again each time Home comes back from Co-op
    val profiles = remember { loadProfiles() }   // read again each time Home comes back from Players
    ArtBackground(sharp = true) {
        var chosen by remember { mutableIntStateOf(0) }
        val here = LocalContext.current
        val headset = remember { org.recompia.pkp.GameLauncher.isHeadset(here) }
        val hero: @Composable ColumnScope.() -> Unit = { Hero(vm, ui, job, nav, coop, profiles) { chosen++ }; androidx.compose.runtime.key(chosen) { HeadsetCard() } }
        val more: @Composable ColumnScope.() -> Unit = {
            PhotoStack { nav.navigate(Routes.PHOTOS) }
            UpdateCard { nav.navigate(Routes.UPDATE) }
            HeapNotice(ui)
            ProfilesEntry(profiles) { nav.navigate(Routes.PROFILES) }
            if (BuildConfig.SHOW_COOP) CoopEntry(coop) { nav.navigate(Routes.COOP) }
            if (!headset) ControllerCard()   // its own controllers are in the player's hands
            Menu(nav, ui)
        }
        if (wide) {
            Row(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing).padding(horizontal = 32.dp, vertical = 16.dp),
                horizontalArrangement = Arrangement.spacedBy(32.dp)) {
                Column(Modifier.weight(0.5f).fillMaxSize().verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(20.dp, Alignment.CenterVertically), content = hero)
                Column(Modifier.weight(0.5f).fillMaxSize().verticalScroll(rememberScrollState()).padding(vertical = 8.dp), verticalArrangement = Arrangement.spacedBy(16.dp), content = more)
            }
        } else {
            Column(
                Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing).verticalScroll(rememberScrollState()).padding(16.dp),
                verticalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                Spacer(Modifier.height(24.dp))
                hero()
                Spacer(Modifier.height(8.dp))
                more()
            }
        }
    }
}

@Composable
private fun Hero(vm: AppViewModel, ui: UiState, job: org.recompia.pkp.build.BuildState, nav: NavHostController, coop: List<org.recompia.pkp.Coop.Profile>, profiles: Profiles.Store, onChosen: () -> Unit) {
    val act = activity()
    val headset = remember { org.recompia.pkp.GameLauncher.isHeadset(act) }
    // the first Play on a headset asks how to play
    var asking by remember { mutableStateOf(false) }
    // the flat window without a gamepad: say what the headset's controllers can do there, before each start
    var flat by remember { mutableStateOf(false) }
    val pads = rememberControllers()
    val start = {
        if (headset && runCatching { SettingsModel.vrFirstStart(Profiles.playerSettings(act).effectivePkp(Paths.dataRoot)) }.getOrDefault(false)) asking = true
        else if (headset && pads.isEmpty() && org.recompia.pkp.GameLauncher.running(act) == null && runCatching { SettingsModel.vrMode(Profiles.playerSettings(act).effectivePkp(Paths.dataRoot)) }.getOrNull() == SettingsModel.VR_FLAT) flat = true
        else play(act, vm)
    }
    if (flat) androidx.compose.material3.AlertDialog(
        onDismissRequest = { flat = false },
        containerColor = Rc.solidRaised,
        title = { Text(stringResource(R.string.ui_set_vr_mode_flat), style = MaterialTheme.typography.headlineSmall) },
        text = { Text(if (pads.isEmpty()) stringResource(R.string.ui_set_vr_flat_note) else pads.joinToString(", "), style = MaterialTheme.typography.bodyLarge, color = Rc.text2) },
        confirmButton = {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                RcButton(stringResource(R.string.ui_play), { flat = false; play(act, vm) }, Modifier.fillMaxWidth().initialFocus(), kind = Kind.PRIMARY)
                RcButton(stringResource(R.string.ui_set_vr_mode_screen), { flat = false; chooseHeadsetView(act, "0") { onChosen(); play(act, vm) } }, Modifier.fillMaxWidth())
            }
        },
    )
    if (asking) HeadsetStart({ asking = false }) { mode ->
        asking = false
        chooseHeadsetView(act, mode) { onChosen(); play(act, vm) }
    }
    val pickShaders = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) { it?.let(vm::importShaders) }
    Image(painterResource(R.drawable.ui_logo), stringResource(R.string.ui_app_name), Modifier.widthIn(max = 380.dp).fillMaxWidth())
    val adreno = remember { GpuDriver.isAdreno() }
    var driverRead by remember { mutableStateOf(false) }
    val driver = androidx.compose.runtime.produceState<GpuDriver.Meta?>(null, ui.status, ui.session) {
        value = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) { runCatching { GpuDriver.current() }.getOrNull() }
        driverRead = true
    }.value
    // a copy or unpack stopped part way: Continue it from here too (it leads when there are no game files yet)
    val stopped = ui.unpack?.takeIf { !it.done && !job.active }
    // game files chosen but not usable (moved, deleted, incomplete): the pill names why, as Game files does
    val problem = ui.report?.takeIf { ui.status == GameStatus.DUMP_MISSING && it.chosen == null && !it.empty }?.problems
        ?.firstOrNull { it != DumpScanner.Problem.NoneChosen }
    val (text, color, tint, icon) = when {
        stopped != null && ui.status == GameStatus.DUMP_MISSING ->
            Line(stringResource(if (stopped.copy) R.string.ui_copy_stopped_title else R.string.ui_nup_stopped_title), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
        problem != null -> Line(problemView(problem).title, Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
        else -> statusLine(LocalContext.current, ui.status, job)
    }
    androidx.compose.foundation.layout.FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Pill(text, color, tint, icon)
        if (profiles.profiles.size > 1) {
            Pill(stringResource(R.string.ui_profiles_active_pill, profiles.activeProfile().name), Rc.accent, Rc.tintAccent, Icons.Rounded.Person)
        }
        // the game version of the chosen dump ("3.0.0", "2.0.1"), from the same check the status comes from
        ui.report?.chosen?.let { c ->
            val v = ui.supported.builds.firstOrNull { it.id == c.build }?.versionText?.substringBefore(' ') ?: c.version
            if (v.isNotEmpty()) Pill(stringResource(R.string.ui_dump_version_pill, v), Rc.text2, Rc.surface2, Icons.Rounded.Storage)
        }
        // the driver the game will start with (chosen in Settings; "missing" only on Adreno, where the system driver shows black). Not on a headset: there it is always there
        if (driver != null) { if (!headset) Pill(stringResource(R.string.ui_gpu_home, driverName(driver)), Rc.text2, Rc.surface2, Icons.Rounded.Memory) }
        else if (adreno && driverRead) Pill(stringResource(R.string.ui_gpu_none_pill), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    }
    // Adreno without a custom driver: the stock driver shows a black picture in this game (Mesa Turnip is the supported path)
    if (adreno && driverRead && driver == null) {
        Banner(stringResource(R.string.ui_gpu_home_missing), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
        RcButton(stringResource(R.string.ui_gpu_home_fix), { nav.navigate(Routes.SETTINGS) }, icon = Icons.Rounded.Memory)
    }
    when (ui.status) {
        GameStatus.READY -> PlayButton(stringResource(R.string.ui_play), Icons.Rounded.PlayArrow) { start() }
        GameStatus.READY_FAKE -> {
            PlayButton(stringResource(R.string.ui_play), Icons.Rounded.PlayArrow, enabled = false) {}
            Text(stringResource(R.string.ui_fake_cannot_play), style = MaterialTheme.typography.bodyMedium, color = Rc.warn)
            RcButton(stringResource(R.string.ui_build_page), { nav.navigate(Routes.BUILD) }, icon = Icons.Rounded.Build)
        }
        GameStatus.NEEDS_BUILD -> PlayButton(stringResource(R.string.ui_build_title), Icons.Rounded.Build) { nav.navigate(Routes.BUILD) }
        GameStatus.NEEDS_REBUILD, GameStatus.DUMP_CHANGED -> {
            PlayButton(stringResource(R.string.ui_rebuild_title), Icons.Rounded.Build) { nav.navigate(Routes.BUILD) }
            Text(stringResource(if (ui.status == GameStatus.DUMP_CHANGED) R.string.ui_rebuild_dump_body else R.string.ui_rebuild_body), style = MaterialTheme.typography.bodyMedium, color = Rc.text2)
        }
        GameStatus.DUMP_MISSING -> {
            val src = stopped?.source
            if (src != null) {
                PlayButton(stringResource(if (stopped.copy) R.string.ui_copy_continue else R.string.ui_nup_continue), Icons.Rounded.Refresh) { vm.startCopy(src) }
                RcButton(stringResource(R.string.ui_dump_choose_files), { openSetup(vm, nav, SetupStep.DUMP) }, icon = Icons.Rounded.FolderOpen, kind = Kind.QUIET)
            } else PlayButton(stringResource(R.string.ui_dump_choose_files), Icons.Rounded.FolderOpen) { openSetup(vm, nav, SetupStep.DUMP) }
        }
        GameStatus.NO_PERMISSION -> PlayButton(stringResource(R.string.ui_perm_allow), Icons.Rounded.Lock) { Storage.requestAllFilesAccess(act) }
        GameStatus.SHADERS_MISSING -> {
            PlayButton(stringResource(R.string.ui_shaders_title), Icons.Rounded.Palette) { nav.navigate(Routes.BUILD) }
            Text(stringResource(R.string.ui_shaders_needed), style = MaterialTheme.typography.bodyMedium, color = Rc.text2)
            RcButton(stringResource(R.string.ui_play_anyway), { start() }, icon = Icons.Rounded.PlayArrow, kind = Kind.QUIET)
        }
        GameStatus.BUSY -> {
            Meter(job.percent, org.recompia.pkp.build.BuildService.stepLabel(LocalContext.current, job), "")
            PlayButton(stringResource(R.string.ui_view_progress), Icons.Rounded.Build) { nav.navigate(Routes.BUILD) }
        }
        GameStatus.PAUSED -> {
            PlayButton(stringResource(if (job.kind == org.recompia.pkp.build.JobKind.SHADERS) R.string.ui_shaders_continue else R.string.ui_build_continue),
                Icons.Rounded.Build) { nav.navigate(Routes.BUILD) }
            // the game as it is until the build finishes: the installed library and a usable cache, when there are both
            val ctx = LocalContext.current
            if (remember(job.run) { org.recompia.pkp.GameLauncher.hasGameLibrary(ctx) && org.recompia.pkp.build.BuildService.shaderCachePresent() })
                RcButton(stringResource(R.string.ui_play_anyway), { start() }, icon = Icons.Rounded.PlayArrow, kind = Kind.QUIET)
        }
    }
    // with game files in use, a stopped job (an add-on unpack, or new game files) is still one press away
    if (stopped?.source != null && ui.status != GameStatus.DUMP_MISSING && ui.status != GameStatus.BUSY)
        RcButton(stringResource(if (stopped.copy) R.string.ui_copy_continue else R.string.ui_nup_continue), { vm.startCopy(stopped.source) }, icon = Icons.Rounded.Refresh, kind = Kind.QUIET)
    // a co-op save is played from its own button, under Play and never in its place (Play stays the singleplayer game)
    if (BuildConfig.SHOW_COOP && coop.isNotEmpty() && (ui.status == GameStatus.READY || ui.status == GameStatus.SHADERS_MISSING))
        PlayCoopButton(coop, onOpen = { nav.navigate(Routes.COOP) }, modifier = Modifier.fillMaxWidth().widthIn(max = 480.dp))
    val ctx = LocalContext.current
    val session = ui.session
    if (ui.lastPlayed > 0) Text(
        if (session != null && session.lengthMs >= 60_000) stringResource(R.string.ui_last_played_for, ago(ui.lastPlayed), ctx.duration(session.lengthMs))
        else stringResource(R.string.ui_last_played, ago(ui.lastPlayed)),
        style = MaterialTheme.typography.bodyMedium, color = Rc.text3)
    // the runtime could not load the chosen driver and used the phone's own (runtime/src/os/os_android_vkdriver.cpp)
    if (session?.fallback != null && driver != null) {
        Banner(stringResource(R.string.ui_gpu_fell_back, session.fallback), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
        RcButton(stringResource(R.string.ui_gpu_home_fix), { nav.navigate(Routes.SETTINGS) }, icon = Icons.Rounded.Memory)
    }
    // two starts in a row ended before the first frame with a custom driver: offer the way out before the next start
    var loopDismissed by remember { mutableStateOf(false) }
    if (session != null && session.driverActive && session.failedStarts >= 2 && driver != null && !loopDismissed) {
        androidx.compose.material3.AlertDialog(
            onDismissRequest = { loopDismissed = true },
            containerColor = Rc.solidRaised,
            title = { Text(stringResource(R.string.ui_gpu_loop_title), style = MaterialTheme.typography.headlineSmall) },
            text = { Text(stringResource(R.string.ui_gpu_loop_text, driverName(driver)), style = MaterialTheme.typography.bodyLarge, color = Rc.text2) },
            confirmButton = {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    RcButton(stringResource(R.string.ui_gpu_use_system), { loopDismissed = true; vm.useSystemDriver() }, Modifier.fillMaxWidth().initialFocus(), kind = Kind.PRIMARY)
                    RcButton(stringResource(R.string.ui_try_again), { loopDismissed = true; vm.resetDriverFailures(); start() }, Modifier.fillMaxWidth())
                    RcButton(stringResource(R.string.ui_gpu_install_other), { loopDismissed = true; vm.resetDriverFailures(); nav.navigate(Routes.SETTINGS) }, Modifier.fillMaxWidth())
                }
            },
        )
    }
}

private data class Line(val text: String, val color: androidx.compose.ui.graphics.Color, val tint: androidx.compose.ui.graphics.Color, val icon: androidx.compose.ui.graphics.vector.ImageVector)

private fun statusLine(ctx: Context, s: GameStatus, job: org.recompia.pkp.build.BuildState): Line = when (s) {
    GameStatus.READY -> Line(ctx.getString(R.string.ui_status_ready), Rc.accent, Rc.tintAccent, Icons.Rounded.CheckCircle)
    GameStatus.READY_FAKE -> Line(ctx.getString(R.string.ui_fake_badge), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    GameStatus.NEEDS_BUILD -> Line(ctx.getString(R.string.ui_status_needs_build), Rc.info, Rc.tintInfo, Icons.Rounded.Info)
    GameStatus.NEEDS_REBUILD -> Line(ctx.getString(R.string.ui_status_needs_rebuild), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    GameStatus.DUMP_CHANGED -> Line(ctx.getString(R.string.ui_status_dump_changed), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    GameStatus.DUMP_MISSING -> Line(ctx.getString(R.string.ui_status_dump_missing), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    GameStatus.NO_PERMISSION -> Line(ctx.getString(R.string.ui_perm_missing), Rc.warn, Rc.tintWarn, Icons.Rounded.Lock)
    GameStatus.SHADERS_MISSING -> Line(ctx.getString(R.string.ui_status_no_shaders), Rc.warn, Rc.tintWarn, Icons.Rounded.Palette)
    GameStatus.BUSY -> Line(ctx.getString(R.string.ui_status_busy, org.recompia.pkp.build.BuildService.stepLabel(ctx, job)), Rc.info, Rc.tintInfo, Icons.Rounded.Build)
    GameStatus.PAUSED -> Line(ctx.getString(when {
        job.session.isNotEmpty() && job.run == org.recompia.pkp.build.RunState.DONE -> R.string.ui_pgo_session_title
        job.kind == org.recompia.pkp.build.JobKind.SHADERS -> R.string.ui_shaders_paused
        else -> R.string.ui_build_paused
    }), Rc.warn, Rc.tintWarn, Icons.Rounded.Build)
}

@Composable
private fun PlayButton(text: String, icon: androidx.compose.ui.graphics.vector.ImageVector, enabled: Boolean = true, onClick: () -> Unit) {
    RcButton(text, onClick, Modifier.fillMaxWidth().widthIn(max = 480.dp).height(76.dp).initialFocus(text), icon = icon, kind = Kind.PRIMARY, big = true, enabled = enabled)
}

/** The first Play on a headset: the two ways to begin with, each with a picture; the others are in Settings. `onChoice`: SettingsModel.VR_MODE_ROW's value. */
@Composable
private fun HeadsetStart(onDismiss: () -> Unit, onChoice: (String) -> Unit) {
    val ways = listOf(
        listOf(R.drawable.vr_start_screen, R.string.ui_set_vr_mode_screen, R.string.vr_start_screen),
        listOf(R.drawable.vr_start_stage, R.string.ui_set_vr_view_stage, R.string.vr_start_stage))
    androidx.compose.material3.AlertDialog(
        onDismissRequest = onDismiss,
        modifier = Modifier.widthIn(max = 880.dp).fillMaxWidth(0.94f),
        properties = androidx.compose.ui.window.DialogProperties(usePlatformDefaultWidth = false),
        containerColor = Rc.solidRaised,
        title = { Text(stringResource(R.string.vr_start_title), style = MaterialTheme.typography.headlineSmall) },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(16.dp)) {
                Row(horizontalArrangement = Arrangement.spacedBy(20.dp)) {
                    ways.forEachIndexed { view, (picture, name, what) ->
                        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                            Image(painterResource(picture), null, Modifier.fillMaxWidth().aspectRatio(1.6f).clip(androidx.compose.foundation.shape.RoundedCornerShape(20.dp)).clickable { onChoice("$view") })
                            RcButton(stringResource(name), { onChoice("$view") }, if (view == 0) Modifier.fillMaxWidth().initialFocus() else Modifier.fillMaxWidth(), kind = if (view == 0) Kind.PRIMARY else Kind.SECONDARY)
                            Text(stringResource(what), style = MaterialTheme.typography.bodyMedium, color = Rc.text2, modifier = Modifier.padding(horizontal = 12.dp))
                        }
                    }
                }
                Text(stringResource(R.string.vr_start_note), style = MaterialTheme.typography.bodySmall, color = Rc.text3)
            }
        },
        confirmButton = {},
    )
}

/** On a headset: how Play starts the game (Settings, Headset). */
@Composable
private fun HeadsetCard() {
    val ctx = LocalContext.current
    if (!remember { org.recompia.pkp.GameLauncher.isHeadset(ctx) }) return
    val row = SettingsModel.VR_MODE_ROW
    var mode by remember { mutableStateOf(runCatching { SettingsModel.vrMode(Ini.load(Paths.pkpIni)) }.getOrDefault(row.def)) }
    GlassCard(Modifier.fillMaxWidth(), strong = false, padding = 6.dp) {
        // the flat window is a choice of Settings; it is named here only while it is the one in force
        ChoiceRow(stringResource(row.label), choiceOptions(row, mode).filter { it.first != SettingsModel.VR_FLAT || mode == SettingsModel.VR_FLAT }, mode, { mode = it; writeSetting(ctx, row, it) })
    }
}

/** The controls in use, and the touch controls switch (OverlayPrefs, the same key as Settings): the whole card toggles it. */
@Composable
private fun ControllerCard() {
    val pads = rememberControllers()
    val ctx = LocalContext.current
    val overlay = remember { org.recompia.pkp.overlay.OverlayPrefs.of(ctx) }
    var touch by remember { mutableStateOf(org.recompia.pkp.overlay.OverlayPrefs.enabled(overlay)) }
    GlassCard(Modifier.fillMaxWidth(), strong = false, padding = 6.dp) {
        // the switch is the touch overlay; the connected pads are its status line (TalkBack reads "Touch controls" as the switch's label)
        SwitchRow(stringResource(R.string.ui_set_touch), touch,
            { touch = it; overlay.edit().putBoolean(org.recompia.pkp.overlay.OverlayPrefs.ENABLED, it).apply() },
            sub = if (pads.isEmpty()) stringResource(R.string.ui_no_controller) else pads.joinToString(", "),
            overline = stringResource(R.string.ui_controls_label),
            icon = if (pads.isEmpty()) Icons.Rounded.TouchApp else Icons.Rounded.SportsEsports)
    }
}

@Composable
fun optionText(o: SettingsModel.Option) = (if (o.label != 0) stringResource(o.label) else o.text).let { if (o.experimental) stringResource(R.string.ui_named_experimental, it) else it }

/** A choice's options plus the current value as one more chip when the ini holds a value the list does not have ("62%"), so the
 *  current value is always highlighted. */
@Composable
fun choiceOptions(c: SettingsModel.Choice, current: String): List<Pair<String, String>> {
    val base = c.options.map { it.value to optionText(it) }
    if (current.isBlank() || base.any { it.first.equals(current, true) }) return base
    // a percent between the steps ([pkp] resolution worked out from older keys) takes its place in the order, so the stepper moves from it
    val n = current.toIntOrNull()
    if (c.id == SettingsModel.RESOLUTION && n != null) return (base + (current to "$current%")).sortedBy { it.first.toIntOrNull() ?: 0 }
    return base + (current to current)
}

@Composable
private fun Menu(nav: NavHostController, ui: UiState) {
    val ctx = LocalContext.current
    Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
        NavRow(Icons.Rounded.Settings, stringResource(R.string.ui_settings), { nav.navigate(Routes.SETTINGS) }, detail = stringResource(R.string.ui_settings_detail))
        NavRow(Icons.Rounded.Build, stringResource(R.string.ui_build_page), { nav.navigate(Routes.BUILD) }, detail = stringResource(R.string.ui_build_page_detail))
        NavRow(Icons.Rounded.Storage, stringResource(R.string.ui_storage), { nav.navigate(Routes.STORAGE) },
            detail = stringResource(R.string.ui_storage_free, ctx.size(ui.sizes.free)))
        NavRow(Icons.Rounded.Extension, stringResource(R.string.ui_mods), { nav.navigate(Routes.MODS) }, detail = stringResource(R.string.ui_mods_detail))
        NavRow(Icons.Rounded.Save, stringResource(R.string.ui_saves), { nav.navigate(Routes.SAVES) }, detail = stringResource(R.string.ui_saves_detail))
        NavRow(Icons.Rounded.Description, stringResource(R.string.ui_logs), { nav.navigate(Routes.LOGS) }, detail = stringResource(R.string.ui_logs_detail))
        NavRow(Icons.Rounded.FolderOpen, stringResource(R.string.ui_help_title), { nav.navigate(Routes.HELP) }, detail = stringResource(R.string.ui_help_detail))
        NavRow(Icons.Rounded.Info, stringResource(R.string.ui_about), { nav.navigate(Routes.ABOUT) }, detail = stringResource(R.string.ui_about_detail))
    }
}


/** The file-backed game heap ([memory] section_dir, 8 GB phones) needs free storage; below it the game starts with the zram heap. */
@Composable
private fun HeapNotice(ui: UiState) {
    val short = androidx.compose.runtime.remember(ui.sizes) { DeviceFacts.heapFileShort() }
    if (short) Banner(stringResource(R.string.ui_heap_file_short, PhoneDefaults.HEAP_FILE_FREE_BYTES shr 30), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    val f = ui.facts ?: return
    if (PhoneDefaults.untestedGpu(f)) Text(stringResource(R.string.ui_gpu_untested, f.gpu), style = MaterialTheme.typography.bodyMedium, color = Rc.warn)
    if (!PhoneDefaults.foldClass(f)) Text(stringResource(R.string.ui_defaults_cautious), style = MaterialTheme.typography.bodyMedium, color = Rc.text2)
}

// ---- previews: Home's play area and co-op row, with and without a co-op save (the rest of Home needs the app's state) ----------------

@Composable
private fun HomeCoopPreview(coop: List<org.recompia.pkp.Coop.Profile>) = RecompiaTheme {
    ArtBackground(sharp = true) {
        Row(Modifier.fillMaxSize().padding(horizontal = 32.dp, vertical = 16.dp), horizontalArrangement = Arrangement.spacedBy(32.dp)) {
            Column(Modifier.weight(0.5f), verticalArrangement = Arrangement.spacedBy(20.dp, Alignment.CenterVertically)) {
                Image(painterResource(R.drawable.ui_logo), null, Modifier.widthIn(max = 380.dp).fillMaxWidth())
                Pill(stringResource(R.string.ui_status_ready), Rc.accent, Rc.tintAccent, Icons.Rounded.CheckCircle)
                PlayButton(stringResource(R.string.ui_play), Icons.Rounded.PlayArrow) {}
                if (coop.isNotEmpty()) PlayCoopButton(coop, {}, Modifier.fillMaxWidth().widthIn(max = 480.dp))
            }
            Column(Modifier.weight(0.5f), verticalArrangement = Arrangement.spacedBy(16.dp)) {
                CoopEntry(coop) {}
                ControllerCard()
            }
        }
    }
}

@androidx.compose.ui.tooling.preview.Preview(name = "Home, foldable inner, no co-op save", widthDp = 882, heightDp = 640)
@Composable
private fun HomeNoCoopPreview() = HomeCoopPreview(emptyList())

@androidx.compose.ui.tooling.preview.Preview(name = "Home, foldable inner, one co-op save", widthDp = 882, heightDp = 640)
@Composable
private fun HomeCoopSavePreview() = HomeCoopPreview(previewSaves)
