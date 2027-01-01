// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp

import android.content.ContentUris
import android.content.ContentValues
import android.content.Context
import android.graphics.Bitmap
import android.media.ExifInterface
import android.net.Uri
import android.provider.MediaStore
import android.util.Log
import androidx.core.content.FileProvider
import java.io.File
import java.io.IOException
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap

/** A photo taken with the game's camera, as the phone's gallery keeps it. */
data class Photo(val uri: Uri, val id: Long, val takenMs: Long, val width: Int, val height: Int)

/**
 * The player's photos in the phone's gallery (Pictures/Recompia), written and read through MediaStore: an app's own pictures need no
 * permission there. Nothing is kept beside them: the gallery is the only list, so a photo deleted in another app is gone here too.
 */
object PhotoStore {
    const val FOLDER = "Pictures/Recompia/"
    private const val QUALITY = 95
    private val collection: Uri get() = MediaStore.Images.Media.getContentUri(MediaStore.VOLUME_EXTERNAL_PRIMARY)

    fun uri(id: Long): Uri = ContentUris.withAppendedId(collection, id)

    fun fileName(takenMs: Long, zone: ZoneId = ZoneId.systemDefault()): String =
        "Recompia_" + stamp("yyyyMMdd_HHmmss_SSS", takenMs, zone) + ".jpg"

    private fun stamp(pattern: String, ms: Long, zone: ZoneId) =
        DateTimeFormatter.ofPattern(pattern, Locale.ROOT).withZone(zone).format(Instant.ofEpochMilli(ms))

    /** Newest first, one list per day of [zone]. */
    fun <T> byDay(photos: List<T>, zone: ZoneId = ZoneId.systemDefault(), taken: (T) -> Long): List<Pair<LocalDate, List<T>>> =
        photos.sortedByDescending(taken).groupBy { Instant.ofEpochMilli(taken(it)).atZone(zone).toLocalDate() }.toList()

    /** Writes [picture] as a JPEG with its [details] (PhotoDetails) in it. Other apps see it only once it is complete (IS_PENDING); a failure leaves nothing and throws. */
    fun publish(ctx: Context, picture: Bitmap, takenMs: Long, details: String = ""): Uri {
        val cr = ctx.contentResolver
        val uri = cr.insert(collection, ContentValues().apply {
            put(MediaStore.Images.Media.DISPLAY_NAME, fileName(takenMs))
            put(MediaStore.Images.Media.MIME_TYPE, "image/jpeg")
            put(MediaStore.Images.Media.RELATIVE_PATH, FOLDER)
            put(MediaStore.Images.Media.DATE_TAKEN, takenMs)
            put(MediaStore.Images.Media.IS_PENDING, 1)
        }) ?: throw IOException("the gallery took no new picture")
        try {
            (cr.openOutputStream(uri, "w") ?: throw IOException("no output")).use {
                if (!picture.compress(Bitmap.CompressFormat.JPEG, QUALITY, it)) throw IOException("the picture could not be written")
            }
            // the gallery reads the date from the file: without it a scan would replace DATE_TAKEN with nothing. The picture is fine without.
            runCatching {
                cr.openFileDescriptor(uri, "rw")!!.use { fd ->
                    val zone = ZoneId.systemDefault()
                    ExifInterface(fd.fileDescriptor).apply {
                        val t = stamp("yyyy:MM:dd HH:mm:ss", takenMs, zone)
                        setAttribute(ExifInterface.TAG_DATETIME, t)
                        setAttribute(ExifInterface.TAG_DATETIME_ORIGINAL, t)
                        setAttribute(ExifInterface.TAG_SUBSEC_TIME_ORIGINAL, stamp("SSS", takenMs, zone))
                        setAttribute(ExifInterface.TAG_OFFSET_TIME_ORIGINAL, stamp("xxx", takenMs, zone))
                        setAttribute(ExifInterface.TAG_SOFTWARE, "Recompia")
                        if (details.isNotEmpty()) setAttribute(ExifInterface.TAG_USER_COMMENT, PhotoDetails.ascii(details))
                        saveAttributes()
                    }
                }
            }.onFailure { Log.w(Paths.TAG, "photo: no date or details in the file", it) }
            if (cr.update(uri, ContentValues().apply { put(MediaStore.Images.Media.IS_PENDING, 0) }, null, null) != 1)
                throw IOException("the picture could not be finished")
            return uri
        } catch (e: Throwable) {
            runCatching { cr.delete(uri, null, null) }
            throw e
        }
    }

