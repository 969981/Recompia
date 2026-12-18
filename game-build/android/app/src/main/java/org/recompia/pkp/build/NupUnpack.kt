// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp.build

import android.content.Context
import android.net.Uri
import android.os.ParcelFileDescriptor
import org.recompia.pkp.Paths
import org.recompia.pkp.R
import org.recompia.pkp.Storage
import org.recompia.pkp.ui.AppViewModel
import org.recompia.pkp.ui.DumpScanner
import java.io.File
import java.io.FileInputStream
import java.io.FileNotFoundException
import java.io.IOException

/**
 * A .nup game package unpacked into <dataRoot>/dump as exefs/, romfs/ and aoc/<id>/romfs/, the folder layout the scanner reads: what
 * the unpack writes and whether it can, with the player's message for every reason it cannot, and the stamp it leaves there. The plan
 * is worked out for the confirm card before the job starts and again by the job (BuildService), with the PC launcher's checks
 * (launcher/src-tauri/src/unpack.rs, nup.rs) before anything is written: the newest program whose main is a supported build, an
 * update that only holds what it changes only with its base game, then the free space.
 */
object NupUnpack {
    /** In <dataRoot>/dump: the package's stamp (uuid and size), the .nup it came from, and [DONE] once every file is written. */
    private const val STAMP = ".nup"
    private const val DONE = "done"
    /** Free space kept beyond a .nup's unpacked size. */
    private const val SPARE = 1L shl 30

    /** The stamp in <dataRoot>/dump: [source] is what Continue opens again; [done] is false while an unpack is stopped part way. */
    class Stamp(val id: String, val source: Uri?, val done: Boolean)

    /** [files]: every file the unpack writes; [total]: their size; [resume]: the dump holds a stopped unpack of this same package. */
    class Plan(val nup: Nup, val files: List<Pair<Nup.Entry, File>>, val total: Long, val resume: Boolean)

    fun stamp(): Stamp? = runCatching { File(Paths.dumpDir, STAMP).readLines() }.getOrNull()?.let { l ->
        Stamp(l.getOrNull(0)?.trim().orEmpty(), l.getOrNull(1)?.trim()?.takeIf { it.isNotEmpty() }?.let(Uri::parse), l.getOrNull(2)?.trim() == DONE)
    }

    /** The player's sentence for a package that cannot be read. */
    fun message(ctx: Context, e: Nup.Damaged): String = when (e) {
        is Nup.NotNup -> ctx.getString(R.string.ui_nup_err_not_nup)
        is Nup.Newer -> ctx.getString(R.string.ui_nup_err_newer)
        else -> ctx.getString(R.string.ui_nup_err_damaged, e.message)
    }

    /** Opens [uri], works out the [Plan] and runs [use] with it while the package is open; an IOException with the player's message when it cannot be unpacked. */
    fun <T> open(ctx: Context, uri: Uri, log: (String) -> Unit, use: (Plan) -> T): T {
        // moved or deleted since it was chosen (FileNotFoundException), or the read permission is gone (SecurityException)
        fun gone(e: Exception): Nothing {
            log("nup: $uri cannot be opened: $e")
            throw IOException(ctx.getString(R.string.ui_nup_err_gone))
        }
        val fd = try {
            if (uri.scheme == "file") ParcelFileDescriptor.open(File(uri.path.orEmpty()), ParcelFileDescriptor.MODE_READ_ONLY)
            else ctx.contentResolver.openFileDescriptor(uri, "r") ?: throw FileNotFoundException("no descriptor")
        } catch (e: FileNotFoundException) { gone(e) } catch (e: SecurityException) { gone(e) }
        return fd.use {
            // a file that is only in the cloud, or served as a stream, has no size and no positional reads
            if (it.statSize <= 0) {
                log("nup: $uri has no size (${it.statSize}): not a local file")
                throw IOException(ctx.getString(R.string.ui_nup_err_not_local))
            }
            FileInputStream(it.fileDescriptor).channel.use { ch -> use(plan(ctx, ch, uri, log)) }
        }
    }

