// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PhotoDetailsTest {
    @Test
    fun keepsEveryLetterThroughAscii() {
        val json = """{"who":[[7,"Flamb\u00e9e"],[8,"\u5c71\u306e\u53cb"]],"area":[3,"North \"Hill\""],"player":"Ana \ud83d\ude00","weather":3,"at":[1,2,3]}"""
        val ascii = PhotoDetails.ascii(json)
        assertTrue(ascii.all { it in ' '..'~' })
        val d = PhotoDetails.parse(ascii)!!
        assertEquals(listOf(PhotoDetails.Named(7, "Flamb\u00e9e"), PhotoDetails.Named(8, "\u5c71\u306e\u53cb")), d.who)
        assertEquals("North \"Hill\"", d.place?.name)
        assertEquals("Ana \ud83d\ude00", d.player)
        assertEquals(listOf(1, 2, 3), d.at)
        assertNull(d.day)
    }

    @Test
    fun badTextIsNoDetails() {
        assertNull(PhotoDetails.parse(""))
        assertNull(PhotoDetails.parse("Taken on holiday"))
        assertNull(PhotoDetails.parse("""{"who":[3,[],["x"],[0,"y"]],"area":"z","at":[1]}"""))
    }

    private fun d(vararg who: Pair<Int, String>, area: String = "Shore", weather: Int = 1, town: String? = null) =
        PhotoDetails(who.map { PhotoDetails.Named(it.first, it.second) }, PhotoDetails.Named(if (area == "Shore") 1 else 2, area), town, weather = weather)
    private val photos = mapOf(
        5L to d(1 to "Flamb\u00e9e", 2 to "Mr. Bo"),
        4L to d(1 to "Flamme", area = "Hills", weather = 3),   // the same creature, the game in another language
        3L to d(9 to "Mr. Bo", area = "Hills", town = "Home"),   // another number, the same name
    )
    private val search = PhotoSearch(listOf(5, 4, 3, 2), photos) { id, _ -> if (id == 2L) listOf("December 24") else emptyList() }

    @Test
    fun wordsMatchWithoutCaseAccentsAndMarks() {
        assertEquals(listOf(5L, 4L), search.find(PhotoFilter("FLAMBEE")))
        assertEquals(listOf(4L), search.find(PhotoFilter("flamme")))
        assertEquals(listOf(5L, 3L), search.find(PhotoFilter("mr bo")))
        assertEquals(listOf(4L), search.find(PhotoFilter(" hills  flamb ")))
        assertEquals(listOf(2L), search.find(PhotoFilter("dec 24")))
        assertEquals(listOf(5L, 4L, 3L, 2L), search.find(PhotoFilter("  ")))
        assertEquals(PhotoSearch.plain("\u30d4\u30ab"), PhotoSearch.plain("\u3074\u304b"))
        assertEquals(emptyList<Long>(), search.find(PhotoFilter("nobody")))
    }

    @Test
    fun choicesNarrowEachOther() {
        assertEquals(listOf("Flamb\u00e9e" to 2, "Mr. Bo" to 2), search.creatures(PhotoFilter()))
        assertEquals(listOf("Flamb\u00e9e" to 1), search.creatures(PhotoFilter(who = "Mr. Bo", weather = 3)))
        assertEquals(listOf(5L), search.find(PhotoFilter(who = "Mr. Bo", where = "Shore")))
        assertEquals(listOf(4L), search.find(PhotoFilter(who = "Flamme")))   // a choice made before the name changed
    }
}
