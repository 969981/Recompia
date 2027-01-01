// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.app.WallpaperManager
import android.content.Context
import android.content.Intent
import android.graphics.ImageDecoder
import android.util.Log
import android.widget.Toast
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.AnimatedVisibilityScope
import androidx.compose.animation.ExperimentalSharedTransitionApi
import androidx.compose.animation.SharedTransitionScope
import androidx.compose.animation.core.animate
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculateCentroid
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.PagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.rounded.Delete
import androidx.compose.material.icons.rounded.Image
import androidx.compose.material.icons.rounded.Info
import androidx.compose.material.icons.rounded.Share
import androidx.compose.material.icons.rounded.Wallpaper
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onKeyEvent
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.util.lerp
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.recompia.pkp.Paths
import org.recompia.pkp.Photo
import org.recompia.pkp.PhotoDetails
import org.recompia.pkp.PhotoFilter
import org.recompia.pkp.PhotoSearch
import org.recompia.pkp.PhotoStore
import org.recompia.pkp.R
import kotlin.math.max
import kotlin.math.roundToInt

private const val MAX_ZOOM = 6f

/** One photo's zoom: how large it is drawn over its fitted size, and how far it is moved. */
private class Zoom {
    var scale by mutableFloatStateOf(1f)
    var offset by mutableStateOf(Offset.Zero)

    /** [box]: the screen, [fit]: the photo in it. The point under [at] stays there; the photo never leaves a gap it could fill. */
    fun to(s: Float, at: Offset, pan: Offset, box: IntSize, fit: Pair<Float, Float>) {
        val next = s.coerceIn(1f, MAX_ZOOM)
        val centre = at - Offset(box.width / 2f, box.height / 2f)
        val moved = centre - (centre - offset) * (next / scale) + pan
        val x = max(0f, (fit.first * next - box.width) / 2); val y = max(0f, (fit.second * next - box.height) / 2)
        scale = next
        offset = Offset(moved.x.coerceIn(-x, x), moved.y.coerceIn(-y, y))
    }
}

/** A photo's size inside [box]. */
private fun fitted(p: Photo, box: IntSize): Pair<Float, Float> {
    val a = if (p.width > 0 && p.height > 0) p.width.toFloat() / p.height else 16f / 9f
    return if (box.width < box.height * a) box.width.toFloat() to box.width / a else box.height * a to box.height.toFloat()
}

/**
 * The photos full screen, from [start]: swipe to turn, pinch or double tap to zoom, drag down to put the photo back and up for its
 * details, tap to hide the buttons. On a gamepad the D-pad and L / R turn, down goes to the buttons, B goes back. [onShown] gets each photo turned to,
 * [onClose] the last one, [onFind] what the player wants to see all photos of. [photos] is never empty.
 */
