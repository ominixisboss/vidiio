package com.ominix.vidiio.data.repository

import android.os.SystemClock
import com.ominix.vidiio.data.model.StreamSource
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withPermit
import okhttp3.Call
import okhttp3.Callback
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import java.io.IOException
import java.net.SocketTimeoutException
import java.util.concurrent.TimeUnit
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

/** Where a source stands once we have looked at it. Order is the order they sort in. */
enum class SourceStatus {
    /** Confirmed to answer with media. */
    WORKING,

    /** A probe is still running. */
    CHECKING,

    /** Cannot be checked from here (web embeds, torrents with no seeder count, slow hosts). */
    UNKNOWN,

    /** Probed and failed: dead link, not media, refused, or timed out. */
    DEAD,
}

data class SourceHealth(
    val status: SourceStatus,
    /** Time to first byte for a direct link, when known. */
    val latencyMs: Long? = null,
    /** Short human reason, shown next to the badge ("404", "Not a video", "12 seeders"). */
    val note: String? = null,
    /** The bytes or Content-Type say this link is an HLS playlist. */
    val isHls: Boolean = false,
    /** The bytes or Content-Type say this link is a DASH manifest. */
    val isDash: Boolean = false,
) {
    companion object {
        val Checking = SourceHealth(SourceStatus.CHECKING)
    }
}

/**
 * Finds out which of the scraped sources are actually worth offering.
 *
 * Scrapers return whatever a page or addon *claimed*: plenty of those links are dead, geo
 * blocked, or an HTML error page behind a video-looking URL, and the old list showed them all
 * in seeder order. A source is judged by what it can tell us cheaply:
 *  - direct links: ask for the first couple of KB and check what comes back is media. The
 *    first bytes are sniffed (MP4/MOV, Matroska/WebM, AVI, FLV, MPEG-TS, MPEG-PS, Ogg, ASF/WMV,
 *    MP3) so a file plays by its content, not by its URL suffix or Content-Type, and archives
 *    (ZIP, RAR, 7z, gzip), images, PDFs and HTML/JSON/XML pages are marked dead even when the
 *    server calls them "application/octet-stream";
 *  - HLS playlists are recognised by their `#EXTM3U` header even when the URL has no `.m3u8`
 *    and the host serves them as `text/plain`; DASH manifests by `<MPD` / `dash+xml`;
 *  - torrents: no network probe is possible without joining the swarm, so the seeder count
 *    the scraper reported decides (zero seeders = dead, unknown = unverified);
 *  - web embeds: they only load inside a WebView, so they are left unverified.
 */
class SourceVerifier(client: OkHttpClient) {

    private val probeClient: OkHttpClient = client.newBuilder()
        .connectTimeout(5, TimeUnit.SECONDS)
        .readTimeout(6, TimeUnit.SECONDS)
        .callTimeout(8, TimeUnit.SECONDS)
        .followRedirects(true)
        .followSslRedirects(true)
        .build()

    // A page can return dozens of sources; don't open dozens of sockets at once.
    private val gate = Semaphore(MAX_CONCURRENT_PROBES)

    suspend fun check(source: StreamSource): SourceHealth {
        val url = source.url
        return when {
            isTorrent(url) -> judgeTorrent(source.seeders)
            isEmbed(url) -> SourceHealth(SourceStatus.UNKNOWN, note = "Web player")
            !url.startsWith("http", ignoreCase = true) -> SourceHealth(SourceStatus.UNKNOWN)
            else -> gate.withPermit {
                var health = probe(source)
                if (shouldRetry(health)) {
                    // A slow first byte on a cold connection is not a verdict: a host that took
                    // seconds once often answers at once the second time (same rule as Switch).
                    delay(RETRY_DELAY_MS)
                    health = probe(source)
                }
                health
            }
        }
    }

