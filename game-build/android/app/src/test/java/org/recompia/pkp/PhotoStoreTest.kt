// SPDX-License-Identifier: GPL-3.0-or-later
package org.recompia.pkp

import org.junit.Assert.assertEquals
import org.junit.Test
import java.time.LocalDate
import java.time.ZoneId

class PhotoStoreTest {
    private val zone = ZoneId.of("Europe/Madrid")
    private val lateEvening = 1_798_239_599_007L   // 2026-12-25 23:59:59.007 in Madrid
    private val justAfter = lateEvening + 1_000

    @Test
    fun nameIsTheLocalTime() = assertEquals("Recompia_20261225_235959_007.jpg", PhotoStore.fileName(lateEvening, zone))

    @Test
    fun daysAreLocalAndNewestFirst() {
        val days = PhotoStore.byDay(listOf(lateEvening - 5, justAfter, lateEvening), zone) { it }
        assertEquals(listOf(LocalDate.of(2026, 12, 26) to listOf(justAfter), LocalDate.of(2026, 12, 25) to listOf(lateEvening, lateEvening - 5)), days)
    }
}
