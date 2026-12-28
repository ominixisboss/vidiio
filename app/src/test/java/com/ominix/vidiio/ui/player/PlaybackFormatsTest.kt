package com.ominix.vidiio.ui.player

import com.ominix.vidiio.data.model.StreamSource
import com.ominix.vidiio.data.repository.SourceHealth
import com.ominix.vidiio.data.repository.SourceStatus
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class PlaybackFormatsTest {

    private fun source(url: String, isM3u8: Boolean = false, headers: Map<String, String>? = null) =
        StreamSource(
            serverName = "Test",
            url = url,
            isM3u8 = isM3u8,
            headers = headers,
        )

    @Test
    fun `probe result beats url and flag`() {
        val mp4 = source("https://cdn.example.com/movie.mp4")
        assertEquals(StreamKind.HLS, detectStreamKind(mp4, SourceHealth(SourceStatus.WORKING, isHls = true)))
        assertEquals(StreamKind.DASH, detectStreamKind(mp4, SourceHealth(SourceStatus.WORKING, isDash = true)))
        val m3u8 = source("https://cdn.example.com/live.m3u8", isM3u8 = true)
        // Probe saw an MP4 where the URL said playlist.
        assertEquals(StreamKind.PROGRESSIVE, detectStreamKind(m3u8, SourceHealth(SourceStatus.WORKING)))
    }

    @Test
    fun `url hints are used when there was no probe`() {
        assertEquals(StreamKind.HLS, detectStreamKind(source("https://x.example/live.m3u8?token=1"), null))
        assertEquals(StreamKind.HLS, detectStreamKind(source("https://x.example/stream?type=m3u8"), null))
        assertEquals(StreamKind.HLS, detectStreamKind(source("https://x.example/play", isM3u8 = true), null))
        assertEquals(StreamKind.DASH, detectStreamKind(source("https://x.example/manifest.mpd"), null))
        assertEquals(StreamKind.PROGRESSIVE, detectStreamKind(source("https://x.example/video.mp4"), null))
        assertEquals(StreamKind.PROGRESSIVE, detectStreamKind(source("https://x.example/download/abc123"), null))
    }

    @Test
    fun `initial mode follows the stream kind`() {
        assertEquals(PlaybackMode.HLS, initialPlaybackMode(source("https://x.example/a.m3u8"), null))
        assertEquals(PlaybackMode.DASH, initialPlaybackMode(source("https://x.example/a.mpd"), null))
        assertEquals(PlaybackMode.AUTO, initialPlaybackMode(source("https://x.example/a.mkv"), null))
        assertEquals(PlaybackMode.HLS, initialPlaybackMode(source("https://x.example/file", isM3u8 = false), SourceHealth(SourceStatus.WORKING, isHls = true)))
    }

    @Test
    fun `fallback order covers mislabelled links and ffmpeg only containers`() {
        assertEquals(
            listOf(PlaybackMode.AUTO, PlaybackMode.FFMPEG, PlaybackMode.HLS, PlaybackMode.DASH),
            playbackModesToTry(source("https://x.example/video.avi"), null),
        )
        assertEquals(
            listOf(PlaybackMode.HLS, PlaybackMode.FFMPEG),
            playbackModesToTry(source("https://x.example/live.m3u8"), null),
        )
        assertEquals(
            listOf(PlaybackMode.DASH, PlaybackMode.FFMPEG),
            playbackModesToTry(source("https://x.example/manifest.mpd"), null),
        )
        // A probe that saw HLS puts HLS first even when the URL looks like a file.
        assertEquals(
            listOf(PlaybackMode.HLS, PlaybackMode.FFMPEG),
            playbackModesToTry(source("https://x.example/play"), SourceHealth(SourceStatus.WORKING, isHls = true)),
        )
    }

    @Test
    fun `request headers merge ignoring case and drop line breaks`() {
        val headers = buildRequestHeaders(
            mapOf(
                "user-agent" to "CustomAgent/1.0",
                "Referer" to "https://site.example/",
                "X-Bad" to "value\r\nInjected: yes",
            )
        )
        assertEquals("CustomAgent/1.0", headers["user-agent"])
        assertEquals(1, headers.keys.count { it.equals("user-agent", ignoreCase = true) })
        assertFalse(headers.containsKey("User-Agent"))
        assertEquals("https://site.example/", headers["Referer"])
        assertEquals("valueInjected: yes", headers["X-Bad"])
        assertEquals("*/*", headers["Accept"])
    }

    @Test
    fun `request headers use a browser user agent by default`() {
        val headers = buildRequestHeaders(null)
        assertEquals(DEFAULT_PLAYER_USER_AGENT, headers["User-Agent"])
        assertTrue(headers["User-Agent"]!!.contains("Chrome/"))
        val kept = buildRequestHeaders(mapOf("Origin" to "https://site.example"))
        assertEquals(DEFAULT_PLAYER_USER_AGENT, kept["User-Agent"])
        assertEquals("https://site.example", kept["Origin"])
    }
}
