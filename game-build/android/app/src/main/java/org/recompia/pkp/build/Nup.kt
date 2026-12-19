// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.build

import com.github.luben.zstd.ZstdIOException
import com.github.luben.zstd.ZstdInputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.FileChannel
import java.security.MessageDigest

/**
 * A .nup game package (format 1, https://github.com/a55uka/nup SPEC.md), read to be unpacked into a dump folder. Its checks follow
 * the PC launcher's reader (launcher/src-tauri/src/nup.rs): the header, the SHA-256 of the table of contents, every record's bounds
 * and every name are checked when it is opened, before anything is written; each file is checked against its size and SHA-256 when
 * it is written. A file is stored (codec 0) or one zstd frame (codec 1, decoded by zstd-jni). No Android types: [FileChannel] only.
 */
class Nup private constructor(private val ch: FileChannel, val stamp: String, val programs: List<Program>, val addOns: List<Pair<String, List<Entry>>>) {
    class Entry(val path: String, val size: Long, val offset: Long, val stored: Long, val zstd: Boolean, val sha: ByteArray)

    /**
     * A base game ([update] false) or an update; [romfs] has the base's files under a non-standalone update's own. [needsBase]: a
     * non-standalone update in a package with no base game, so [romfs] holds only the files the update changes. [merged]: the base's
     * files were put under the update's.
     */
    class Program(val update: Boolean, val version: Long, val exefs: List<Entry>, val romfs: List<Entry>, val needsBase: Boolean, val merged: Boolean = false)

    /** The package is damaged or incomplete: the message says what was found. */
    open class Damaged(message: String) : IOException(message)

    /** The file is not a .nup package at all. */
    class NotNup : Damaged("it is not a .nup package")

    /** The package uses a format or compression newer than this reader: a newer Recompia reads it. */
    class Newer(message: String) : Damaged(message)

    /** The first [n] bytes of a file (fewer when it is shorter), decoded. */
    fun head(e: Entry, n: Int): ByteArray = try {
        open(e).use { readUpTo(it, n) }
    } catch (x: ZstdIOException) {
        throw Damaged("${e.path} cannot be decompressed (${x.message})")
    }

    /**
     * Writes [e] to [dst] through `<dst>.part`, renamed once its size and SHA-256 match the record. A [dst] that already has the
     * size is kept when [resume] is set (a stopped unpack of this same package). Returns false when it was kept.
     */
    fun extract(e: Entry, dst: File, resume: Boolean, cancelled: () -> Boolean, moved: (Long) -> Unit): Boolean {
        if (resume && dst.isFile && dst.length() == e.size) { moved(e.size); return false }
        val dir = dst.parentFile!!
        if (!dir.isDirectory && !dir.mkdirs()) throw IOException("cannot create $dir")
        val part = File(dir, dst.name + ".part")
        dst.delete() // replaced anyway: its room is free while the new one is written
        try {
            val md = MessageDigest.getInstance("SHA-256")
            var n = 0L
            open(e).use { input ->
                FileOutputStream(part).use { o ->
                    val buf = ByteArray(1 shl 20)
                    while (true) {
                        if (cancelled()) throw InterruptedException()
                        val got = try { input.read(buf) } catch (x: ZstdIOException) { throw Damaged("${e.path} cannot be decompressed (${x.message})") }
                        if (got < 0) break
                        // a frame that decodes to more than its record says (a damaged or hostile package) is stopped here, not
                        // written until the storage is full
                        if (got > e.size - n) throw Damaged("${e.path} is larger than its record")
                        md.update(buf, 0, got)
                        o.write(buf, 0, got)
                        n += got
                        moved(got.toLong())
                    }
                }
            }
            if (n != e.size || !md.digest().contentEquals(e.sha)) throw Damaged("${e.path} does not match its checksum")
        } catch (x: Throwable) {
            part.delete()
            throw x
        }
        if (!part.renameTo(dst)) throw IOException("cannot rename $part")
        return true
    }

    private fun open(e: Entry): InputStream {
        val raw = Extent(e.offset, e.stored)
        return if (e.zstd) ZstdInputStream(raw) else raw
    }

    /** The bytes [pos] to [pos] + [left] of the package, by positional reads (the channel's own position is never used). */
    private inner class Extent(private var pos: Long, private var left: Long) : InputStream() {
        override fun read(): Int {
            val b = ByteArray(1)
            return if (read(b, 0, 1) < 0) -1 else b[0].toInt() and 0xff
        }

        override fun read(b: ByteArray, off: Int, len: Int): Int {
            if (left <= 0) return -1
            val n = ch.read(ByteBuffer.wrap(b, off, minOf(len.toLong(), left).toInt()), pos)
            if (n <= 0) throw Damaged("the file ends early")
            pos += n; left -= n
            return n
        }
    }

