// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.content.Context
import android.icu.text.MeasureFormat
import android.icu.util.Measure
import android.icu.util.MeasureUnit
import android.view.InputDevice
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.ArrowDropDown
import androidx.compose.material.icons.rounded.Close
import androidx.compose.material.icons.rounded.Search
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.SuggestionChip
import androidx.compose.material3.SuggestionChipDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusDirection
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.recompia.pkp.Photo
import org.recompia.pkp.PhotoDetails
import org.recompia.pkp.PhotoFilter
import org.recompia.pkp.PhotoSearch
import org.recompia.pkp.PhotoStore
import org.recompia.pkp.R

// A photo's details in the launcher: the search over the Photos page, and what the viewer says about a photo.

/** The photos' details; null until their files were read once. */
@Composable
fun rememberDetails(photos: List<Photo>): Map<Long, PhotoDetails>? {
    val ctx = LocalContext.current.applicationContext
    return produceState(remember { PhotoStore.knownDetails(photos) }, photos) {
        value = withContext(Dispatchers.IO) { PhotoStore.details(ctx, photos) }
    }.value
}

fun weatherName(ctx: Context, weather: Int?): String? = when (weather) {
    1 -> R.string.ui_photo_weather_clear
    2 -> R.string.ui_photo_weather_cloudy
    3 -> R.string.ui_photo_weather_rain
    else -> null
}?.let(ctx::getString)

/** One line on where the photo was taken: the area and the weather. Null when nothing is known. */
fun photoPlace(ctx: Context, d: PhotoDetails?, where: String?): String? =
    listOfNotNull(where, weatherName(ctx, d?.weather)).takeIf { it.isNotEmpty() }?.joinToString(" \u00b7 ")

/** The words, and who, where and which weather, each with what the photos show; in one row where the screen is [wide]. */
@Composable
fun PhotoFinder(search: PhotoSearch, filter: PhotoFilter, wide: Boolean, modifier: Modifier = Modifier, onFilter: (PhotoFilter) -> Unit) {
    val ctx = LocalContext.current
    val focus = LocalFocusManager.current
    val keyboard = LocalSoftwareKeyboardController.current
    // a gamepad passes over the field; its A button opens the keyboard, and B closes it before it leaves the page
    val typing = WindowInsets.ime.getBottom(LocalDensity.current) > 0
    var closing by remember { mutableStateOf(false) }
    var here by remember { mutableStateOf(false) }   // not on the clear button inside it
    val keys = { e: KeyEvent ->
        // only a real keyboard moves the text cursor
        val across = filter.words.isEmpty() || e.nativeKeyEvent.device?.keyboardType != InputDevice.KEYBOARD_TYPE_ALPHABETIC
        val to = when (e.key) {
            Key.DirectionUp -> FocusDirection.Up
            Key.DirectionDown -> FocusDirection.Down
            Key.DirectionLeft -> FocusDirection.Left.takeIf { across }
            Key.DirectionRight -> FocusDirection.Right.takeIf { across }
            else -> null
        }
        if (here && e.type == KeyEventType.KeyDown) {
            closing = e.key == Key.Back && typing
            if (closing) keyboard?.hide()
            if (to != null) focus.moveFocus(to) else if (e.key == Key.DirectionCenter) keyboard?.show()
        }
        here && (to != null || e.key == Key.DirectionCenter || closing && e.key == Key.Back)
    }
    val field = @Composable { m: Modifier ->
        OutlinedTextField(filter.words, { onFilter(filter.copy(words = it)) }, m.onFocusChanged { here = it.isFocused }.onPreviewKeyEvent(keys), singleLine = true, shape = RoundedCornerShape(Rc.radiusMd),
            placeholder = { Text(stringResource(R.string.ui_photo_search), maxLines = 1, overflow = TextOverflow.Ellipsis) },
            leadingIcon = { Icon(Icons.Rounded.Search, null, tint = Rc.text2) },
            trailingIcon = if (filter.words.isEmpty()) null else ({
                IconButton({ onFilter(filter.copy(words = "")) }, Modifier.focusRing()) { Icon(Icons.Rounded.Close, stringResource(R.string.ui_photo_search_clear), tint = Rc.text2) }
            }),
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search, showKeyboardOnFocus = false), keyboardActions = KeyboardActions(onSearch = { keyboard?.hide(); focus.moveFocus(FocusDirection.Down) }))
    }
    val choices = @Composable {
        Choice(stringResource(R.string.ui_photo_who), filter.who, search.creatures(filter), { it }) { onFilter(filter.copy(who = it)) }
        Choice(stringResource(R.string.ui_photo_where), filter.where, search.areas(filter), { it }) { onFilter(filter.copy(where = it)) }
        Choice(stringResource(R.string.ui_photo_weather), filter.weather, search.weathers(filter).filter { weatherName(ctx, it.first) != null },
            { weatherName(ctx, it).orEmpty() }) { onFilter(filter.copy(weather = it)) }
    }
    if (wide) Row(modifier, Arrangement.spacedBy(8.dp), Alignment.CenterVertically) { field(Modifier.weight(1f)); choices() }
    else Column(modifier, Arrangement.spacedBy(4.dp)) { field(Modifier.fillMaxWidth()); FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) { choices() } }
}

