// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibilityScope
import androidx.compose.animation.ExperimentalSharedTransitionApi
import androidx.compose.animation.SharedTransitionLayout
import androidx.compose.animation.SharedTransitionScope
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.rounded.PhotoCamera
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.launch
import org.recompia.pkp.Photo
import org.recompia.pkp.PhotoFilter
import org.recompia.pkp.PhotoSearch
import org.recompia.pkp.PhotoStore
import org.recompia.pkp.R

/** Every photo by day under the newest one; a photo opens full screen out of its own tile and goes back into it. */
@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
fun PhotosScreen(onBack: () -> Unit) {
    val photos = rememberPhotos()
    var open by rememberSaveable { mutableStateOf(false) }           // the viewer, not the grid
    var last by rememberSaveable { mutableStateOf<Long?>(null) }     // the photo last looked at: the viewer's, then where the gamepad's focus goes back to
    val grid = rememberLazyGridState()
    val scope = rememberCoroutineScope()
    val ctx = LocalContext.current
    var words by rememberSaveable { mutableStateOf("") }
    var who by rememberSaveable { mutableStateOf<String?>(null) }
    var where by rememberSaveable { mutableStateOf<String?>(null) }
    var weather by rememberSaveable { mutableStateOf<Int?>(null) }
    val filter = PhotoFilter(words, who, where, weather)
    val setFilter = { f: PhotoFilter ->
        if (f != filter) scope.launch { grid.scrollToItem(0) }
        words = f.words; who = f.who; where = f.where; weather = f.weather
    }
    ArtBackground(sharp = false) {
        if (photos == null) return@ArtBackground
        val all = photos
        val details = rememberDetails(all)
        val search = remember(all, details) {
            val taken = all.associate { it.id to it.takenMs }
            PhotoSearch(all.map { it.id }, details.orEmpty()) { id, d -> listOfNotNull(photoTime(ctx, taken.getValue(id)), weatherName(ctx, d?.weather)) }
        }
        if (details == null && !filter.empty) return@ArtBackground   // back in a restored search: what it finds is not known yet
        val photos = remember(search, filter) { if (filter.empty) all else search.find(filter).toHashSet().let { found -> all.filter { it.id in found } } }
        val some = remember { arrayOf(photos) }   // the last list with photos in it: what the viewer shows while it fades after the last one is deleted
        if (photos.isNotEmpty()) some[0] = photos
        LaunchedEffect(photos.isEmpty()) { if (photos.isEmpty()) open = false }
        SharedTransitionLayout(Modifier.fillMaxSize()) {
            AnimatedContent(open && photos.isNotEmpty(), label = "photo",
                transitionSpec = { fadeIn() togetherWith fadeOut() }) { shown ->
                if (!shown) PhotoGrid(photos, grid, last, onBack, this@SharedTransitionLayout, this, all.size, if (details.isNullOrEmpty()) null else ({ wide, m ->
                    PhotoFinder(search, filter, wide, m, setFilter)
                }), { setFilter(PhotoFilter()) }) { last = it.id; open = true }
                else PhotoViewer(some[0], last ?: 0, this@SharedTransitionLayout, this, details, search, onShown = { last = it }, onFind = { setFilter(it); open = false }) { at ->
                    // the tile it goes back into has to be on screen
                    last = at
                    val index = gridIndex(photos, at)
                    scope.launch {
                        if (grid.layoutInfo.visibleItemsInfo.none { it.index == index }) grid.scrollToItem(index)
                        open = false
                    }
                }
            }
        }
    }
    BackHandler(enabled = !open, onBack = onBack)
}

/** The days under the newest photo; its own day has no heading, the newest photo carries it. */
private class Day(val key: String, val heading: Boolean, val photos: List<Photo>)
private fun days(photos: List<Photo>): List<Day> {
    val first = PhotoStore.byDay(photos.take(1)) { it.takenMs }.firstOrNull()?.first
    return PhotoStore.byDay(photos.drop(1)) { it.takenMs }.map { (day, list) -> Day(day.toString(), day != first, list) }
}

/** Where a photo is in the grid: the newest photo, then per day a heading and its photos. */
private fun gridIndex(photos: List<Photo>, id: Long): Int {
    if (photos.firstOrNull()?.id == id) return 0
    var i = 1
    for (day in days(photos)) {
        if (day.heading) i++
        val at = day.photos.indexOfFirst { it.id == id }
        if (at >= 0) return i + at
        i += day.photos.size
    }
    return 0
}