    companion object {
        private val MAGIC = byteArrayOf('N'.code.toByte(), 'U'.code.toByte(), 'P'.code.toByte(), 1)
        private const val NO_DIR = 0xFFFFFFFFL
        private const val KIND_BASE = 0
        private const val KIND_UPDATE = 1
        private const val KIND_ADDON = 2
        /** The largest table of contents read: the 3.0.0 game's is under 100 KiB; it is held in memory whole. */
        private const val MAX_TOC = 64L shl 20
        /** The largest file a record may name (the game's largest is under 2 GiB): keeps every sum of sizes far from overflowing. */
        private const val MAX_FILE = 1L shl 40

        /** The file starts with the .nup magic (whatever its name). */
        fun isNup(f: File): Boolean = runCatching { f.inputStream().use { readUpTo(it, 4).contentEquals(MAGIC) } }.getOrDefault(false)

        // InputStream.readNBytes and ByteBuffer's absolute bulk get need a newer Android than minSdk 30
        private fun readUpTo(i: InputStream, n: Int): ByteArray {
            val b = ByteArray(n)
            var got = 0
            while (got < n) { val r = i.read(b, got, n - got); if (r < 0) break; got += r }
            return b.copyOf(got)
        }

        private fun ByteBuffer.bytes(at: Int, n: Int) = array().copyOfRange(at, at + n)

        fun read(ch: FileChannel): Nup = try {
            parse(ch)
        } catch (e: IndexOutOfBoundsException) {
            throw Damaged("its table of contents is out of bounds")
        } catch (e: IllegalArgumentException) {
            throw Damaged("its table of contents is out of bounds")
        }

        private fun readAt(ch: FileChannel, pos: Long, n: Int): ByteBuffer {
            val b = ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN)
            while (b.hasRemaining()) if (ch.read(b, pos + b.position()) <= 0) throw Damaged("the file ends early")
            return b.flip() as ByteBuffer
        }

        private fun name(n: String): String {
            if (n.isEmpty() || n == "." || n == ".." || n.any { it in "/\\:\u0000<>\"|?*" || it < ' ' }) throw Damaged("it holds a file name that cannot be used: \"$n\"")
            return n
        }

