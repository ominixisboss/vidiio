package com.ominix.vidiio.ui.player

import com.ominix.vidiio.data.model.StreamSource
import com.ominix.vidiio.data.repository.SourceHealth
import com.ominix.vidiio.data.repository.SourceStatus

/**
 * Pure playback-format helpers, kept free of Android and Media3 types so the rules can be
 * unit tested on the JVM.
 */

/** How one try of a source is opened in ExoPlayer. */
enum class PlaybackMode {
    /** Media3's default extractors and source type (progressive, or inferred from the URL). */
    AUTO,

    /** Opened as an HLS playlist whatever the URL or probe said. */
    HLS,

    /** Opened as a DASH manifest whatever the URL or probe said. */
    DASH,

    /** Opened through NextLib's FFmpeg container extractor (AVI, ASF/WMV, FLV, odd MPEG-PS...). */
    FFMPEG,
}

/** What a link's probe result and URL say it is. */
enum class StreamKind { HLS, DASH, PROGRESSIVE }

const val DEFAULT_PLAYER_USER_AGENT =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 " +
        "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

/**
 * Request headers for one source: a browser User-Agent and Accept, then the source's own
 * headers. Names are merged ignoring case, so a scraper's "user-agent" replaces the default
 * one instead of sending the header twice. Line breaks are dropped (they would split the
 * header block).
 */
fun buildRequestHeaders(sourceHeaders: Map<String, String>?): Map<String, String> {
    val merged = LinkedHashMap<String, String>()
    fun putHeader(name: String, value: String) {
        val cleanName = name.trim()
        if (cleanName.isEmpty() || value.isEmpty()) return
        val existing = merged.keys.firstOrNull { it.equals(cleanName, ignoreCase = true) }
        if (existing != null) merged.remove(existing)
        merged[cleanName] = value.replace("\r", "").replace("\n", "")
    }
    putHeader("User-Agent", DEFAULT_PLAYER_USER_AGENT)
    putHeader("Accept", "*/*")
    sourceHeaders.orEmpty().forEach { (name, value) -> putHeader(name, value) }
    return merged
}

/**
 * HLS, DASH or progressive: the verified probe result first (it saw the bytes), then the
 * source flag, then the URL. A `.m3u8` anywhere in the URL counts, so tokenised and
 * extension-less HLS links from IPTV panels and add-ons are opened as HLS.
 */
fun detectStreamKind(source: StreamSource, health: SourceHealth?): StreamKind {
    if (health?.isDash == true) return StreamKind.DASH
    if (health?.isHls == true) return StreamKind.HLS
    // A finished direct-link probe that saw neither was looking at the bytes, so the URL
    // suffix (or the scraper's flag) is wrong or irrelevant (a real video behind .m3u8).
    if (health?.status == SourceStatus.WORKING) return StreamKind.PROGRESSIVE
    val url = source.url
    val path = url.substringBefore('?').substringBefore('#')
    if (path.endsWith(".mpd", ignoreCase = true)) return StreamKind.DASH
    if (source.isM3u8 || url.contains("m3u8", ignoreCase = true)) return StreamKind.HLS
    return StreamKind.PROGRESSIVE
}

/** The opening mode for a source. */
fun initialPlaybackMode(source: StreamSource, health: SourceHealth?): PlaybackMode =
    when (detectStreamKind(source, health)) {
        StreamKind.HLS -> PlaybackMode.HLS
        StreamKind.DASH -> PlaybackMode.DASH
        StreamKind.PROGRESSIVE -> PlaybackMode.AUTO
    }

/**
 * Every way to open a link, in order, when the first try fails with a container or manifest
 * parse error. The first entry is what [initialPlaybackMode] picks. Afterwards the same link
 * is tried the other ways before it is dropped as dead:
 *  - an HLS or DASH link whose manifest did not parse is retried through FFmpeg extraction
 *    (it may really be a progressive file with a playlist URL);
 *  - a progressive link is first retried with FFmpeg extraction (containers Media3 cannot
 *    open: AVI, ASF/WMV, FLV variants, broken MPEG-PS), then as HLS, then as DASH (an
 *    extension-less HLS/DASH stream that looked like a plain file).
 */
fun playbackModesToTry(source: StreamSource, health: SourceHealth?): List<PlaybackMode> =
    when (detectStreamKind(source, health)) {
        StreamKind.HLS -> listOf(PlaybackMode.HLS, PlaybackMode.FFMPEG)
        StreamKind.DASH -> listOf(PlaybackMode.DASH, PlaybackMode.FFMPEG)
        StreamKind.PROGRESSIVE -> listOf(
            PlaybackMode.AUTO,
            PlaybackMode.FFMPEG,
            PlaybackMode.HLS,
            PlaybackMode.DASH,
        )
    }
