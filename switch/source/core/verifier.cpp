// Source verification and ranking. Port of the Android SourceVerifier rules.
#include "verifier.h"

#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr long kProbeTimeoutMs = 8000;
constexpr long kProbeRetryTimeoutMs = 10000;
constexpr size_t kProbeBytes = 2047;
constexpr int kMaxConcurrentProbes = 10;
constexpr long kRetryDelayMs = 600;

// Drop a leading UTF-8 BOM and leading spaces/newlines/tabs (port of trimStart).
std::string stripLeading(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 0xEF && i + 2 < s.size() &&
            static_cast<unsigned char>(s[i + 1]) == 0xBB &&
            static_cast<unsigned char>(s[i + 2]) == 0xBF) {
            i += 3;
        } else if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            ++i;
        } else {
            break;
        }
    }
    return s.substr(i);
}

unsigned char byteAt(const std::string& b, size_t i) {
    return static_cast<unsigned char>(b[i]);
}

bool matchesAsciiAt(const std::string& b, size_t offset, const char* text) {
    if (offset > b.size()) return false;
    const size_t n = std::strlen(text);
    if (n > b.size() - offset) return false;
    for (size_t i = 0; i < n; ++i) {
        if (byteAt(b, offset + i) != static_cast<unsigned char>(text[i])) return false;
    }
    return true;
}

bool containsAscii(const std::string& b, const char* text) {
    const size_t n = std::strlen(text);
    if (n == 0 || b.size() < n) return false;
    for (size_t i = 0; i + n <= b.size(); ++i) {
        if (matchesAsciiAt(b, i, text)) return true;
    }
    return false;
}

// What the first bytes of a response are.
enum class Sniff { Unknown, Video, NotMedia };

// Port of the Android sniffContainer(): non-video files vs. media containers by their
// first bytes, never by URL suffix or Content-Type.
Sniff sniffContainer(const std::string& b) {
    // Archives and pictures are never video.
    if (b.size() >= 4) {
        const unsigned char b0 = byteAt(b, 0), b1 = byteAt(b, 1);
        const unsigned char b2 = byteAt(b, 2), b3 = byteAt(b, 3);
        if (b0 == 'P' && b1 == 'K' && (b2 == 3 || b2 == 5 || b2 == 7) &&
            (b3 == 4 || b3 == 6 || b3 == 8)) {
            return Sniff::NotMedia;  // ZIP (also docx/epub)
        }
        if (matchesAsciiAt(b, 0, "Rar!") || matchesAsciiAt(b, 0, "%PDF")) return Sniff::NotMedia;
        if (b0 == 0x37 && b1 == 0x7A && b2 == 0xBC && b3 == 0xAF) return Sniff::NotMedia;  // 7z
        if (b0 == 0x1F && b1 == 0x8B) return Sniff::NotMedia;                              // gzip
        if (b0 == 0x89 && b1 == 'P' && b2 == 'N' && b3 == 'G') return Sniff::NotMedia;    // PNG
        if (b0 == 0xFF && b1 == 0xD8 && b2 == 0xFF) return Sniff::NotMedia;                // JPEG
        if (matchesAsciiAt(b, 0, "GIF8")) return Sniff::NotMedia;
        if (b.size() >= 12 && matchesAsciiAt(b, 0, "RIFF") && matchesAsciiAt(b, 8, "WEBP")) {
            return Sniff::NotMedia;  // WebP picture
        }
    }
    // Containers a player can open, by magic bytes rather than file extension.
    if (b.size() >= 12) {
        if (matchesAsciiAt(b, 0, "RIFF") && matchesAsciiAt(b, 8, "AVI ")) return Sniff::Video;
        if (matchesAsciiAt(b, 4, "ftyp") || matchesAsciiAt(b, 4, "moov") ||
            matchesAsciiAt(b, 4, "mdat") || matchesAsciiAt(b, 4, "free") ||
            matchesAsciiAt(b, 4, "wide") || matchesAsciiAt(b, 4, "skip")) {
            return Sniff::Video;  // MP4 / MOV
        }
    }
    if (b.size() >= 4 && byteAt(b, 0) == 0x1A && byteAt(b, 1) == 0x45 &&
        byteAt(b, 2) == 0xDF && byteAt(b, 3) == 0xA3) {
        return Sniff::Video;  // Matroska / WebM
    }
    if (matchesAsciiAt(b, 0, "FLV")) return Sniff::Video;
    if (b.size() >= 4 && byteAt(b, 0) == 0x00 && byteAt(b, 1) == 0x00 && byteAt(b, 2) == 0x01 &&
        (byteAt(b, 3) == 0xBA || byteAt(b, 3) == 0xB3)) {
        return Sniff::Video;  // MPEG-PS / MPEG video
    }
    if (b.size() >= 377 && byteAt(b, 0) == 0x47 && byteAt(b, 188) == 0x47 &&
        byteAt(b, 376) == 0x47) {
        return Sniff::Video;  // MPEG-TS
    }
    if (matchesAsciiAt(b, 0, "OggS")) return Sniff::Video;
    if (b.size() >= 8 && byteAt(b, 0) == 0x30 && byteAt(b, 1) == 0x26 && byteAt(b, 2) == 0xB2 &&
        byteAt(b, 3) == 0x75) {
        return Sniff::Video;  // ASF / WMV
    }
    if (matchesAsciiAt(b, 0, "ID3")) return Sniff::Video;  // MP3 with ID3 tag
    if (b.size() >= 2 && byteAt(b, 0) == 0xFF && (byteAt(b, 1) & 0xE0) == 0xE0) {
        return Sniff::Video;  // MPEG audio (MP3 / ADTS AAC)
    }
    return Sniff::Unknown;
}