    private fun plan(ctx: Context, ch: java.nio.channels.FileChannel, uri: Uri, log: (String) -> Unit): Plan {
        val started = System.currentTimeMillis()
        log("nup: $uri, ${ch.size()} bytes")
        fun <T> read(f: () -> T): T = try { f() } catch (e: Nup.Damaged) { log("nup: ${e.message}"); throw IOException(message(ctx, e)) }
        val nup = read { Nup.read(ch) }
        log("nup: package ${nup.stamp}, table of contents read in ${System.currentTimeMillis() - started} ms")
        val want = AppViewModel.loadSupported(ctx)
        val ids = read { nup.programs.map { p -> p.exefs.firstOrNull { it.path == "main" }?.let { DumpScanner.mainBuildId(nup.head(it, DumpScanner.MAIN_HEADER)) } } }
        val chosen = nup.programs.indices.firstOrNull { i ->
            ids[i] != null && nup.programs[i].romfs.isNotEmpty() && (want.builds.isEmpty() || want.builds.any { it.mainBuildId == ids[i] })
        }
        nup.programs.forEachIndexed { i, p ->
            log("nup: ${if (p.update) "update ${p.version}" else "base game"}: exefs ${p.exefs.size} files, romfs ${p.romfs.size} files " +
                "(${p.romfs.sumOf { it.size }} bytes)${if (p.needsBase) " without its base" else ""}, main build ${ids[i] ?: "none"}: " +
                if (i == chosen) "used" else "not used")
        }
        val version = want.builds.firstOrNull()?.versionText?.substringBefore(' ').orEmpty()   // the main build is the one to update to
        val program = nup.programs.getOrNull(chosen ?: -1) ?: throw IOException(when {
            nup.programs.none { it.romfs.isNotEmpty() } -> ctx.getString(R.string.ui_nup_err_no_game)
            ids.any { it?.startsWith(DumpScanner.OLDER_MAIN_BUILD) == true } ->
                ctx.getString(R.string.ui_dump_err_older_short) + " " + ctx.getString(R.string.ui_dump_fix_update, version)
            nup.programs.none { it.update } -> ctx.getString(R.string.ui_dump_err_base_only_short) + " " + ctx.getString(R.string.ui_dump_fix_update, version)
            else -> ctx.getString(R.string.ui_nup_err_version, want.versionsText)
        })
        // an update packed without its base game holds only the files it changes, unless its own romfs is the whole game (nup.rs romfs)
        if (program.needsBase && want.builds.none { program.romfs.size >= it.romfsFiles && program.romfs.sumOf { e -> e.size } >= it.romfsBytes })
            throw IOException(ctx.getString(R.string.ui_nup_err_needs_base))
        nup.addOns.forEach { (id, files) -> log("nup: add-on $id: ${files.size} files (${files.sumOf { it.size }} bytes)") }

        val dump = Paths.dumpDir
        val files = program.exefs.map { it to File(dump, "exefs/${it.path}") } + program.romfs.map { it to File(dump, "romfs/${it.path}") } +
            nup.addOns.flatMap { (id, l) -> l.map { it to File(dump, "aoc/$id/romfs/${it.path}") } }
        val total = files.sumOf { it.first.size }
        val resume = stamp()?.id == nup.stamp
        // what [begin] removes, and the files this unpack writes over (a file a resumed unpack keeps counts on both sides)
        val there = Copier.prune(dump, keep(files.map { it.second }, nup, uri), dry = true) + files.sumOf { it.second.length() }
        val free = Storage.freeBytes()
        log("nup: ${files.size} files, $total bytes; ${if (resume) "resuming" else "new unpack"}, $there bytes in the dump, $free bytes free")
        if (total + SPARE > free + there) throw IOException(ctx.getString(R.string.ui_err_no_space, BuildService.gib(total + SPARE - there), BuildService.gib(free)))
        return Plan(nup, files, total, resume)
    }

    /**
     * Before the first file: the stamp names the package and the .nup (not done yet, so a stop shows Continue), and what the dump holds
     * that this unpack does not write is removed (another layout's base/ and updates/, another version's files). Add-ons are kept when
     * the package has none: they may be the only copy of the player's DLC.
     */
    fun begin(plan: Plan, uri: Uri) {
        val dump = Paths.dumpDir.also { it.mkdirs() }
        File(dump, STAMP).writeText(plan.nup.stamp + "\n" + uri + "\n")
        Copier.prune(dump, keep(plan.files.map { it.second }, plan.nup, uri))
    }

    /** What [begin] keeps in the dump: the files it writes, the stamp, add-ons when the package has none, and the .nup itself when it was put in there. */
    private fun keep(files: List<File>, nup: Nup, uri: Uri) = files + File(Paths.dumpDir, STAMP) + listOfNotNull(Copier.fileOf(uri)) +
        if (nup.addOns.isEmpty()) listOf(File(Paths.dumpDir, "aoc")) else emptyList()

    /** Every file is written: the stamp says so (a stopped unpack is told from a finished one by this alone). */
    fun finish(plan: Plan, uri: Uri) = File(Paths.dumpDir, STAMP).writeText(plan.nup.stamp + "\n" + uri + "\n" + DONE + "\n")
}