@OptIn(ExperimentalSharedTransitionApi::class)
@Composable
fun PhotoViewer(photos: List<Photo>, start: Long, shared: SharedTransitionScope, visible: AnimatedVisibilityScope,
                details: Map<Long, PhotoDetails>?, search: PhotoSearch, onShown: (Long) -> Unit, onFind: (PhotoFilter) -> Unit, onClose: (Long) -> Unit) {
    val ctx = LocalContext.current
    val act = activity()
    val scope = rememberCoroutineScope()
    val now by rememberUpdatedState(photos)
    // not saved: after a restart [start] is the photo last shown, while its place in the list may have changed
    val pager = remember { PagerState(photos.indexOfFirst { it.id == start }.coerceAtLeast(0)) { now.size } }
    var chrome by remember { mutableStateOf(true) }
    var asking by remember { mutableStateOf(false) }
    var telling by remember { mutableStateOf(false) }
    var drag by remember { mutableFloatStateOf(0f) }
    val away = (drag / 900f).coerceIn(0f, 1f)
    val photo = photos[pager.currentPage.coerceIn(photos.indices)]
    // the shown photo stays the shown one when the list changes under it (a new photo, one deleted elsewhere)
    var shownId by remember { mutableStateOf(start) }
    LaunchedEffect(pager) { snapshotFlow { pager.settledPage }.collect { p -> now.getOrNull(p)?.let { shownId = it.id } } }
    LaunchedEffect(photos) {
        val at = photos.indexOfFirst { it.id == shownId }
        if (at < 0) shownId = photo.id else if (at != pager.currentPage) pager.scrollToPage(at)
    }
    LaunchedEffect(shownId) { onShown(shownId) }
    val close = { onClose(photo.id) }
    val turn = { by: Int -> scope.launch { pager.animateScrollToPage((pager.targetPage + by).coerceIn(photos.indices)) }; Unit }

    BackHandler(onBack = close)
    DisposableEffect(chrome) {
        val bars = WindowCompat.getInsetsController(act.window, act.window.decorView)
        bars.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        if (chrome) bars.show(WindowInsetsCompat.Type.systemBars()) else bars.hide(WindowInsetsCompat.Type.systemBars())
        onDispose { bars.show(WindowInsetsCompat.Type.systemBars()) }
    }
    val picture = remember { FocusRequester() }
    val buttons = remember { FocusRequester() }
    // again once the grid is gone: the tile that had the focus takes it along when it leaves
    LaunchedEffect(visible.transition.currentState) { runCatching { picture.requestFocus() } }

    Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 1f - 0.75f * away)).onPreviewKeyEvent {
        if (it.type != KeyEventType.KeyDown) return@onPreviewKeyEvent false
        when (it.key) { Key.ButtonL1 -> { turn(-1); true }; Key.ButtonR1 -> { turn(1); true }; else -> false }
    }) {
        // the photo's own focus, apart from the pager: that one passes the focus on to what is in it
        Box(Modifier.fillMaxSize().focusRequester(picture).onKeyEvent {
            if (it.type != KeyEventType.KeyDown) return@onKeyEvent false
            when (it.key) {
                Key.DirectionLeft -> { turn(-1); true }
                Key.DirectionRight -> { turn(1); true }
                Key.DirectionDown -> {   // the buttons lie over the photo, so a search below it finds nothing
                    chrome = true
                    scope.launch { withFrameNanos { }; runCatching { buttons.requestFocus() } }
                    true
                }
                Key.DirectionCenter, Key.ButtonA, Key.Enter -> { chrome = !chrome; true }
                else -> false
            }
        }.focusable())
        HorizontalPager(pager, Modifier.fillMaxSize(), pageSpacing = 16.dp, key = { photos.getOrNull(it)?.id ?: it }) { page ->
            val p = photos.getOrNull(page) ?: return@HorizontalPager
            val zoom = remember(p.id) { Zoom() }
            if (pager.settledPage != page) LaunchedEffect(Unit) { zoom.scale = 1f; zoom.offset = Offset.Zero }
            ZoomablePhoto(p, zoom, if (page == pager.currentPage) with(shared) { Modifier.sharedElement(rememberSharedContentState(p.id), visible) } else Modifier,
                drag, onTap = { chrome = !chrome }, onDrag = { drag += it }, onDrop = {
                    if (drag > 260f) close() else {
                        if (drag < -160f) telling = true
                        scope.launch { animate(drag, 0f) { v, _ -> drag = v } }
                    }
                })
        }
        AnimatedVisibility(chrome && away < 0.05f, enter = fadeIn(), exit = fadeOut()) {
            Box(Modifier.fillMaxSize()) {
                Row(Modifier.fillMaxWidth().background(Brush.verticalGradient(listOf(Color(0x99000000), Color.Transparent)))
                    .windowInsetsPadding(WindowInsets.safeDrawing).padding(8.dp), verticalAlignment = Alignment.CenterVertically) {
                    Action(Icons.AutoMirrored.Rounded.ArrowBack, stringResource(R.string.ui_back), close)
                    Column(Modifier.padding(horizontal = 8.dp).weight(1f)) {
                        Text(photoTime(ctx, photo.takenMs), style = MaterialTheme.typography.titleMedium, color = Color.White)
                        photoPlace(ctx, details?.get(photo.id), search.where(photo.id))?.let { Text(it, style = MaterialTheme.typography.bodyMedium, color = Color(0xCCFFFFFF), maxLines = 1, overflow = TextOverflow.Ellipsis) }
                    }
                    Text("${pager.currentPage + 1} / ${photos.size}", Modifier.padding(end = 12.dp), style = MaterialTheme.typography.labelLarge, color = Color(0xCCFFFFFF))
                }
                Row(Modifier.align(Alignment.BottomCenter).fillMaxWidth().onPreviewKeyEvent {
                    (it.key == Key.DirectionUp).also { up -> if (up) picture.requestFocus() }
                }.background(Brush.verticalGradient(listOf(Color.Transparent, Color(0x99000000))))
                    .windowInsetsPadding(WindowInsets.safeDrawing).padding(top = 24.dp, bottom = 8.dp), Arrangement.Center) {
                    Labelled(Icons.Rounded.Info, stringResource(R.string.ui_photo_details), Modifier.focusRequester(buttons)) { telling = true }
                    Labelled(Icons.Rounded.Share, stringResource(R.string.ui_share)) { scope.launch { share(ctx, photo) } }
                    Labelled(Icons.Rounded.Wallpaper, stringResource(R.string.ui_photo_wallpaper)) { wallpaper(ctx, photo) }
                    Labelled(Icons.Rounded.Image, stringResource(R.string.ui_photo_background)) {
                        LauncherPhoto.set(ctx, photo.id)
                        Toast.makeText(ctx, R.string.ui_photo_background_set, Toast.LENGTH_SHORT).show()
                    }
                    Labelled(Icons.Rounded.Delete, stringResource(R.string.ui_delete)) { asking = true }
                }
            }
        }
    }
    if (telling) PhotoSheet(photo, details?.get(photo.id), details != null, search, { telling = false; onFind(it) }) { telling = false }
    if (asking) AlertDialog(
        onDismissRequest = { asking = false }, containerColor = Rc.solidRaised,
        title = { Text(stringResource(R.string.ui_photo_delete_title), style = MaterialTheme.typography.headlineSmall) },
        text = { Text(stringResource(R.string.ui_photo_delete_text), style = MaterialTheme.typography.bodyLarge, color = Rc.text2) },
        dismissButton = { RcButton(stringResource(R.string.ui_cancel), { asking = false }, Modifier.initialFocus()) },
        confirmButton = {
            RcButton(stringResource(R.string.ui_delete), {
                asking = false
                // the next photo takes its place (the list follows the gallery), the one before it at the end; with none left the empty page shows
                val at = photos.indexOf(photo)
                val next = photos.getOrNull(at + 1) ?: photos.getOrNull(at - 1)
                scope.launch {
                    val gone = withContext(Dispatchers.IO) { runCatching { ctx.contentResolver.delete(photo.uri, null, null) == 1 }.getOrDefault(false) }
                    if (gone) { if (next != null) shownId = next.id; LauncherPhoto.check(ctx) }
                    else Toast.makeText(ctx, R.string.ui_photo_delete_failed, Toast.LENGTH_LONG).show()
                }
            }, kind = Kind.DANGER)
        },
    )
}

