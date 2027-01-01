// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp

import org.json.JSONArray
import org.json.JSONObject
import java.text.Normalizer
import java.util.Locale

/** What the game knew when a photo was taken (the runtime's pkp_photo_details.h, one JSON object). Null: the game could not tell. */
data class PhotoDetails(
    val who: List<Named> = emptyList(), val area: Named? = null, val town: String? = null, val level: Int? = null,
    val day: Int? = null, val weather: Int? = null,
    val player: String? = null, val played: Long? = null, val coins: Long? = null, val at: List<Int> = emptyList(),
) {
    /** A creature or an area: the game's number for it, and its name in the language the game ran in. */
    data class Named(val number: Int, val name: String)

    /** The area under the player's own name for it, else the game's. */
    val place: Named? get() = area?.let { if (town.isNullOrBlank()) it else it.copy(name = town) }

    companion object {
        /** Null for text that is no such object or says nothing; a part that is not as expected is left out. */
        fun parse(json: String): PhotoDetails? {
            val o = runCatching { JSONObject(json) }.getOrNull() ?: return null
            fun named(a: JSONArray?) = a?.takeIf { it.optInt(0) > 0 && it.optString(1).isNotBlank() }?.let { Named(it.getInt(0), it.getString(1)) }
            fun text(key: String) = o.optString(key).takeIf { it.isNotBlank() }
            fun number(key: String) = o.optLong(key, -1).takeIf { it >= 0 }
            return PhotoDetails(
                o.optJSONArray("who")?.let { a -> (0 until a.length()).mapNotNull { named(a.optJSONArray(it)) } }.orEmpty(),
                named(o.optJSONArray("area")), text("town"), number("level")?.toInt(),
                number("day")?.toInt(), number("weather")?.toInt(),
                text("player"), number("played"), number("coins"),
                o.optJSONArray("at")?.takeIf { it.length() == 3 }?.let { a -> List(3) { a.optInt(it) } }.orEmpty(),
            ).takeIf { it != PhotoDetails() }
        }

        /** [json] in ASCII alone, which is all Android writes into a picture's tags. */
        fun ascii(json: String): String = buildString { for (c in json) if (c in ' '..'~') append(c) else append("\\u%04x".format(c.code)) }
    }
}

/** What the player looks for among the photos: words, and a creature, an area and a weather. */
data class PhotoFilter(val words: String = "", val who: String? = null, val where: String? = null, val weather: Int? = null) {
    val empty get() = words.isBlank() && who == null && where == null && weather == null
}

/**
 * Finds photos ([ids], newest first) by their details. A creature or an area goes by the name in the newest photo with its number, so one
 * photographed in two languages is still one entry; two numbers with the same name are one as well. [more]: other words that find a photo.
 */
class PhotoSearch(private val ids: List<Long>, private val details: Map<Long, PhotoDetails>, private val more: (Long, PhotoDetails?) -> List<String>) {
    private fun names(of: (PhotoDetails) -> List<PhotoDetails.Named>): Map<Int, String> =
        buildMap { for (id in ids) details[id]?.let(of)?.forEach { putIfAbsent(it.number, it.name) } }
    private val creatures = names { it.who }
    private val areas = names { listOfNotNull(it.place) }

    fun who(id: Long): List<String> = details[id]?.who.orEmpty().mapNotNull { creatures[it.number] }.distinct()
    fun where(id: Long): String? = details[id]?.place?.let { areas[it.number] }

    private val text: Map<Long, String> by lazy {
        ids.associateWith { id ->
            val d = details[id]
            (who(id) + d?.who.orEmpty().map { it.name } + listOfNotNull(where(id), d?.area?.name, d?.town, d?.player) + more(id, d)).joinToString("\n", transform = ::plain)
        }
    }

    fun find(f: PhotoFilter): List<Long> {
        if (f.empty) return ids
        val words = f.words.split(' ', '\u3000').map(::plain).filter { it.isNotEmpty() }
        return ids.filter { id ->
            (f.who == null || f.who in who(id) || details[id]?.who.orEmpty().any { it.name == f.who }) &&
                (f.where == null || f.where == where(id) || f.where == details[id]?.place?.name) && (f.weather == null || details[id]?.weather == f.weather) &&
                text.getValue(id).let { t -> words.all { it in t } }
        }
    }

    /** What the photos that fit the rest of [f] show, the most frequent first, with how many photos each has. */
    fun creatures(f: PhotoFilter) = count(find(f.copy(who = null)).flatMap(::who))
    fun areas(f: PhotoFilter) = count(find(f.copy(where = null)).mapNotNull(::where))
    fun weathers(f: PhotoFilter) = count(find(f.copy(weather = null)).mapNotNull { details[it]?.weather })
    private fun <T : Comparable<T>> count(all: List<T>): List<Pair<T, Int>> =
        all.groupingBy { it }.eachCount().toList().sortedWith(compareByDescending<Pair<T, Int>> { it.second }.thenBy { it.first })

    companion object {
        private val marks = Regex("[\\p{Mn}\\p{P}]+")
        private val hiragana = Regex("[\\u3041-\\u3096]")
        /** Without case, accents and punctuation; hiragana as katakana. */
        fun plain(s: String): String = Normalizer.normalize(s, Normalizer.Form.NFKD).replace(marks, "").lowercase(Locale.ROOT)
            .replace(hiragana) { (it.value[0] + 0x60).toString() }
    }
}
