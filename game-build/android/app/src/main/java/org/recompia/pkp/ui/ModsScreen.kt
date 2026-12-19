// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.Build
import androidx.compose.material.icons.rounded.Extension
import androidx.compose.material.icons.rounded.Warning
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.recompia.pkp.Mods
import org.recompia.pkp.Paths
import org.recompia.pkp.R

/** The mods in Recompia/mods and the player's yes to a code mod's code (Mods); the game's own Mods tab switches them on and off. */
@Composable
fun ModsScreen(onBack: () -> Unit, onSetUp: () -> Unit) {
    val ctx = LocalContext.current
    var reload by remember { mutableIntStateOf(0) }
    val mods by produceState<List<Mods.Mod>?>(null, reload) { value = withContext(Dispatchers.IO) { runCatching { Mods.list(ctx) }.getOrDefault(emptyList()) } }
    // null while it is asked, then the answer (null inside when no mod's code is allowed)
    val hooks by produceState<Result<Mods.Hooks?>?>(null, mods) { value = mods?.let { withContext(Dispatchers.IO) { runCatching { Mods.hooks(ctx, it) } } } }
    var ask by remember { mutableStateOf<Mods.Mod?>(null) }
    var failed by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    Page(stringResource(R.string.ui_mods), onBack, side = {
        GlassCard(Modifier.fillMaxWidth(), padding = 16.dp) {
            Text(stringResource(R.string.ui_mods_where, shown(Paths.modsDir.path)), style = MaterialTheme.typography.bodyLarge, color = Rc.text2)
            Text(stringResource(R.string.ui_mods_switches), style = MaterialTheme.typography.bodyMedium, color = Rc.text2)
        }
        Banner(stringResource(R.string.ui_mods_code_note), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
    }) {
        if (failed) Banner(stringResource(R.string.ui_mods_allow_failed), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
        val list = mods
        if (list != null && list.isEmpty()) Text(stringResource(R.string.ui_mods_none), style = MaterialTheme.typography.bodyLarge, color = Rc.text2)
        if (hooks?.isFailure == true) Banner(stringResource(R.string.ui_mods_hooks_failed), Rc.warn, Rc.tintWarn, Icons.Rounded.Warning)
        val h = hooks?.getOrNull()
        val needed = h != null && !h.unfit && h.mods.values.any { it.missing > 0 }
        if (needed) {
            Banner(stringResource(R.string.ui_mods_setup_again), Rc.warn, Rc.tintWarn, Icons.Rounded.Build)
            RcButton(stringResource(R.string.ui_rebuild_title), onSetUp, icon = Icons.Rounded.Build, kind = Kind.PRIMARY)
        }
        list.orEmpty().forEach { m -> ModCard(m, h?.mods?.get(m.file.name), h?.unfit == true) { ask = m } }
    }
    ask?.let { m ->
        Confirm(stringResource(R.string.ui_mods_allow_title, m.name), stringResource(R.string.ui_mods_allow_body), stringResource(R.string.ui_mods_allow_yes),
            { scope.launch { failed = !withContext(Dispatchers.IO) { Mods.allow(ctx, m) }; reload++ } }, { ask = null })
    }
}

@Composable
private fun ModCard(m: Mods.Mod, check: Mods.Check?, unfit: Boolean, onAllow: () -> Unit) {
    GlassCard(Modifier.fillMaxWidth(), padding = 16.dp) {
        SectionTitle(if (m.version.isEmpty()) m.name else "${m.name} ${m.version}")
        if (m.description.isNotEmpty()) Text(m.description, style = MaterialTheme.typography.bodyMedium, color = Rc.text2)
        val holds = when {
            m.id.isEmpty() -> R.string.ui_mods_holds_files
            m.code -> R.string.ui_mods_holds_code
            else -> R.string.ui_mods_holds_data
        }
        Text(stringResource(holds) + "  " + m.file.name, style = MaterialTheme.typography.bodySmall, color = Rc.text3)
        if (!m.code) return@GlassCard
        val state = when {
            !m.packaged -> R.string.ui_mods_code_folder
            !m.androidCode -> R.string.ui_mods_code_no_android
            m.trust == Mods.Trust.ALLOWED && check?.runs == false -> R.string.ui_mods_code_off
            m.trust == Mods.Trust.ALLOWED && check != null && check.missing > 0 -> if (unfit) R.string.ui_mods_hooks_unfit else R.string.ui_mods_hooks_needed
            m.trust == Mods.Trust.ALLOWED -> R.string.ui_mods_code_allowed
            m.trust == Mods.Trust.CHANGED -> R.string.ui_mods_code_changed
            else -> R.string.ui_mods_code_new
        }
        Text(stringResource(state, check?.message.orEmpty()), style = MaterialTheme.typography.bodyMedium, color = if (state == R.string.ui_mods_code_allowed) Rc.text2 else Rc.warn)
        if (m.packaged && m.androidCode && m.trust != Mods.Trust.ALLOWED)
            RcButton(stringResource(R.string.ui_mods_allow), onAllow, icon = Icons.Rounded.Extension, kind = Kind.PRIMARY)
    }
}
