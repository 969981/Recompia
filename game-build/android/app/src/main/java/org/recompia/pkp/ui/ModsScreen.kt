// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material.icons.Icons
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
fun ModsScreen(onBack: () -> Unit) {
    val ctx = LocalContext.current
    var reload by remember { mutableIntStateOf(0) }
    val mods by produceState<List<Mods.Mod>?>(null, reload) { value = withContext(Dispatchers.IO) { runCatching { Mods.list(ctx) }.getOrDefault(emptyList()) } }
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
        list.orEmpty().forEach { m -> ModCard(m) { ask = m } }
    }
    ask?.let { m ->
        Confirm(stringResource(R.string.ui_mods_allow_title, m.name), stringResource(R.string.ui_mods_allow_body), stringResource(R.string.ui_mods_allow_yes),
            { scope.launch { failed = !withContext(Dispatchers.IO) { Mods.allow(ctx, m) }; reload++ } }, { ask = null })
    }
}

@Composable
private fun ModCard(m: Mods.Mod, onAllow: () -> Unit) {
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
            m.trust == Mods.Trust.ALLOWED -> R.string.ui_mods_code_allowed
            m.trust == Mods.Trust.CHANGED -> R.string.ui_mods_code_changed
            else -> R.string.ui_mods_code_new
        }
        Text(stringResource(state), style = MaterialTheme.typography.bodyMedium, color = if (m.trust == Mods.Trust.ALLOWED) Rc.text2 else Rc.warn)
        if (m.packaged && m.androidCode && m.trust != Mods.Trust.ALLOWED)
            RcButton(stringResource(R.string.ui_mods_allow), onAllow, icon = Icons.Rounded.Extension, kind = Kind.PRIMARY)
    }
}
