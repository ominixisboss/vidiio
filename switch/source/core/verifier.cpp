// Source verification and ranking. Port of the Android SourceVerifier rules.
#include "verifier.h"

#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr long kProbeTimeoutMs = 12000;
constexpr size_t kProbeBytes = 2047;
constexpr int kMaxConcurrentProbes = 6;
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
SourceHealth probeOnce(HttpClient& http, const StreamSource& source) {
    auto started = std::chrono::steady_clock::now();
    HttpResponse r = http.probe(source.url, source.headers, kProbeTimeoutMs, kProbeBytes);
    long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - started)
                            .count();
    long latency = elapsed < 0 ? 0 : static_cast<long>(elapsed);

    if (r.code == 0) {
        if (r.timedOut) return SourceHealth::unknown("Slow");
        return SourceHealth::dead("Unreachable");
    }

    bool looksLikeHls = source.isM3u8 || strutil::contains(strutil::toLower(source.url), ".m3u8");
    SourceHealth health = judgeResponse(static_cast<int>(r.code), r.contentType, r.body, looksLikeHls);
    if (health.status == SourceStatus::WORKING) {
        health.latencyMs = latency;
        health.note = std::to_string(latency) + " ms";
    }
    return health;
}

}  // namespace

SourceHealth judgeResponse(int code, const std::string& contentType, const std::string& bodyPrefix, bool looksLikeHls) {
    if (code < 200 || code > 206) {
        if (code == 408 || code == 429) return SourceHealth::unknown("Busy");
        if (code == 401 || code == 403) return SourceHealth::unknown("HTTP " + std::to_string(code));
        return SourceHealth::dead("HTTP " + std::to_string(code));
    }

    std::string type = contentType;
    size_t semi = type.find(';');
    if (semi != std::string::npos) type = type.substr(0, semi);
    type = strutil::toLower(strutil::trim(type));
    bool isPlaylistType = type.find("mpegurl") != std::string::npos;

    std::string trimmed = stripLeading(bodyPrefix);

    if (looksLikeHls || isPlaylistType) {
        if (strutil::startsWith(trimmed, "#EXTM3U")) return SourceHealth::working(-1, "");
        return SourceHealth::dead("Bad playlist");
    }

    std::string lowerTrim = strutil::toLower(trimmed);
    bool isPage = strutil::startsWith(type, "text/") ||
                  type.find("html") != std::string::npos ||
                  type.find("json") != std::string::npos ||
                  type.find("xml") != std::string::npos ||
                  strutil::startsWith(lowerTrim, "<!doctype") ||
                  strutil::startsWith(lowerTrim, "<html");
    if (isPage) return SourceHealth::dead("Not a video");

    return SourceHealth::working(-1, "");
}

bool shouldRetry(const SourceHealth& health) {
    if (health.status != SourceStatus::UNKNOWN) return false;
    return health.note != "HTTP 401" && health.note != "HTTP 403" && health.note != "Web player";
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
                result = probeOnce(http, s);
                retried = true;
            }
            s.health = result;
            applog::info("verify", "source: " + s.serverName + " | " + s.sourceName + " | " +
                                       s.quality + " | " + sourceStatusLabel(result.status) +
                                       " | " + result.note + (retried ? " | retried" : "") +
                                       " | host=" + applog::urlHost(s.url));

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