        private fun parse(ch: FileChannel): Nup {
            val real = ch.size()
            if (real < 0x80) throw NotNup()
            val sb = readAt(ch, 0, 0x80)
            if (!sb.bytes(0, 4).contentEquals(MAGIC)) throw NotNup()
            val headerSize = (sb.getShort(4).toLong() and 0xffff)
            val tocOffset = sb.getLong(0x08)
            val tocSize = sb.getLong(0x10)
            val tocHash = sb.bytes(0x18, 32)
            val blobOffset = sb.getLong(0x38)
            val fileSize = sb.getLong(0x40)
            val pkgCount = sb.getInt(0x48)
            if (sb.getInt(0x4C) != 0) throw Newer("it was made with a newer .nup format")
            if (fileSize != real) throw Damaged("it is $real bytes, its header says $fileSize (an incomplete download or copy)")
            if (headerSize < 0x80 || tocOffset != headerSize || blobOffset % 16 != 0L || tocSize < 0 || tocSize > MAX_TOC ||
                tocOffset + tocSize > blobOffset || blobOffset > real) throw Damaged("it does not match its header")
            if (pkgCount !in 1..4096) throw Damaged("its package count is not valid")
            val uuid = sb.bytes(0x50, 16)

            val toc = readAt(ch, tocOffset, tocSize.toInt())
            if (!MessageDigest.getInstance("SHA-256").digest(toc.array()).contentEquals(tocHash)) throw Damaged("its table of contents does not match its checksum")
            if (!toc.bytes(0, 4).contentEquals(byteArrayOf('T'.code.toByte(), 'O'.code.toByte(), 'C'.code.toByte(), 1)))
                throw Damaged("its table of contents is not valid")
            fun u32(o: Int) = toc.getInt(o).toLong() and 0xffffffffL
            val len = toc.limit().toLong()
            val dirCount = toc.getLong(8)
            val fileCount = toc.getLong(0x10)
            val poolOff = toc.getLong(0x18)
            val poolSize = toc.getLong(0x20)
            if (u32(4) != pkgCount.toLong() || dirCount !in 0..len / 0x18 || fileCount !in 0..len / 0x50 ||
                poolOff !in 0..len || poolSize !in 0..len - poolOff) throw Damaged("its table of contents is inconsistent")
            fun str(o: Int): String {
                val off = u32(o); val n = u32(o + 4)
                if (off + n > poolSize) throw Damaged("a name is out of bounds")
                return String(toc.array(), (poolOff + off).toInt(), n.toInt(), Charsets.UTF_8)
            }
            val pkgAt = 0x30
            val dirAt = pkgAt + 0x40 * pkgCount
            val fileAt = dirAt + 0x18 * dirCount.toInt()
            val childAt = fileAt + 0x50 * fileCount.toInt()
            if (childAt > poolOff) throw Damaged("its table of contents is inconsistent")
            var slots = 0L
            for (d in 0 until dirCount.toInt()) slots += u32(dirAt + 0x18 * d + 0xC)
            if (childAt + 4 * slots > poolOff) throw Damaged("its folder listing runs past the table of contents")

            fun file(i: Int): Entry {
                val at = fileAt + 0x50 * i
                val n = name(str(at))
                val size = toc.getLong(at + 8); val off = toc.getLong(at + 0x10); val stored = toc.getLong(at + 0x18)
                val codec = toc.get(at + 0x40).toInt()
                if (codec !in 0..1) throw Newer("$n uses a compression ($codec) Recompia does not know")
                if (size !in 0..MAX_FILE || stored < 0 || (stored > 0 && (off < blobOffset || off % 16 != 0L || stored > real - off))) throw Damaged("$n points outside the file")
                if (codec == 0 && stored != size) throw Damaged("$n has the wrong stored size")
                return Entry(n, size, off, stored, codec == 1, toc.bytes(at + 0x20, 32))
            }
            // a tree names each folder and file once: a listing that reaches more (folders listed under several parents, or many
            // packages naming the same folders) is refused before it multiplies into millions of entries. One count for the whole
            // package: a folder is walked once (trees), and the base game under each update counts again, so a few times the
            // number of folders and files is plenty for a real package
            val seen = IntArray(1)
            val limit = 4 * (dirCount + fileCount) + 64
            fun walk(d: Long, prefix: String, depth: Int, out: MutableList<Entry>) {
                if (depth > 64) throw Damaged("its folder tree is too deep")
                if (d >= dirCount) throw Damaged("it refers to a folder that does not exist")
                val at = dirAt + 0x18 * d.toInt()
                val first = u32(at + 8); val count = u32(at + 0xC)
                if (first + count > slots) throw Damaged("its folder listing is out of bounds")
                for (s in first until first + count) {
                    if (++seen[0] > limit) throw Damaged("its folder tree is not valid")
                    val id = u32(childAt + 4 * s.toInt())
                    when {
                        id < dirCount -> walk(id, prefix + name(str(dirAt + 0x18 * id.toInt())) + "/", depth + 1, out)
                        id - dirCount < fileCount -> file((id - dirCount).toInt()).let { out += Entry(prefix + it.path, it.size, it.offset, it.stored, it.zstd, it.sha) }
                        else -> throw Damaged("it refers to a file that does not exist")
                    }
                }
            }
            val trees = HashMap<Long, List<Entry>>()
            fun tree(d: Long): List<Entry> = if (d == NO_DIR) emptyList() else trees.getOrPut(d) { mutableListOf<Entry>().also { walk(d, "", 0, it) } }

            class Pkg(val title: Long, val exefs: Long, val romfs: Long, val version: Long, val kind: Int, val standalone: Boolean)
            val pkgs = (0 until pkgCount).map { i ->
                val at = pkgAt + 0x40 * i
                Pkg(toc.getLong(at), u32(at + 0x0C), u32(at + 0x10), u32(at + 0x14), toc.get(at + 0x18).toInt() and 0xff, toc.get(at + 0x19).toInt() and 1 != 0)
            }
            val base = pkgs.firstOrNull { it.kind == KIND_BASE && it.romfs != NO_DIR }
            // newest update first, the base last; add-ons and system packages are not programs
            val programs = pkgs.filter { (it.kind == KIND_BASE || it.kind == KIND_UPDATE) && it.exefs != NO_DIR }
                .sortedWith(compareByDescending<Pkg> { it.kind }.thenByDescending { it.version })
                .map { p ->
                    val romfs = tree(p.romfs).toMutableList()
                    // a non-standalone update holds only what it changes: the base's files go under it (the update's win)
                    if (p.kind == KIND_UPDATE && !p.standalone && base != null) {
                        val own = romfs.mapTo(HashSet()) { it.path }
                        tree(base.romfs).filterTo(romfs) { it.path !in own }
                        seen[0] += romfs.size - own.size
                        if (seen[0] > limit) throw Damaged("its folder tree is not valid")
                    }
                    Program(p.kind == KIND_UPDATE, p.version, tree(p.exefs), romfs, p.kind == KIND_UPDATE && !p.standalone && base == null,
                        p.kind == KIND_UPDATE && !p.standalone && base != null)
                }
            val addOns = pkgs.filter { it.kind == KIND_ADDON && it.romfs != NO_DIR }.map { "%016X".format(it.title) to tree(it.romfs) }
            // the package's identity: its uuid, its size and its table of contents (a rebuilt package can keep the uuid and size)
            fun hex(b: ByteArray) = b.joinToString("") { "%02x".format(it) }
            return Nup(ch, hex(uuid) + ":" + real + ":" + hex(tocHash), programs, addOns)
        }
    }
}