@Composable
private fun Action(icon: ImageVector, name: String, onClick: () -> Unit) =
    IconButton(onClick, Modifier.size(56.dp).clip(CircleShape).focusRing(CircleShape)) { Icon(icon, name, tint = Color.White, modifier = Modifier.size(26.dp)) }

/** A button with its name under it: the pictures alone do not say what they do to the photo. */
@Composable
private fun RowScope.Labelled(icon: ImageVector, name: String, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val shape = RoundedCornerShape(Rc.radiusSm)
    Column(modifier.weight(1f, fill = false).widthIn(max = 88.dp).fillMaxWidth().clip(shape).focusRing(shape).clickable(role = Role.Button, onClick = onClick).padding(horizontal = 4.dp, vertical = 10.dp),
        Arrangement.spacedBy(6.dp), Alignment.CenterHorizontally) {
        Icon(icon, null, tint = Color.White, modifier = Modifier.size(26.dp))
        Text(name, style = MaterialTheme.typography.labelSmall, color = Color.White, textAlign = TextAlign.Center, minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis)
    }
}

/** The photo in its full size, over the small picture until it is read. */
@Composable
private fun ZoomablePhoto(p: Photo, zoom: Zoom, shared: Modifier, drag: Float, onTap: () -> Unit, onDrag: (Float) -> Unit, onDrop: () -> Unit) {
    val ctx = LocalContext.current
    val scope = rememberCoroutineScope()
    val tap by rememberUpdatedState(onTap); val dragBy by rememberUpdatedState(onDrag); val drop by rememberUpdatedState(onDrop)
    val small = rememberThumb(p)
    val full by produceState<ImageBitmap?>(null, p.id) {
        value = withContext(Dispatchers.IO) {
            runCatching { ImageDecoder.decodeBitmap(ImageDecoder.createSource(ctx.contentResolver, p.uri)).asImageBitmap() }.getOrNull()
        }
    }
    androidx.compose.foundation.layout.BoxWithConstraints(Modifier.fillMaxSize()
        .pointerInput(p.id) {
            detectTapGestures(onTap = { tap() }, onDoubleTap = { at ->
                val fit = fitted(p, size)
                // the first double tap fills the screen (an upright phone and a wide photo), or doubles the size
                val from = zoom.scale; val to = if (from > 1.05f) 1f else max(2f, max(size.width / fit.first, size.height / fit.second)).coerceAtMost(MAX_ZOOM)
                scope.launch { animate(0f, 1f) { v, _ -> zoom.to(lerp(from, to, v), at, Offset.Zero, size, fit) } }
            })
        }
        .pointerInput(p.id) { detectVerticalDragGestures(onDragEnd = { drop() }, onDragCancel = { drop() }) { c, y -> c.consume(); dragBy(y) } }
        // innermost, so two fingers or a zoomed photo take the touch before the pager and the drag above
        .pointerInput(p.id) {
            awaitEachGesture {
                awaitFirstDown(requireUnconsumed = false)
                do {
                    val e = awaitPointerEvent()
                    val fingers = e.changes.count { it.pressed }
                    if (fingers > 1 || zoom.scale > 1f) {
                        val by = e.calculateZoom(); val pan = e.calculatePan()
                        if (by != 1f || pan != Offset.Zero) zoom.to(zoom.scale * by, e.calculateCentroid(useCurrent = false).takeIf { it != Offset.Unspecified } ?: Offset.Zero, pan, size, fitted(p, size))
                        e.changes.forEach { if (it.positionChanged()) it.consume() }
                    }
                } while (e.changes.any { it.pressed })
            }
        }, contentAlignment = Alignment.Center) {
        val (w, h) = with(androidx.compose.ui.platform.LocalDensity.current) { fitted(p, IntSize(constraints.maxWidth, constraints.maxHeight)).let { it.first.toDp() to it.second.toDp() } }
        // the box has the photo's own shape, so the tile's crop opens into the whole photo without a jump
        val picture = full ?: small
        val name = stringResource(R.string.ui_photo_taken, photoTime(ctx, p.takenMs))
        Box(Modifier.offset { IntOffset(0, drag.roundToInt()) }.size(w, h).then(shared)) {
            if (picture != null) Image(picture, name, Modifier.fillMaxSize().graphicsLayer {
                scaleX = zoom.scale; scaleY = zoom.scale; translationX = zoom.offset.x; translationY = zoom.offset.y
            }, contentScale = ContentScale.Crop)
        }
    }
}