@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
private fun PhotoGrid(photos: List<Photo>, state: LazyGridState, focus: Long?, onBack: () -> Unit, shared: SharedTransitionScope,
                      visible: AnimatedVisibilityScope, all: Int, finder: (@Composable (Boolean, Modifier) -> Unit)?, onClear: () -> Unit, onOpen: (Photo) -> Unit) {
    val ctx = LocalContext.current
    val days = remember(photos) { days(photos) }
    // the gamepad starts here; the photo last seen may be gone. Only as the page opens: later the focus is where the player searches
    val first = remember { photos.firstOrNull { it.id == focus } ?: photos.firstOrNull() }
    val start = remember { FocusRequester() }
    LaunchedEffect(Unit) { withFrameNanos {}; runCatching { start.requestFocus() } }
    val tile: @Composable (Photo, Modifier, Int, RoundedCornerShape) -> Unit = { p, m, size, shape ->
        with(shared) {
            PhotoImage(p, m.sharedElement(rememberSharedContentState(p.id), visible).clip(shape).focusRing(shape)
                .then(if (p.id == first?.id) Modifier.focusRequester(start) else Modifier)
                .clickable(role = Role.Button) { onOpen(p) }, size, stringResource(R.string.ui_photo_taken, photoTime(ctx, p.takenMs)))
        }
    }
    val inRow = finder != null && LocalConfiguration.current.screenWidthDp >= 800   // the search beside the title: a phone on its side has little height
    Column(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.safeDrawing)) {
        Row(Modifier.fillMaxWidth().padding(8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            IconButton(onClick = onBack, modifier = Modifier.size(56.dp).focusRing(CircleShape)) {
                Icon(Icons.AutoMirrored.Rounded.ArrowBack, stringResource(R.string.ui_back), tint = Rc.text)
            }
            Heading(stringResource(R.string.ui_photos), if (inRow) Modifier.padding(end = 12.dp) else Modifier.weight(1f))
            if (inRow) finder?.invoke(true, Modifier.weight(1f))
            if (all > 0) Text(if (photos.size == all) "$all" else "${photos.size} / $all", Modifier.padding(horizontal = 12.dp), style = MaterialTheme.typography.titleMedium, color = Rc.text2)
        }
        if (!inRow) finder?.invoke(false, Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, bottom = 8.dp))
        if (photos.isEmpty() && all > 0) {
            Column(Modifier.fillMaxSize().padding(32.dp), Arrangement.spacedBy(16.dp, Alignment.CenterVertically), Alignment.CenterHorizontally) {
                Body(stringResource(R.string.ui_photo_none_found))
                RcButton(stringResource(R.string.ui_photo_show_all), onClear)
            }
            return@Column
        }
        if (photos.isEmpty()) {
            Column(Modifier.fillMaxSize().padding(32.dp), Arrangement.spacedBy(16.dp, Alignment.CenterVertically), Alignment.CenterHorizontally) {
                Icon(Icons.Rounded.PhotoCamera, null, tint = Rc.accent, modifier = Modifier.size(48.dp))
                Body(stringResource(R.string.ui_photos_empty))
            }
            return@Column
        }
        LazyVerticalGrid(GridCells.Adaptive(152.dp), Modifier.fillMaxSize(), state, PaddingValues(start = 16.dp, end = 16.dp, bottom = 24.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            item(photos.first().id, { GridItemSpan(maxLineSpan) }) { Newest(photos.first(), tile) }
            for (day in days) {
                if (day.heading) item(day.key, { GridItemSpan(maxLineSpan) }) {
                    Text(photoDay(day.photos.first().takenMs), Modifier.padding(top = 12.dp, start = 4.dp).semantics { heading() },
                        style = MaterialTheme.typography.titleMedium, color = Rc.text)
                }
                items(day.photos, { it.id }) { tile(it, Modifier.fillMaxWidth().aspectRatio(16f / 10f).animateItem(), THUMB, RoundedCornerShape(Rc.radiusSm)) }
            }
        }
    }
}

/** The newest photo across the whole width, in its own shape while that leaves room for the rest. */
@Composable
private fun Newest(photo: Photo, tile: @Composable (Photo, Modifier, Int, RoundedCornerShape) -> Unit) {
    val most = (LocalConfiguration.current.screenHeightDp * 0.56f).dp
    val shape = RoundedCornerShape(Rc.radiusLg)
    val wide = isWide()
    Box(Modifier.fillMaxWidth()) {
        tile(photo, if (wide) Modifier.fillMaxWidth().height(most) else Modifier.fillMaxWidth().aspectRatio((photo.width.toFloat() / photo.height.coerceAtLeast(1)).coerceIn(1f, 1.9f)),
            THUMB_LARGE, shape)
        Box(Modifier.align(Alignment.BottomStart).fillMaxWidth().clip(RoundedCornerShape(bottomStart = Rc.radiusLg, bottomEnd = Rc.radiusLg))
            .background(Brush.verticalGradient(listOf(Color.Transparent, Color(0xB3000000)))).padding(start = 20.dp, end = 20.dp, top = 40.dp, bottom = 16.dp)) {
            Text(photoDay(photo.takenMs), style = MaterialTheme.typography.titleLarge, color = Color.White)
        }
    }
}
