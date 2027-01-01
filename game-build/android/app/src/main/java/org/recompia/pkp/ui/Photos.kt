// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.ui

import android.animation.ValueAnimator
import android.content.Context
import android.database.ContentObserver
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import android.text.format.DateUtils
import android.util.LruCache
import android.util.Size
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.spring
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.KeyboardArrowRight
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import org.recompia.pkp.Photo
import org.recompia.pkp.PhotoStore
import org.recompia.pkp.R

// The player's photos in the launcher: what every photo view shares, and the stack of prints on Home.

/** The photos in the gallery, newest first, kept up to date while shown (a photo taken, or deleted in another app); null until read. */
@Composable
fun rememberPhotos(): List<Photo>? {
    val ctx = LocalContext.current.applicationContext
    var changes by remember { mutableIntStateOf(0) }
    DisposableEffect(Unit) {
        val seen = object : ContentObserver(Handler(Looper.getMainLooper())) { override fun onChange(self: Boolean) { changes++ } }
        ctx.contentResolver.registerContentObserver(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, true, seen)
        onDispose { ctx.contentResolver.unregisterContentObserver(seen) }
    }
    LifecycleEventEffect(Lifecycle.Event.ON_RESUME) { changes++ }   // a change made while the launcher was cached is reported late
    return produceState<List<Photo>?>(null, changes) {
        if (value != null) delay(150)   // one read for a burst of changes
        value = withContext(Dispatchers.IO) { PhotoStore.list(ctx) }
    }.value
}

/** Small pictures of the photos, by photo and size; Android keeps its own copies on disk, so these are quick to get again. */
private val thumbs = object : LruCache<String, Bitmap>(24 shl 20) {
    override fun sizeOf(key: String, value: Bitmap) = value.allocationByteCount
}

/** The photo itself, at least [size] pixels on its long side: Android's own thumbnails are only about half the screen's width. */
private fun decode(ctx: Context, uri: Uri, size: Int): Bitmap = ImageDecoder.decodeBitmap(ImageDecoder.createSource(ctx.contentResolver, uri)) { d, info, _ ->
    d.setTargetSampleSize((maxOf(info.size.width, info.size.height) / size).coerceAtLeast(1))
}

const val THUMB = 512
const val THUMB_LARGE = 1280

/** [photo] about [size] pixels wide: at once when it was shown before, else when it is ready (null until then, or when it is gone). */
@Composable
fun rememberThumb(photo: Photo, size: Int = THUMB): ImageBitmap? {
    val ctx = LocalContext.current.applicationContext
    val key = "${photo.id}/$size"
    return produceState(thumbs[key]?.asImageBitmap(), key) {
        value = (thumbs[key] ?: withContext(Dispatchers.IO) {
            runCatching { if (size > THUMB) decode(ctx, photo.uri, size) else ctx.contentResolver.loadThumbnail(photo.uri, Size(size, size), null) }.getOrNull()
        }?.also { thumbs.put(key, it) })?.asImageBitmap()
    }.value
}

/** A photo cropped to its box; the plain surface shows until it is there. */
@Composable
fun PhotoImage(photo: Photo, modifier: Modifier = Modifier, size: Int = THUMB, description: String? = null) {
    val picture = rememberThumb(photo, size)
    Box(modifier.background(Rc.solidRaised)) {
        if (picture != null) Image(picture, description, Modifier.fillMaxSize(), contentScale = ContentScale.Crop)
    }
}

/** "Today", "Yesterday", "3 days ago", then the date, in the player's language. */
fun photoDay(ms: Long): String =
    DateUtils.getRelativeTimeSpanString(ms, System.currentTimeMillis(), DateUtils.DAY_IN_MILLIS).toString().replaceFirstChar { it.titlecase() }

fun photoTime(ctx: Context, ms: Long): String =
    DateUtils.formatDateTime(ctx, ms, DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_YEAR or DateUtils.FORMAT_SHOW_TIME)

/** The newest photo Home has shown: a newer one drops onto the stack once. */
private const val SEEN = "photos_seen"