    /** Every finished photo in the folder, newest first. Reads a database: not for the UI thread. */
    fun list(ctx: Context): List<Photo> {
        val c = MediaStore.Images.Media.DATE_TAKEN
        val columns = arrayOf(MediaStore.Images.Media._ID, c, MediaStore.Images.Media.DATE_ADDED, MediaStore.Images.Media.WIDTH, MediaStore.Images.Media.HEIGHT)
        return runCatching {
            ctx.contentResolver.query(collection, columns, "${MediaStore.Images.Media.RELATIVE_PATH} = ?", arrayOf(FOLDER), null)?.use { q ->
                buildList {
                    while (q.moveToNext()) {
                        val id = q.getLong(0)
                        val taken = q.getLong(1).takeIf { it > 0 } ?: (q.getLong(2) * 1000)
                        add(Photo(uri(id), id, taken, q.getInt(3), q.getInt(4)))
                    }
                }.sortedByDescending { it.takenMs }
            }
        }.onFailure { Log.w(Paths.TAG, "photos: the gallery could not be read", it) }.getOrNull().orEmpty()
    }

    /** The details read so far, by photo; NONE for a photo without. A file never changes once it is in the gallery. */
    private val known = ConcurrentHashMap<Long, PhotoDetails>()
    private val NONE = PhotoDetails()

    /** The photos' details when all were read before, else null; quick. */
    fun knownDetails(photos: List<Photo>): Map<Long, PhotoDetails>? = if (photos.all { known.containsKey(it.id) }) read(photos) else null
    private fun read(photos: List<Photo>): Map<Long, PhotoDetails> =
        buildMap { for (p in photos) known[p.id]?.let { if (it !== NONE) put(p.id, it) } }

    /** All of them. Opens each new photo's file: not for the UI thread. */
    fun details(ctx: Context, photos: List<Photo>): Map<Long, PhotoDetails> {
        for (p in photos) if (!known.containsKey(p.id)) runCatching {
            ctx.contentResolver.openFileDescriptor(p.uri, "r")!!.use { fd ->
                known[p.id] = ExifInterface(fd.fileDescriptor).getAttribute(ExifInterface.TAG_USER_COMMENT)?.let(PhotoDetails::parse) ?: NONE
            }
        }.onFailure { Log.w(Paths.TAG, "photo: details not read", it) }
        return read(photos)
    }

    /** A copy of [photo] to give away: without the details, which hold the player's name. */
    fun copyToShare(ctx: Context, photo: Photo): Uri {
        val dir = File(ctx.cacheDir, "share").apply { mkdirs() }
        dir.listFiles()?.forEach { if (it.lastModified() < System.currentTimeMillis() - 3_600_000) it.delete() }   // another app may still read a newer one
        // under its name only once the details are gone: an app that got this photo before may be reading that file
        val part = File.createTempFile("photo", ".part", dir)
        ctx.contentResolver.openInputStream(photo.uri)!!.use { from -> part.outputStream().use { from.copyTo(it) } }
        ExifInterface(part).apply { setAttribute(ExifInterface.TAG_USER_COMMENT, null); saveAttributes() }
        val file = File(dir, fileName(photo.takenMs))
        if (!part.renameTo(file)) throw IOException("could not name ${file.name}")
        return FileProvider.getUriForFile(ctx, ctx.packageName + ".share", file)
    }
}