bool looksLikeDashUrl(const std::string& url) {
    std::string path = url.substr(0, url.find('?'));
    size_t hash = path.find('#');
    if (hash != std::string::npos) path = path.substr(0, hash);
    return strutil::endsWith(strutil::toLower(path), ".mpd");
}

// Core decision on raw response bytes. Same rules as the Android SourceVerifier.
SourceHealth judgeBytes(int code,
                        const std::string& contentType,
                        const std::string& bodyPrefix,
                        bool looksLikeHls,
                        bool looksLikeDash) {
    if (code < 200 || code > 206) {
        if (code == 408 || code == 429) return SourceHealth::unknown("Busy");
        if (code == 401 || code == 403) return SourceHealth::unknown("HTTP " + std::to_string(code));
        // A server error (5xx) can be passing: keep the link unverified and try once more.
        if (code >= 500) return SourceHealth::unknown("HTTP " + std::to_string(code));
        return SourceHealth::dead("HTTP " + std::to_string(code));
    }

    std::string type = contentType;
    size_t semi = type.find(';');
    if (semi != std::string::npos) type = type.substr(0, semi);
    type = strutil::toLower(strutil::trim(type));
    const bool isPlaylistType = type.find("mpegurl") != std::string::npos;
    const bool isDashType = type.find("dash+xml") != std::string::npos;

    const std::string trimmed = stripLeading(bodyPrefix);
    const bool startsM3u = strutil::startsWith(trimmed, "#EXTM3U");
    const bool isDashBody = containsAscii(bodyPrefix, "<MPD") || containsAscii(bodyPrefix, "<mpd");
    // The file's own bytes beat the URL suffix and the Content-Type header.
    const Sniff sniff = sniffContainer(bodyPrefix);

    // HLS: a playlist body is HLS whatever the URL or type says. When the URL says .m3u8 or
    // the type says mpegurl the body must be a playlist, unless it is real video bytes (a
    // mislabelled file).
    if (looksLikeHls || isPlaylistType) {
        if (startsM3u) {
            SourceHealth h = SourceHealth::working(-1, "");
            h.isHls = true;
            return h;
        }
        if (sniff == Sniff::Video) return SourceHealth::working(-1, "");
        return SourceHealth::dead("Bad playlist");
    }
    if (startsM3u) {
        SourceHealth h = SourceHealth::working(-1, "");
        h.isHls = true;
        return h;
    }

    // DASH manifest: an XML file the Switch player cannot reliably open, so it is offered
    // as unverified ("DASH") instead of working: shown in the list, never auto-picked.
    if (isDashType || isDashBody) {
        SourceHealth h = SourceHealth::unknown("DASH");
        h.isDash = true;
        return h;
    }
    if (looksLikeDash && sniff != Sniff::Video) return SourceHealth::dead("Bad playlist");

    // A video file is a video file whatever the server calls it, and a ZIP or a picture is
    // never one.
    if (sniff == Sniff::Video) return SourceHealth::working(-1, "");
    if (sniff == Sniff::NotMedia) return SourceHealth::dead("Not a video");

    const std::string lowerTrim = strutil::toLower(trimmed);
    const std::string head = lowerTrim.substr(0, 512);
    const bool isPageType = strutil::startsWith(type, "text/") ||
                            type.find("html") != std::string::npos ||
                            type.find("json") != std::string::npos ||
                            type.find("xml") != std::string::npos;
    const bool isPageBody = strutil::startsWith(head, "<!doctype") ||
                            strutil::startsWith(head, "<html") ||
                            strutil::startsWith(head, "<head") ||
                            strutil::startsWith(head, "<body") ||
                            strutil::startsWith(head, "<script") ||
                            strutil::startsWith(head, "<?xml") ||
                            strutil::startsWith(head, "<error") ||
                            strutil::startsWith(head, "{") ||
                            strutil::startsWith(head, "[");
    if (isPageType || isPageBody) return SourceHealth::dead("Not a video");

    // Empty or unknown bytes with a harmless header: let the player try it.
    return SourceHealth::working(-1, "");
}