/** A chip that opens a list; it shows the choice while there is one. Left out when the photos give nothing to choose. */
@Composable
private fun <T : Any> Choice(name: String, chosen: T?, all: List<Pair<T, Int>>, label: (T) -> String, onChoose: (T?) -> Unit) {
    if (chosen == null && all.isEmpty()) return
    var open by remember { mutableStateOf(false) }
    val shape = FilterChipDefaults.shape
    Box {
        FilterChip(chosen != null, { open = true }, { Text(chosen?.let(label) ?: name, Modifier.widthIn(max = 140.dp), maxLines = 1, overflow = TextOverflow.Ellipsis) },
            Modifier.heightIn(min = 48.dp).focusRing(shape), trailingIcon = { Icon(Icons.Rounded.ArrowDropDown, null, Modifier.size(20.dp)) },
            colors = FilterChipDefaults.filterChipColors(selectedContainerColor = Rc.tintAccent, selectedLabelColor = Rc.accent, selectedTrailingIconColor = Rc.accent))
        DropdownMenu(open, { open = false }, Modifier.heightIn(max = 420.dp), shape = RoundedCornerShape(Rc.radiusSm), containerColor = Rc.solidRaised) {
            val pick = { it: T? -> open = false; onChoose(it) }
            DropdownMenuItem({ Text(stringResource(R.string.ui_photo_all)) }, { pick(null) }, Modifier.focusRing())
            for ((value, photos) in all) DropdownMenuItem({ Text(label(value), color = if (value == chosen) Rc.accent else Rc.text) }, { pick(value) }, Modifier.focusRing(),
                trailingIcon = { Text("$photos", style = MaterialTheme.typography.labelLarge, color = Rc.text2) })
        }
    }
}

/** Everything the photo knows; [read]: its file was looked at. A creature or the area opens all photos with it ([onFind]). */
@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PhotoSheet(photo: Photo, d: PhotoDetails?, read: Boolean, search: PhotoSearch, onFind: (PhotoFilter) -> Unit, onClose: () -> Unit) {
    val ctx = LocalContext.current
    ModalBottomSheet(onClose, sheetState = rememberModalBottomSheetState(skipPartiallyExpanded = true), containerColor = Rc.solidRaised, contentColor = Rc.text) {
        Column(Modifier.fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 12.dp).navigationBarsPadding().padding(bottom = 24.dp), Arrangement.spacedBy(12.dp)) {
            Text(photoTime(ctx, photo.takenMs), Modifier.readable().padding(horizontal = 12.dp), style = MaterialTheme.typography.titleLarge)
            if (d == null && read) Body(stringResource(R.string.ui_photo_details_none), modifier = Modifier.padding(horizontal = 12.dp))
            val who = search.who(photo.id)
            if (who.isNotEmpty()) FlowRow(Modifier.padding(horizontal = 12.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                for (name in who) SuggestionChip({ onFind(PhotoFilter(who = name)) }, { Text(name) }, Modifier.heightIn(min = 48.dp).focusRing(SuggestionChipDefaults.shape))
            }
            Column {
                search.where(photo.id)?.let { where ->
                    Fact(stringResource(R.string.ui_photo_where), listOfNotNull(where, d?.level?.let { stringResource(R.string.ui_photo_level, it) }).joinToString(" \u00b7 ")) {
                        onFind(PhotoFilter(where = where))
                    }
                }
                weatherName(ctx, d?.weather)?.let { Fact(stringResource(R.string.ui_photo_weather), it) }
                d?.day?.let { Fact(stringResource(R.string.ui_photo_day), "$it") }
                d?.player?.let { Fact(stringResource(R.string.ui_photo_player), it) }
                d?.played?.let {
                    val format = MeasureFormat.getInstance(ctx.resources.configuration.locales[0], MeasureFormat.FormatWidth.SHORT)
                    Fact(stringResource(R.string.ui_photo_played), format.formatMeasures(Measure(it / 3600, MeasureUnit.HOUR), Measure(it / 60 % 60, MeasureUnit.MINUTE)))
                }
                d?.coins?.let { Fact(stringResource(R.string.ui_photo_coins), "%,d".format(ctx.resources.configuration.locales[0], it)) }
                if (d != null && d.at.isNotEmpty()) Fact(stringResource(R.string.ui_photo_position), d.at.joinToString(", "))
                Fact(stringResource(R.string.ui_photo_size), "${photo.width} \u00d7 ${photo.height}")
            }
            if (d != null) Text(stringResource(R.string.ui_photo_details_share), Modifier.padding(horizontal = 12.dp), style = MaterialTheme.typography.bodySmall, color = Rc.text2)
        }
    }
}

@Composable
private fun Fact(name: String, value: String, onClick: (() -> Unit)? = null) {
    Row((if (onClick == null) Modifier.readable() else Modifier.focusRing().clickable(onClick = onClick)).fillMaxWidth().heightIn(min = 44.dp).padding(horizontal = 12.dp, vertical = 8.dp),
        Arrangement.spacedBy(16.dp), Alignment.CenterVertically) {
        Text(name, Modifier.weight(0.42f), style = MaterialTheme.typography.bodyMedium, color = Rc.text2)
        Text(value, Modifier.weight(0.58f), style = MaterialTheme.typography.bodyLarge, color = if (onClick == null) Rc.text else Rc.accent)
    }
}