/** What is given away is a copy without the details. */
private suspend fun share(ctx: Context, p: Photo) {
    val uri = withContext(Dispatchers.IO) { runCatching { PhotoStore.copyToShare(ctx, p) }.onFailure { Log.w(Paths.TAG, "photo: no copy to share", it) }.getOrNull() }
    if (uri == null) { Toast.makeText(ctx, R.string.ui_photo_share_failed, Toast.LENGTH_LONG).show(); return }
    start(ctx, Intent.createChooser(Intent(Intent.ACTION_SEND).setType("image/jpeg")
        .putExtra(Intent.EXTRA_STREAM, uri).apply { clipData = android.content.ClipData.newRawUri(null, uri) }.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION), null))
}

/** Android's own crop and preview page for it; phones without one offer the apps that can set a picture. */
private fun wallpaper(ctx: Context, p: Photo) = start(ctx, runCatching { WallpaperManager.getInstance(ctx).getCropAndSetWallpaperIntent(p.uri) }.getOrElse {
    Intent.createChooser(Intent(Intent.ACTION_ATTACH_DATA).setDataAndType(p.uri, "image/jpeg").putExtra("mimeType", "image/jpeg"), null)
}.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION))

private fun start(ctx: Context, i: Intent) { runCatching { ctx.startActivity(i) }.onFailure { Log.w(Paths.TAG, "photo: no app for ${i.action}", it) } }