int qualityRank(const std::string& quality) {
    std::string q = strutil::toUpper(strutil::trim(quality));
    if (q.empty()) return 0;
    if (q.find("2160") != std::string::npos || q.find("4K") != std::string::npos) return 5;
    if (q.find("1080") != std::string::npos) return 4;
    if (q.find("720") != std::string::npos) return 3;
    if (q.find("480") != std::string::npos) return 2;
    if (q.find("360") != std::string::npos) return 1;
    return 0;
}

bool isHttpUrl(const std::string& url) {
    std::string lower = strutil::toLower(url);
    return strutil::startsWith(lower, "http://") || strutil::startsWith(lower, "https://");
}

// One probe of a direct link, with timing and the same judgement rules as the Android app.
SourceHealth probeOnce(HttpClient& http, const StreamSource& source, long timeoutMs = kProbeTimeoutMs) {
    auto started = std::chrono::steady_clock::now();
    HttpResponse r = http.probe(source.url, source.headers, timeoutMs, kProbeBytes);
    // Some hosts refuse a Range request on a perfectly good file with 400/403/405/416/501.
    // Ask again without the header before calling the link dead; a network failure on the
    // second request keeps the first answer.
    if (r.code == 400 || r.code == 403 || r.code == 405 || r.code == 416 || r.code == 501) {
        const HttpResponse plain = http.get(source.url, source.headers, timeoutMs, kProbeBytes);
        if (plain.code > 0) r = plain;
    }
    long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - started)
                            .count();
    long latency = elapsed < 0 ? 0 : static_cast<long>(elapsed);

    if (r.code == 0) {
        if (r.timedOut) return SourceHealth::unknown("Slow");
        // A socket, DNS or TLS error can be a passing problem: not proof the link is dead.
        return SourceHealth::unknown("Unreachable");
    }

    bool looksLikeHls = source.isM3u8 || strutil::contains(strutil::toLower(source.url), ".m3u8");
    SourceHealth health =
        judgeBytes(static_cast<int>(r.code), r.contentType, r.body, looksLikeHls, looksLikeDashUrl(source.url));
    if (health.status == SourceStatus::WORKING) {
        health.latencyMs = latency;
        health.note = std::to_string(latency) + " ms";
    }
    return health;
}

}  // namespace

SourceHealth judgeResponse(int code, const std::string& contentType, const std::string& bodyPrefix, bool looksLikeHls) {
    return judgeBytes(code, contentType, bodyPrefix, looksLikeHls, false);
}

bool shouldRetry(const SourceHealth& health) {
    if (health.status != SourceStatus::UNKNOWN) return false;
    return health.note != "HTTP 401" && health.note != "HTTP 403" &&
           health.note != "Web player" && health.note != "DASH";
}

bool isTorrentUrl(const std::string& url) {
    if (strutil::startsWith(strutil::toLower(url), "magnet:")) return true;
    std::string path = url.substr(0, url.find('?'));
    return strutil::endsWith(strutil::toLower(path), ".torrent");
}

SourceHealth judgeTorrent(int seeders) {
    if (seeders < 0) return SourceHealth::unknown("Torrent");
    if (seeders == 0) return SourceHealth::dead("No seeders");
    return SourceHealth::working(-1, std::to_string(seeders) + " seeders");
}

int nextWorkingDirectIndex(const std::vector<StreamSource>& sources,
                           const std::vector<std::string>& triedUrls) {
    for (int i = 0; i < static_cast<int>(sources.size()); ++i) {
        const StreamSource& s = sources[static_cast<size_t>(i)];
        if (s.url.empty() || s.isTorrent || s.url.compare(0, 7, "magnet:") == 0) continue;
        if (s.health.status != SourceStatus::WORKING) continue;
        if (isNonVideoSource(s)) continue;
        if (std::find(triedUrls.begin(), triedUrls.end(), s.url) != triedUrls.end()) continue;
        return i;
    }
    return -1;
}