    private suspend fun probe(source: StreamSource): SourceHealth {
        val started = SystemClock.elapsedRealtime()
        return try {
            var response = request(source, withRange = true)
            // Some hosts refuse a Range request on a perfectly good file with 400/416/501.
            // Ask again without the header before calling the link dead.
            if (response.code == 416 || response.code == 400 || response.code == 501) {
                response.close()
                response = request(source, withRange = false)
            }
            response.use { r ->
                val latency = SystemClock.elapsedRealtime() - started
                val prefix = readPrefix(r)
                val health = judgePrefix(
                    code = r.code,
                    contentType = r.header("Content-Type"),
                    prefix = prefix,
                    bodyText = String(prefix, Charsets.UTF_8),
                    looksLikeHls = source.isM3u8 || source.url.contains(".m3u8", ignoreCase = true),
                    looksLikeDash = source.url.contains(".mpd", ignoreCase = true),
                )
                if (health.status == SourceStatus.WORKING) health.copy(latencyMs = latency) else health
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: SocketTimeoutException) {
            SourceHealth(SourceStatus.UNKNOWN, note = "Slow")
        } catch (e: IOException) {
            SourceHealth(SourceStatus.DEAD, note = "Unreachable")
        } catch (e: Exception) {
            SourceHealth(SourceStatus.UNKNOWN)
        }
    }

    private suspend fun request(source: StreamSource, withRange: Boolean): Response {
        val builder = Request.Builder()
            .url(source.url)
            .header("Accept", "*/*")
            .apply { if (withRange) header("Range", "bytes=0-$PROBE_BYTES") }
            .apply { source.headers?.forEach { (name, value) -> header(name, value) } }
        return probeClient.newCall(builder.build()).await()
    }

    private fun readPrefix(response: Response): ByteArray = runCatching {
        val body = response.body ?: return@runCatching ByteArray(0)
        val source = body.source()
        source.request(PROBE_BYTES.toLong())
        val size = minOf(source.buffer.size, PROBE_BYTES.toLong()).toInt()
        if (size <= 0) ByteArray(0) else source.buffer.peek().readByteArray(size.toLong())
    }.getOrDefault(ByteArray(0))

    private suspend fun Call.await(): Response = suspendCancellableCoroutine { continuation ->
        enqueue(object : Callback {
            override fun onResponse(call: Call, response: Response) = continuation.resume(response)
            override fun onFailure(call: Call, e: IOException) {
                if (continuation.isCancelled) return
                continuation.resumeWithException(e)
            }
        })
        continuation.invokeOnCancellation { runCatching { cancel() } }
    }

    companion object {
        private const val MAX_CONCURRENT_PROBES = 6
        private const val PROBE_BYTES = 2047
        private const val RETRY_DELAY_MS = 600L

        fun isTorrent(url: String): Boolean =
            url.startsWith("magnet:", ignoreCase = true) ||
                url.substringBefore('?').endsWith(".torrent", ignoreCase = true)

        /** Same test the player uses to decide a source belongs in a WebView. */
        fun isEmbed(url: String): Boolean =
            url.contains("embed", ignoreCase = true) || url.contains("vidsrc", ignoreCase = true)

        fun judgeTorrent(seeders: Int?): SourceHealth = when {
            seeders == null -> SourceHealth(SourceStatus.UNKNOWN, note = "Torrent")
            seeders <= 0 -> SourceHealth(SourceStatus.DEAD, note = "No seeders")
            else -> SourceHealth(SourceStatus.WORKING, note = "$seeders seeders")
        }

        /** Worth one more try: a slow host or a rate-limited one says nothing final. */
        internal fun shouldRetry(health: SourceHealth): Boolean {
            if (health.status != SourceStatus.UNKNOWN) return false
            return health.note == "Slow" || health.note == "Busy" || health.note.isNullOrEmpty()
        }

        /**
         * Pure decision on what a probe saw as text. Kept free of OkHttp types so it can be
         * unit tested with plain values. The first bytes are treated as the file's content.
         */
        fun judgeResponse(
            code: Int,
            contentType: String?,
            bodyPrefix: String,
            looksLikeHls: Boolean,
        ): SourceHealth = judgePrefix(
            code = code,
            contentType = contentType,
            prefix = bodyPrefix.toByteArray(Charsets.UTF_8),
            bodyText = bodyPrefix,
            looksLikeHls = looksLikeHls,
            looksLikeDash = false,
        )

        /** What the first bytes of a response are. */
        private enum class Sniff { UNKNOWN, VIDEO, NOT_MEDIA }

        /**
         * Core decision on raw response bytes. [prefix] are the first bytes as received,
         * [bodyText] the same bytes decoded as UTF-8 (for page checks).
         */
        internal fun judgePrefix(
            code: Int,
            contentType: String?,
            prefix: ByteArray,
            bodyText: String,
            looksLikeHls: Boolean,
            looksLikeDash: Boolean,
        ): SourceHealth {
            when (code) {
                in 200..206 -> Unit
                // Rate limited: says nothing about whether the link is good.
                408, 429 -> return SourceHealth(SourceStatus.UNKNOWN, note = "Busy")
                else -> return SourceHealth(SourceStatus.DEAD, note = "HTTP $code")
            }

            val type = contentType?.substringBefore(';')?.trim()?.lowercase().orEmpty()
            val isPlaylistType = "mpegurl" in type
            val isDashType = "dash+xml" in type
            val start = skipLeadingSpace(prefix)
            val startsM3u = matchesAsciiAt(prefix, start, "#EXTM3U")
            val isDashBody = containsAscii(prefix, "<MPD") || containsAscii(prefix, "<mpd")
            // The file's own bytes beat the URL suffix and the Content-Type header.
            val sniff = sniffContainer(prefix)

            // HLS: a playlist body is HLS whatever the URL or type says. When the URL says
            // .m3u8 or the type says mpegurl the body must be a playlist, unless it is real
            // video bytes (a mislabelled file).
            if (looksLikeHls || isPlaylistType) {
                return when {
                    startsM3u -> SourceHealth(SourceStatus.WORKING, isHls = true)
                    sniff == Sniff.VIDEO -> SourceHealth(SourceStatus.WORKING)
                    else -> SourceHealth(SourceStatus.DEAD, note = "Bad playlist")
                }
            }
            if (startsM3u) return SourceHealth(SourceStatus.WORKING, isHls = true)

            // DASH manifest: an XML file the player opens as a DASH stream.
            if (isDashType || isDashBody) return SourceHealth(SourceStatus.WORKING, isDash = true)
            if (looksLikeDash && sniff != Sniff.VIDEO) {
                return SourceHealth(SourceStatus.DEAD, note = "Bad playlist")
            }

            // A video file is a video file whatever the server calls it, and a ZIP or a
            // picture is never one.
            when (sniff) {
                Sniff.VIDEO -> return SourceHealth(SourceStatus.WORKING)
                Sniff.NOT_MEDIA -> return SourceHealth(SourceStatus.DEAD, note = "Not a video")
                Sniff.UNKNOWN -> Unit
            }

            val trimmed = bodyText.trimStart('\uFEFF', ' ', '\n', '\r', '\t')
            val lower = trimmed.take(512).lowercase()
            val isPageType = type.startsWith("text/") || "html" in type || "json" in type || "xml" in type
            val isPageBody = lower.startsWith("<!doctype") || lower.startsWith("<html") ||
                lower.startsWith("<head") || lower.startsWith("<body") ||
                lower.startsWith("<script") || lower.startsWith("<?xml") ||
                lower.startsWith("<error") || lower.startsWith("{") || lower.startsWith("[")
            if (isPageType || isPageBody) return SourceHealth(SourceStatus.DEAD, note = "Not a video")

            // Empty or unknown bytes with a harmless header: let the player try it.
            return SourceHealth(SourceStatus.WORKING)
        }

        /** Sniff media containers and non-video files from their first bytes. */
        private fun sniffContainer(b: ByteArray): Sniff {
            // Archives and pictures are never video.
            if (b.size >= 4) {
                if (b[0] == 'P'.code.toByte() && b[1] == 'K'.code.toByte() &&
                    (b[2].toInt() == 3 || b[2].toInt() == 5 || b[2].toInt() == 7) &&
                    (b[3].toInt() == 4 || b[3].toInt() == 6 || b[3].toInt() == 8)
                ) return Sniff.NOT_MEDIA // ZIP (also docx/epub)
                if (matchesAsciiAt(b, 0, "Rar!") || matchesAsciiAt(b, 0, "%PDF")) return Sniff.NOT_MEDIA
                if (b[0] == 0x37.toByte() && b[1] == 0x7A.toByte() &&
                    b[2] == 0xBC.toByte() && b[3] == 0xAF.toByte()
                ) return Sniff.NOT_MEDIA // 7z
                if (b[0] == 0x1F.toByte() && b[1] == 0x8B.toByte()) return Sniff.NOT_MEDIA // gzip
                if (b[0] == 0x89.toByte() && b[1] == 'P'.code.toByte() &&
                    b[2] == 'N'.code.toByte() && b[3] == 'G'.code.toByte()
                ) return Sniff.NOT_MEDIA // PNG
                if (b[0] == 0xFF.toByte() && b[1] == 0xD8.toByte() && b[2] == 0xFF.toByte()) {
                    return Sniff.NOT_MEDIA // JPEG
                }
                if (matchesAsciiAt(b, 0, "GIF8")) return Sniff.NOT_MEDIA
                if (b.size >= 12 && matchesAsciiAt(b, 0, "RIFF") && matchesAsciiAt(b, 8, "WEBP")) {
                    return Sniff.NOT_MEDIA // WebP picture
                }
            }
            // Containers a player can open, by magic bytes rather than file extension.
            if (b.size >= 12) {
                if (matchesAsciiAt(b, 0, "RIFF") && matchesAsciiAt(b, 8, "AVI ")) return Sniff.VIDEO
                if (matchesAsciiAt(b, 4, "ftyp") || matchesAsciiAt(b, 4, "moov") ||
                    matchesAsciiAt(b, 4, "mdat") || matchesAsciiAt(b, 4, "free") ||
                    matchesAsciiAt(b, 4, "wide") || matchesAsciiAt(b, 4, "skip")
                ) return Sniff.VIDEO // MP4 / MOV
            }
            if (b.size >= 4 && b[0] == 0x1A.toByte() && b[1] == 0x45.toByte() &&
                b[2] == 0xDF.toByte() && b[3] == 0xA3.toByte()
            ) return Sniff.VIDEO // Matroska / WebM
            if (matchesAsciiAt(b, 0, "FLV")) return Sniff.VIDEO
            if (b.size >= 4 && b[0] == 0x00.toByte() && b[1] == 0x00.toByte() &&
                b[2] == 0x01.toByte() && (b[3] == 0xBA.toByte() || b[3] == 0xB3.toByte())
            ) return Sniff.VIDEO // MPEG-PS / MPEG video
            if (b.size >= 377 && b[0] == 0x47.toByte() && b[188] == 0x47.toByte() &&
                b[376] == 0x47.toByte()
            ) return Sniff.VIDEO // MPEG-TS
            if (matchesAsciiAt(b, 0, "OggS")) return Sniff.VIDEO
            if (b.size >= 4 && b[0] == 0x30.toByte() && b[1] == 0x26.toByte() &&
                b[2] == 0xB2.toByte() && b[3] == 0x75.toByte()
            ) return Sniff.VIDEO // ASF / WMV
            if (matchesAsciiAt(b, 0, "ID3")) return Sniff.VIDEO // MP3 with ID3 tag
            if (b.size >= 2 && b[0] == 0xFF.toByte() && (b[1].toInt() and 0xE0) == 0xE0) {
                return Sniff.VIDEO // MPEG audio (MP3 / ADTS AAC)
            }
            return Sniff.UNKNOWN
        }

        /** Index of the first byte after a UTF-8 BOM and ASCII whitespace. */
        private fun skipLeadingSpace(b: ByteArray): Int {
            var i = 0
            while (i < b.size) {
                if (b[i] == 0xEF.toByte() && i + 2 < b.size &&
                    b[i + 1] == 0xBB.toByte() && b[i + 2] == 0xBF.toByte()
                ) {
                    i += 3
                    continue
                }
                val c = b[i].toInt() and 0xFF
                if (c == 0x20 || c == 0x0A || c == 0x0D || c == 0x09) {
                    i++
                    continue
                }
                break
            }
            return i
        }

        private fun matchesAsciiAt(b: ByteArray, offset: Int, text: String): Boolean {
            if (offset < 0 || offset + text.length > b.size) return false
            for (i in text.indices) {
                if ((b[offset + i].toInt() and 0xFF) != text[i].code) return false
            }
            return true
        }

        private fun containsAscii(b: ByteArray, text: String): Boolean {
            if (text.isEmpty() || b.size < text.length) return false
            val first = text[0].code.toByte()
            var i = 0
            val last = b.size - text.length
            while (i <= last) {
                if (b[i] == first && matchesAsciiAt(b, i, text)) return true
                i++
            }
            return false
        }
    }
}
