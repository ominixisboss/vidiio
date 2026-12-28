package com.ominix.vidiio.data.repository

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SourceVerifierTest {

    private fun judge(code: Int, type: String?, body: String = "", hls: Boolean = false) =
        SourceVerifier.judgeResponse(code, type, body, hls).status

    private fun judgeBytes(code: Int, type: String?, bytes: ByteArray) =
        SourceVerifier.judgePrefix(code, type, bytes, "", looksLikeHls = false, looksLikeDash = false)

    private fun bytes(vararg values: Int) = ByteArray(values.size) { values[it].toByte() }

    private fun mp4Header(): ByteArray = bytes(0, 0, 0, 0x18) + "ftypisom".toByteArray() + ByteArray(16)

    @Test
    fun `a video response is working`() {
        assertEquals(SourceStatus.WORKING, judge(200, "video/mp4", "\u0000\u0000\u0000"))
        assertEquals(SourceStatus.WORKING, judge(206, "video/x-matroska"))
        assertEquals(SourceStatus.WORKING, judge(200, "application/octet-stream"))
        assertEquals(SourceStatus.WORKING, judge(200, null))
    }

    @Test
    fun `an html page behind a video url is dead`() {
        assertEquals(SourceStatus.DEAD, judge(200, "text/html; charset=utf-8", "<!DOCTYPE html>"))
        assertEquals(SourceStatus.DEAD, judge(200, "application/octet-stream", "<html><body>Blocked"))
        assertEquals(SourceStatus.DEAD, judge(200, "application/json", "{\"error\":\"gone\"}"))
    }

    @Test
    fun `error statuses are dead`() {
        for (code in listOf(401, 403, 404, 410, 500, 503)) {
            assertEquals("HTTP $code", SourceStatus.DEAD, judge(code, "video/mp4"))
        }
    }

    @Test
    fun `being rate limited says nothing about the link`() {
        assertEquals(SourceStatus.UNKNOWN, judge(429, null))
        assertEquals(SourceStatus.UNKNOWN, judge(408, null))
    }

    @Test
    fun `an hls playlist must really be a playlist`() {
        assertEquals(SourceStatus.WORKING, judge(200, "application/vnd.apple.mpegurl", "#EXTM3U\n#EXT-X-VERSION:3", hls = true))
        // Byte-order mark and leading whitespace are tolerated.
        assertEquals(SourceStatus.WORKING, judge(200, "text/plain", "﻿\n#EXTM3U\n", hls = true))
        // The url says m3u8 but the server answered with an error page.
        assertEquals(SourceStatus.DEAD, judge(200, "text/html", "<html>nope</html>", hls = true))
        assertEquals(SourceStatus.DEAD, judge(200, "application/x-mpegurl", "not a playlist"))
    }

    @Test
    fun `a playlist body is hls whatever the url or content type says`() {
        val health = judgeBytes(200, "text/plain", "\n#EXTM3U\n#EXT-X-TARGETDURATION:6\n".toByteArray())
        assertEquals(SourceStatus.WORKING, health.status)
        assertTrue(health.isHls)
        // UTF-8 BOM before the header still counts.
        val bom = bytes(0xEF, 0xBB, 0xBF) + "#EXTM3U\n".toByteArray()
        assertTrue(judgeBytes(200, "application/octet-stream", bom).isHls)
    }

    @Test
    fun `a dash manifest is working and flagged`() {
        val body = "<?xml version=\"1.0\"?><MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\">"
        val byType = judgeBytes(200, "application/dash+xml", body.toByteArray())
        assertEquals(SourceStatus.WORKING, byType.status)
        assertTrue(byType.isDash)
        val byBody = judgeBytes(200, "text/plain", body.toByteArray())
        assertEquals(SourceStatus.WORKING, byBody.status)
        assertTrue(byBody.isDash)
        // A .mpd URL that answers with a page is not a manifest.
        assertEquals(SourceStatus.DEAD, SourceVerifier.judgePrefix(200, "text/html", "<html></html>".toByteArray(), "", looksLikeHls = false, looksLikeDash = true).status)
    }

    @Test
    fun `media is recognised by its first bytes not its content type`() {
        val mp4 = mp4Header()
        assertEquals(SourceStatus.WORKING, judgeBytes(200, "text/html", mp4).status)
        // Matroska / WebM (EBML header).
        assertEquals(SourceStatus.WORKING, judgeBytes(200, "application/octet-stream", bytes(0x1A, 0x45, 0xDF, 0xA3, 0x9F, 0x42)).status)
        // AVI.
        assertEquals(SourceStatus.WORKING, judgeBytes(200, "text/plain", "RIFF\u0000\u0000\u0000\u0000AVI LIST".toByteArray()).status)
        // FLV.
        assertEquals(SourceStatus.WORKING, judgeBytes(200, null, "FLV\u0001\u0005\u0000\u0000".toByteArray()).status)
        // MPEG-TS: sync byte every 188 bytes.
        val ts = ByteArray(377)
        ts[0] = 0x47; ts[188] = 0x47; ts[376] = 0x47
        assertEquals(SourceStatus.WORKING, judgeBytes(200, "text/plain", ts).status)
        // MPEG program stream.
        assertEquals(SourceStatus.WORKING, judgeBytes(200, null, bytes(0, 0, 1, 0xBA, 0x44, 0)).status)
        // Ogg.
        assertEquals(SourceStatus.WORKING, judgeBytes(200, null, "OggS\u0000\u0002".toByteArray()).status)
        // ASF / WMV.
        assertEquals(SourceStatus.WORKING, judgeBytes(200, null, bytes(0x30, 0x26, 0xB2, 0x75, 0x8E, 0x66, 0xCF, 0x11)).status)
        // MP3 with ID3 tag.
        assertEquals(SourceStatus.WORKING, judgeBytes(200, null, "ID3\u0004\u0000".toByteArray()).status)
    }

    @Test
    fun `archives pictures and documents are dead even when served as video`() {
        val zips = listOf(bytes(0x50, 0x4B, 3, 4, 20, 0), bytes(0x50, 0x4B, 5, 6), bytes(0x50, 0x4B, 7, 8))
        for (zip in zips) {
            val health = judgeBytes(200, "video/mp4", zip)
            assertEquals(SourceStatus.DEAD, health.status)
            assertEquals("Not a video", health.note)
        }
        assertEquals("Not a video", judgeBytes(200, "video/mp4", "Rar!\u001A\u0007\u0000".toByteArray()).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", bytes(0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C)).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", bytes(0x1F, 0x8B, 0x08, 0x00)).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", "%PDF-1.7".toByteArray()).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", bytes(0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A)).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", bytes(0xFF, 0xD8, 0xFF, 0xE0)).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", "GIF89a".toByteArray()).note)
        assertEquals("Not a video", judgeBytes(200, "video/mp4", "RIFF\u0000\u0000\u0000\u0000WEBPVP8 ".toByteArray()).note)
    }

    @Test
    fun `a real video behind an m3u8 url is not called a bad playlist`() {
        val health = judgeBytes(200, "application/vnd.apple.mpegurl", mp4Header())
        assertEquals(SourceStatus.WORKING, health.status)
        assertFalse(health.isHls)
        // Raw probe-level check with the URL hint set.
        val probed = SourceVerifier.judgePrefix(200, null, mp4Header(), "", looksLikeHls = true, looksLikeDash = false)
        assertEquals(SourceStatus.WORKING, probed.status)
    }

    @Test
    fun `working direct links carry no note but dead ones explain themselves`() {
        assertEquals("HTTP 404", SourceVerifier.judgeResponse(404, null, "", false).note)
        assertEquals("Not a video", SourceVerifier.judgeResponse(200, "text/html", "", false).note)
    }

    @Test
    fun `only slow busy or empty unknowns are worth a second probe`() {
        assertTrue(SourceVerifier.shouldRetry(SourceHealth(SourceStatus.UNKNOWN, note = "Slow")))
        assertTrue(SourceVerifier.shouldRetry(SourceHealth(SourceStatus.UNKNOWN, note = "Busy")))
        assertFalse(SourceVerifier.shouldRetry(SourceHealth(SourceStatus.UNKNOWN, note = "Web player")))
        assertFalse(SourceVerifier.shouldRetry(SourceHealth(SourceStatus.DEAD, note = "Unreachable")))
        assertFalse(SourceVerifier.shouldRetry(SourceHealth(SourceStatus.WORKING)))
    }

    @Test
    fun `torrents are judged by seeders`() {
        assertEquals(SourceStatus.WORKING, SourceVerifier.judgeTorrent(12).status)
        assertEquals("12 seeders", SourceVerifier.judgeTorrent(12).note)
        assertEquals(SourceStatus.DEAD, SourceVerifier.judgeTorrent(0).status)
        assertEquals(SourceStatus.UNKNOWN, SourceVerifier.judgeTorrent(null).status)
    }

    @Test
    fun `torrent and embed detection`() {
        assertTrue(SourceVerifier.isTorrent("magnet:?xt=urn:btih:abc"))
        assertTrue(SourceVerifier.isTorrent("https://example.com/file.torrent?x=1"))
        assertFalse(SourceVerifier.isTorrent("https://example.com/video.mp4"))
        assertTrue(SourceVerifier.isEmbed("https://vidsrc.me/embed/movie/tt123"))
        assertTrue(SourceVerifier.isEmbed("https://player.EMBED.example/movie"))
        assertTrue(SourceVerifier.isEmbed("https://VIDSRC.to/movie/tt123"))
        assertFalse(SourceVerifier.isEmbed("https://cdn.example.com/video.mp4"))
    }
}