namespace {

bool sourceComesBefore(const StreamSource& a, const StreamSource& b, bool useAudio, AnimeAudio audio) {
    int ta = static_cast<int>(a.health.status);
    int tb = static_cast<int>(b.health.status);
    if (ta != tb) return ta < tb;

    if (a.isTorrent != b.isTorrent) return !a.isTorrent;

    // Vidiio Anime: releases for the chosen audio first, untagged next, the other audio
    // and other languages last, inside the same health / direct tier.
    if (useAudio) {
        const int ra = releaseAudioRank(releaseAudioTag(a.serverName), audio);
        const int rb = releaseAudioRank(releaseAudioTag(b.serverName), audio);
        if (ra != rb) return ra < rb;
    }

    int qa = qualityRank(a.quality);
    int qb = qualityRank(b.quality);
    if (qa != qb) return qa > qb;

    bool aHas = a.health.latencyMs >= 0;
    bool bHas = b.health.latencyMs >= 0;
    if (aHas != bHas) return aHas;
    if (aHas && a.health.latencyMs != b.health.latencyMs) {
        return a.health.latencyMs < b.health.latencyMs;
    }

    return a.serverName < b.serverName;
}

}  // namespace

void sortSources(std::vector<StreamSource>& sources) {
    std::stable_sort(sources.begin(), sources.end(), [](const StreamSource& a, const StreamSource& b) {
        return sourceComesBefore(a, b, false, AnimeAudio::Subbed);
    });
}

void sortSourcesForAudio(std::vector<StreamSource>& sources, AnimeAudio audio) {
    std::stable_sort(sources.begin(), sources.end(), [audio](const StreamSource& a, const StreamSource& b) {
        return sourceComesBefore(a, b, true, audio);
    });
}

namespace {

void logProbeResult(const StreamSource& s, const SourceHealth& result, bool retried) {
    applog::info("verify", "source: " + s.serverName + " | " + s.sourceName + " | " +
                               s.quality + " | " + sourceStatusLabel(result.status) +
                               " | " + result.note + (result.isHls ? " | HLS" : "") +
                               (result.isDash ? " | DASH" : "") +
                               (retried ? " | retried" : "") +
                               " | host=" + applog::urlHost(s.url));
}

void verifySourcesImpl(HttpClient& http,
                       std::vector<StreamSource>& sources,
                       const std::function<void(int, int)>& progress,
                       bool useAudio,
                       AnimeAudio audio) {
    const int total = static_cast<int>(sources.size());
    if (total == 0) return;

    std::vector<int> pending;
    pending.reserve(sources.size());
    int immediateDone = 0;
    int torrentCount = 0;

    for (int i = 0; i < total; ++i) {
        StreamSource& s = sources[static_cast<size_t>(i)];
        if (s.isTorrent || isTorrentUrl(s.url)) {
            s.isTorrent = true;
            s.health = judgeTorrent(s.seeders);
            ++immediateDone;
            ++torrentCount;
        } else if (isHttpUrl(s.url)) {
            s.health = SourceHealth::checking();
            pending.push_back(i);
        } else {
            s.health = SourceHealth::unknown("");
            ++immediateDone;
        }
    }

    applog::info("verify", "checking " + std::to_string(total) + " sources: " +
                               std::to_string(pending.size()) + " direct, " +
                               std::to_string(torrentCount) + " torrents");

    for (int i = 0; i < immediateDone; ++i) {
        if (progress) progress(i + 1, total);
    }

    std::atomic<int> done{immediateDone};
    std::atomic<size_t> next{0};

    auto work = [&]() {
        for (;;) {
            size_t k = next.fetch_add(1);
            if (k >= pending.size()) break;
            int idx = pending[k];
            StreamSource& s = sources[static_cast<size_t>(idx)];

            SourceHealth result = probeOnce(http, s);
            bool retried = false;
            if (shouldRetry(result)) {
                // A slow first byte is not a verdict: a host that took seconds on a cold
                // connection often answers at once the second time.
                std::this_thread::sleep_for(std::chrono::milliseconds(kRetryDelayMs));
                result = probeOnce(http, s, kProbeRetryTimeoutMs);
                retried = true;
            }
            // The bytes said HLS even when the URL did not: open it as HLS in the player.
            if (result.isHls) s.isM3u8 = true;
            s.health = result;
            logProbeResult(s, result, retried);

            int d = done.fetch_add(1) + 1;
            if (progress) progress(d, total);
        }
    };

    unsigned workerCount = static_cast<unsigned>(pending.size());
    if (workerCount > static_cast<unsigned>(kMaxConcurrentProbes)) {
        workerCount = static_cast<unsigned>(kMaxConcurrentProbes);
    }

    if (workerCount <= 1) {
        work();
    } else {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        for (unsigned w = 0; w < workerCount; ++w) threads.emplace_back(work);
        for (auto& t : threads) t.join();
    }

    if (useAudio) sortSourcesForAudio(sources, audio);
    else sortSources(sources);
}

}  // namespace

