// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp

import android.content.Context
import java.io.File
import java.security.MessageDigest
import java.util.zip.ZipFile

/**
 * The player's Modtopia mods for the Mods screen, and the player's yes to a code mod's code (#1324). The game's own Mods tab switches
 * mods on and off but holds code the player has not allowed (runtime/src/mods/modtopia_host.cpp, ui/pkp_options_mods.cpp); on a PC the
 * launcher's Mods page records the yes with the core's mt_loader_trust_mod. The core is not reachable from the app's process (the app
 * has no JNI into it), so this writes exactly what mt_loader_trust_mod writes, for packages only:
 *  - a .pkmod or .zip's checksum is the sha256 of the whole file (mt_loader.c from_zip), its id the manifest's top-level `id`
 *    (mod.toml at the package's root or in its one top folder, zip_manifest_prefix);
 *  - the yes is `"<id>" = "<sha256>"` under `[code]` in known-code.toml in the core's cache_dir, which the app points at
 *    [Paths.modsCacheDir] for every start (GameActivity, [mods] cache_dir).
 * Anything read differently from the core fails safe: the core finds no matching checksum and holds the mod again. A code mod in a plain
 * folder is never allowed here: its library would load from shared storage, which Android refuses.
 */
object Mods {
    class Mod(
        val file: File,
        val id: String,           // "" for a LayeredFS mod (no mod.toml) or an unreadable manifest
        val name: String,
        val version: String,
        val description: String,
        val code: Boolean,        // it has a bin/ folder
        val androidCode: Boolean, // ... with bin/android-arm64/mod.so
        val packaged: Boolean,    // a .pkmod or .zip
        val sha: String?,         // packages: the core's checksum
        val trust: Trust,
    )

    enum class Trust { NONE, ALLOWED, CHANGED, NEW }

    private const val KNOWN = "known-code.toml"
    private val ID = Regex("^[a-z][a-z0-9_-]{1,63}$")   // mt_id_valid
    private val TOP_KEY = Regex("""^\s*([A-Za-z0-9_-]+)\s*=\s*(?:"((?:[^"\\]|\\.)*)"|'([^']*)')""")
    private val CODE_LINE = Regex("""^\s*(?:"((?:[^"\\]|\\.)*)"|([A-Za-z0-9_-]+))\s*=\s*"([0-9a-f]{64})"""")

    /** Every mod in the mods folder (made when missing, so the player has a place to put them), in name order. Reads every package whole. */
    fun list(context: Context): List<Mod> {
        Paths.modsDir.mkdirs()
        val known = known(Paths.modsCacheDir(context))
        return Paths.modsDir.listFiles().orEmpty()
            .filter { !it.name.startsWith(".") && (it.isDirectory || it.name.endsWith(".pkmod") || it.name.endsWith(".zip")) }
            .sortedBy { it.name.lowercase() }
            .map { runCatching { read(it, known) }.getOrElse { _ -> plain(it, false, null) } }
    }

    /** Known-code.toml's entries, in file order. */
    private fun known(dir: File): LinkedHashMap<String, String> {
        val out = LinkedHashMap<String, String>()
        val f = File(dir, KNOWN)
        var inCode = false
        if (f.isFile) for (line in f.readLines()) {
            val t = line.trim()
            if (t.startsWith("[")) { inCode = t == "[code]"; continue }
            if (!inCode) continue
            CODE_LINE.find(line)?.let { m -> out[m.groups[1]?.value?.let(::unescape) ?: m.groupValues[2]] = m.groupValues[3] }
        }
        return out
    }

    private fun read(f: File, known: Map<String, String>): Mod {
        if (f.isDirectory) {
            val toml = File(f, "mod.toml").takeIf { it.isFile }?.readText() ?: return plain(f, false, null)
            return manifest(f, toml, File(f, "bin").isDirectory, File(f, "bin/android-arm64/mod.so").isFile, false, null, known)
        }
        val sha = sha256(f)
        ZipFile(f).use { z ->
            val names = z.entries().asSequence().map { it.name }.toList()
            val at = names.firstOrNull { it == "mod.toml" } ?: names.firstOrNull { n -> n.count { it == '/' } == 1 && n.endsWith("/mod.toml") }
                ?: return plain(f, true, sha)
            val prefix = at.removeSuffix("mod.toml")
            val toml = z.getInputStream(z.getEntry(at)).use { String(it.readBytes(), Charsets.UTF_8) }
            return manifest(f, toml, names.any { it.startsWith(prefix + "bin/") }, (prefix + "bin/android-arm64/mod.so") in names, true, sha, known)
        }
    }

    private fun plain(f: File, packaged: Boolean, sha: String?) =
        Mod(f, "", f.name.substringBeforeLast('.').takeIf { packaged } ?: f.name, "", "", false, false, packaged, sha, Trust.NONE)

    private fun manifest(f: File, toml: String, code: Boolean, androidCode: Boolean, packaged: Boolean, sha: String?, known: Map<String, String>): Mod {
        val keys = HashMap<String, String>()
        for (line in toml.lineSequence()) {
            if (line.trimStart().startsWith("[")) break   // the top-level keys come before the first table
            TOP_KEY.find(line)?.let { m -> keys.putIfAbsent(m.groupValues[1], m.groups[2]?.value?.let(::unescape) ?: m.groupValues[3]) }
        }
        val id = keys["id"]?.takeIf { ID.matches(it) } ?: return plain(f, packaged, sha)
        val trust = when {
            !code || !packaged || sha == null -> Trust.NONE
            known[id] == sha -> Trust.ALLOWED
            known.containsKey(id) -> Trust.CHANGED
            else -> Trust.NEW
        }
        return Mod(f, id, keys["name"] ?: id, keys["version"].orEmpty(), keys["description"].orEmpty(), code, androidCode, packaged, sha, trust)
    }

    /**
     * Records the player's yes to [m]'s code, as mt_loader_trust_mod does, but only while the package is still the file the player was
     * shown (its checksum again): false when it changed or cannot be written. The game runs it from its next start.
     */
    fun allow(context: Context, m: Mod): Boolean {
        val dir = Paths.modsCacheDir(context)
        if (!m.packaged || !m.code || m.sha == null || m.id.isEmpty() || !m.file.isFile || sha256(m.file) != m.sha) return false
        val known = known(dir)
        known.remove(m.id)
        known[m.id] = m.sha
        val text = StringBuilder("# Code mods the player has allowed, by their checksum: a new or changed one is pointed out before it runs.\n[code]\n")
        known.forEach { (id, sha) -> text.append(quote(id)).append(" = ").append(quote(sha)).append('\n') }
        return runCatching {
            dir.mkdirs()
            val tmp = File(dir, "$KNOWN.tmp")
            tmp.writeText(text.toString())
            if (!tmp.renameTo(File(dir, KNOWN))) error("rename failed")
            true
        }.getOrDefault(false)
    }

    private fun sha256(f: File): String {
        val md = MessageDigest.getInstance("SHA-256")
        f.inputStream().use { i -> val b = ByteArray(1 shl 16); while (true) { val n = i.read(b); if (n < 0) break; md.update(b, 0, n) } }
        return md.digest().joinToString("") { "%02x".format(it) }
    }

    private fun quote(s: String) = "\"" + s.replace("\\", "\\\\").replace("\"", "\\\"") + "\""
    private fun unescape(s: String) = s.replace(Regex("""\\(.)""")) { when (it.groupValues[1]) { "n" -> "\n"; "t" -> "\t"; else -> it.groupValues[1] } }
}