/** Home's way to the photos: the newest three as prints on a pile, and how many there are. Shows nothing without photos. */
@Composable
fun PhotoStack(onOpen: () -> Unit) {
    val photos = rememberPhotos()
    if (photos.isNullOrEmpty()) return
    val ctx = LocalContext.current
    val shape = RoundedCornerShape(Rc.radiusLg)
    val newest = photos.first()
    val prefs = remember { ctx.getSharedPreferences("launcher", Context.MODE_PRIVATE) }
    val drop = remember(newest.id) { Animatable(if (newest.takenMs > prefs.getLong(SEEN, 0) && ValueAnimator.areAnimatorsEnabled()) 0f else 1f) }
    LaunchedEffect(newest.id) {
        if (newest.takenMs > prefs.getLong(SEEN, 0)) prefs.edit().putLong(SEEN, newest.takenMs).apply()
        if (drop.value == 1f) return@LaunchedEffect
        delay(250)   // after the screen itself has settled
        drop.animateTo(1f, spring(dampingRatio = 0.62f, stiffness = Spring.StiffnessLow))
    }
    Row(
        Modifier.fillMaxWidth().clip(shape).background(Rc.glassLight).border(1.dp, Rc.line, shape).focusRing(shape)
            .clickable(role = Role.Button, onClick = onOpen).padding(start = 20.dp, end = 16.dp, top = 16.dp, bottom = 16.dp),
        verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        BoxWithConstraints(Modifier.weight(1f).height(132.dp), contentAlignment = Alignment.Center) {
            val part = (maxWidth / 236.dp).coerceAtMost(1f)   // the pile's whole width: smaller prints on a narrow phone
            // back to front; the pile leans a little, the newest lies nearly straight on top
            val lean = listOf(Triple(-34, 5, -9f), Triple(30, 3, 7f), Triple(0, 0, -2f)).takeLast(photos.size.coerceAtMost(3))
            for ((i, place) in lean.withIndex()) {
                val photo = photos[lean.lastIndex - i]
                val top = i == lean.lastIndex
                Print(photo, part, Modifier.offset(place.first.dp * part, place.second.dp).graphicsLayer {
                    val away = if (top) 1f - drop.value else 0f
                    rotationZ = place.third + 16f * away
                    translationY = -210.dp.toPx() * away
                    scaleX = 1f + 0.35f * away; scaleY = scaleX
                    alpha = (1f - away * 1.1f).coerceIn(0f, 1f)
                })
            }
        }
        Column(Modifier.weight(0.62f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(stringResource(R.string.ui_photos), style = MaterialTheme.typography.titleLarge, color = Rc.text)
            Text("${photos.size}", style = MaterialTheme.typography.displaySmall, color = Rc.accent)
            Text(photoDay(newest.takenMs), style = MaterialTheme.typography.bodySmall, color = Rc.text2)
        }
        Icon(Icons.AutoMirrored.Rounded.KeyboardArrowRight, null, tint = Rc.text3, modifier = Modifier.size(24.dp))
    }
}

/** A photo as a paper print with a white edge. */
@Composable
private fun Print(photo: Photo, part: Float, modifier: Modifier) {
    val shape = RoundedCornerShape(6.dp)
    PhotoImage(photo, modifier.size(158.dp * part, 100.dp * part).shadow(10.dp, shape).background(Color(0xFFFDFBF6), shape).padding(5.dp).clip(RoundedCornerShape(3.dp)))
}

/** The player's own photo behind the launcher, in place of the theme's art; the theme keeps the colours. */
object LauncherPhoto {
    private const val KEY = "art_photo"
    private const val LARGE = 1600
    private const val SOFT = 96   // the small copy behind the other pages, blurred
    var sharp by mutableStateOf<ImageBitmap?>(null); private set
    var soft by mutableStateOf<ImageBitmap?>(null); private set
    var chosen by mutableStateOf(0L); private set

    private fun prefs(ctx: Context) = ctx.getSharedPreferences("launcher", Context.MODE_PRIVATE)

    fun set(ctx: Context, id: Long) {
        prefs(ctx).edit().putLong(KEY, id).apply()
        chosen = id
    }

    /** Back to the theme's art when the chosen photo is gone from the gallery, or in its trash. */
    suspend fun check(ctx: Context) {
        val id = prefs(ctx).getLong(KEY, 0)
        if (id == 0L) return
        val gone = withContext(Dispatchers.IO) {
            runCatching {
                ctx.contentResolver.query(PhotoStore.uri(id), arrayOf(MediaStore.MediaColumns.IS_TRASHED), null, null, null)?.use { !it.moveToFirst() || it.getInt(0) == 1 }
            }.getOrNull() ?: false
        }
        if (gone && prefs(ctx).getLong(KEY, 0) == id) set(ctx, 0)
    }

    /** Reads the chosen photo; the theme's art shows while there is none. */
    suspend fun load(ctx: Context) {
        chosen = prefs(ctx).getLong(KEY, 0)
        val pictures = if (chosen == 0L) null else withContext(Dispatchers.IO) {
            runCatching { PhotoStore.uri(chosen).let { u -> listOf(decode(ctx, u, LARGE), ctx.contentResolver.loadThumbnail(u, Size(SOFT, SOFT), null)).map { it.asImageBitmap() } } }.getOrNull()
        }
        sharp = pictures?.get(0); soft = pictures?.get(1)
    }
}
