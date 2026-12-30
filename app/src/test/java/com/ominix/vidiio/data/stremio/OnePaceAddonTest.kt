package com.ominix.vidiio.data.stremio

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class OnePaceAddonTest {

    private val sourceOne = "https://fedew04.github.io/OnePaceStremio/manifest.json"
    private val sourceTwo = "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json"

    @Test
    fun `both canonical One Pace manifest URLs are kept in the add-on list`() {
        val urls = ensureOnePaceManifestUrls(listOf("https://example.com/manifest.json"))
        assertEquals(listOf("https://example.com/manifest.json", sourceOne, sourceTwo), urls)
        assertTrue(AddonManager.BUILTIN_ADDON_URLS.containsAll(listOf(sourceOne, sourceTwo)))
    }

    @Test
    fun `stale One Pace URLs are replaced and extra copies are dropped`() {
        val stale = listOf(
            "https://example.com/manifest.json",
            "https://old.example/OnePaceStremio/manifest.json",
            "https://onepace.e6ip.com/OLD/manifest.json",
            sourceTwo,
        )
        assertEquals(
            listOf("https://example.com/manifest.json", sourceOne, sourceTwo),
            ensureOnePaceManifestUrls(stale),
        )
    }

    @Test
    fun `ensureOnePaceManifestUrls is stable once both URLs are there`() {
        val once = ensureOnePaceManifestUrls(listOf("https://example.com/manifest.json"))
        assertEquals(once, ensureOnePaceManifestUrls(once))
        assertTrue(isOnePaceAddonUrl(sourceOne))
        assertTrue(isOnePaceAddonUrl(sourceTwo))
        assertFalse(isOnePaceAddonUrl("https://example.com/manifest.json"))
    }

    @Test
    fun `One Pace meta ids and fallback manifests`() {
        assertTrue(isOnePaceMetaId("pp_onepace"))
        assertTrue(isOnePaceMetaId("pp_onepacee"))
        assertTrue(isOnePaceMetaId("pp_KUMA_SHAVED"))
        assertFalse(isOnePaceMetaId("tt1234567"))

        val one = onePaceFallbackManifest(sourceOne)
        assertEquals("One Pace Source One (Official)", one.name)
        assertEquals("One Piece without the filler, cut to follow the manga.", one.description)
        assertEquals(listOf("seriesCatalog"), one.catalogs?.map { it.id })
        assertTrue(one.resources.orEmpty().any { it == "stream" })
        assertTrue(one.resources.orEmpty().any { it is Map<*, *> && it["name"] == "meta" })

        val two = onePaceFallbackManifest(sourceTwo)
        assertEquals("One Pace Source Two (Fan Made)", two.name)
        assertEquals(listOf("anime"), two.catalogs?.map { it.type })
        assertTrue(two.resources.orEmpty().any { it == "stream" })
        assertTrue(two.resources.orEmpty().any { it == "subtitles" })
    }
}
