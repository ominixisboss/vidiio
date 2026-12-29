// Source verification and ranking. Port of the Android SourceVerifier rules, without Android.
#pragma once

#include "animeprefs.h"
#include "http.h"
#include "models.h"
#include <functional>
#include <vector>

// Pure decision on what one probe saw. code 200..206 means a response arrived; the first
// bytes decide what the link is: HLS starts with #EXTM3U (even without a .m3u8 URL or an
// mpegurl Content-Type), DASH is an <MPD / dash+xml manifest (UNKNOWN "DASH" on Switch),
// media containers (MP4/MOV, MKV/WebM, AVI, FLV, MPEG-TS, MPEG-PS, Ogg, ASF/WMV, MP3) are
// recognised by magic bytes, and HTML/JSON/XML pages, archives (ZIP, RAR, 7z, gzip),
// pictures and PDFs are DEAD "Not a video" whatever the URL suffix or Content-Type says.
SourceHealth judgeResponse(int code,
                           const std::string& contentType,
                           const std::string& bodyPrefix,
                           bool looksLikeHls);

// Inconclusive results worth one more try: "Slow", "Busy", "Unreachable", an HTTP 5xx
// note or an empty-note UNKNOWN. HTTP 401/403, "Web player" and "DASH" are stable
// answers and are not retried.
bool shouldRetry(const SourceHealth& health);

bool isTorrentUrl(const std::string& url);

// Torrents are judged by seeders: -1 unknown -> UNKNOWN "Torrent"; 0 -> DEAD; >0 -> WORKING.
SourceHealth judgeTorrent(int seeders);

// First direct link in list order that is WORKING, not a torrent / magnet, not a web page or
// broken playlist, and not in triedUrls; -1 when none is left. Used by the player's
// automatic switch to the next source when a stream fails to load or play.
int nextWorkingDirectIndex(const std::vector<StreamSource>& sources,
                           const std::vector<std::string>& triedUrls);

// Sort in place: WORKING, CHECKING, UNKNOWN, DEAD; direct links before torrents;
// higher quality first; lower latency first.
void sortSources(std::vector<StreamSource>& sources);

// Vidiio Anime: the same order as sortSources(), with the chosen audio first within the
// same health / direct / quality tier. Releases tagged for the other audio (or another
// language) go last, so page 1 of the source list holds the best links for the sub/dub
// choice.
void sortSourcesForAudio(std::vector<StreamSource>& sources, AnimeAudio audio);

// Probe every direct source concurrently (at most 10 at a time, 8 s probe timeout), one
// retry for inconclusive results after 600 ms (10 s timeout), judge torrents by seeders,
// then sortSources().
void verifySources(HttpClient& http,
                   std::vector<StreamSource>& sources,
                   const std::function<void(int done, int total)>& progress = nullptr);

// verifySources() with the Vidiio Anime audio sort (sortSourcesForAudio at the end).
void verifySourcesForAudio(HttpClient& http,
                           std::vector<StreamSource>& sources,
                           AnimeAudio audio,
                           const std::function<void(int done, int total)>& progress = nullptr);

// Vidiio Anime page check: check one page of sources (a copy of up to 10 links) once.
// Direct links are probed concurrently (one worker per link), torrents are judged by
// seeders, other links stay unverified. onResult(index, source) runs on worker threads as
// soon as each link is judged, once per index (index is the position in `page`). The page
// keeps its order. Returns the indexes of direct links whose answer was inconclusive and
// worth one more probe (shouldRetry()).
std::vector<int> checkSourcePage(
    HttpClient& http,
    std::vector<StreamSource>& page,
    const std::function<void(int index, const StreamSource& source)>& onResult = nullptr);

// Probe the listed direct links of a checked page once more (concurrently, 10 s timeout)
// and update `page`; onResult runs as each answer arrives.
void retrySourcePage(
    HttpClient& http,
    std::vector<StreamSource>& page,
    const std::vector<int>& indexes,
    const std::function<void(int index, const StreamSource& source)>& onResult = nullptr);