void verifySources(HttpClient& http,
                   std::vector<StreamSource>& sources,
                   const std::function<void(int, int)>& progress) {
    verifySourcesImpl(http, sources, progress, false, AnimeAudio::Subbed);
}

void verifySourcesForAudio(HttpClient& http,
                           std::vector<StreamSource>& sources,
                           AnimeAudio audio,
                           const std::function<void(int, int)>& progress) {
    verifySourcesImpl(http, sources, progress, true, audio);
}

std::vector<int> checkSourcePage(HttpClient& http,
                                 std::vector<StreamSource>& page,
                                 const std::function<void(int, const StreamSource&)>& onResult) {
    const int total = static_cast<int>(page.size());
    std::vector<int> retry;
    if (total <= 0) return retry;

    std::vector<int> pending;
    pending.reserve(static_cast<size_t>(total));
    for (int i = 0; i < total; ++i) {
        StreamSource& s = page[static_cast<size_t>(i)];
        if (s.isTorrent || isTorrentUrl(s.url)) {
            s.isTorrent = true;
            s.health = judgeTorrent(s.seeders);
            logProbeResult(s, s.health, false);
            if (onResult) onResult(i, s);
        } else if (isHttpUrl(s.url)) {
            s.health = SourceHealth::checking();
            pending.push_back(i);
        } else {
            s.health = SourceHealth::unknown("");
            logProbeResult(s, s.health, false);
            if (onResult) onResult(i, s);
        }
    }

    std::atomic<size_t> next{0};
    std::mutex retryMu;
    auto work = [&]() {
        for (;;) {
            const size_t k = next.fetch_add(1);
            if (k >= pending.size()) break;
            const int idx = pending[k];
            StreamSource& s = page[static_cast<size_t>(idx)];
            SourceHealth result = probeOnce(http, s);
            // The bytes said HLS even when the URL did not: open it as HLS in the player.
            if (result.isHls) s.isM3u8 = true;
            s.health = result;
            logProbeResult(s, result, false);
            if (shouldRetry(result)) {
                std::lock_guard<std::mutex> lk(retryMu);
                retry.push_back(idx);
            }
            if (onResult) onResult(idx, s);
        }
    };

    unsigned workerCount = static_cast<unsigned>(pending.size());
    if (workerCount > static_cast<unsigned>(kMaxConcurrentProbes)) {
        workerCount = static_cast<unsigned>(kMaxConcurrentProbes);
    }
    if (workerCount <= 1) {
        work();
    } else {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        for (unsigned w = 0; w < workerCount; ++w) threads.emplace_back(work);
        for (std::thread& t : threads) t.join();
    }
    std::sort(retry.begin(), retry.end());
    return retry;
}

void retrySourcePage(HttpClient& http,
                     std::vector<StreamSource>& page,
                     const std::vector<int>& indexes,
                     const std::function<void(int, const StreamSource&)>& onResult) {
    std::vector<int> jobs;
    for (int idx : indexes) {
        if (idx < 0 || idx >= static_cast<int>(page.size())) continue;
        const StreamSource& s = page[static_cast<size_t>(idx)];
        if (s.isTorrent || isTorrentUrl(s.url) || !isHttpUrl(s.url)) continue;
        jobs.push_back(idx);
    }
    if (jobs.empty()) return;

    std::atomic<size_t> next{0};
    auto work = [&]() {
        for (;;) {
            const size_t k = next.fetch_add(1);
            if (k >= jobs.size()) break;
            const int idx = jobs[k];
            StreamSource& s = page[static_cast<size_t>(idx)];
            SourceHealth result = probeOnce(http, s, kProbeRetryTimeoutMs);
            if (result.isHls) s.isM3u8 = true;
            s.health = result;
            logProbeResult(s, result, true);
            if (onResult) onResult(idx, s);
        }
    };

    unsigned workerCount = static_cast<unsigned>(jobs.size());
    if (workerCount > static_cast<unsigned>(kMaxConcurrentProbes)) {
        workerCount = static_cast<unsigned>(kMaxConcurrentProbes);
    }
    if (workerCount <= 1) {
        work();
    } else {
        std::vector<std::thread> threads;
        threads.reserve(workerCount);
        for (unsigned w = 0; w < workerCount; ++w) threads.emplace_back(work);
        for (std::thread& t : threads) t.join();
    }
}
