// Source verification and ranking. Port of the Android SourceVerifier rules, without Android.
#pragma once

#include "animeprefs.h"
#include "http.h"
#include "models.h"
#include <functional>
#include <vector>

// Pure decision on what one probe saw. code 200..206 means a response arrived; the body
// prefix decides whether it is really media (HLS starts with #EXTM3U, HTML/JSON is a page).
SourceHealth judgeResponse(int code,
                           const std::string& contentType,
                           const std::string& bodyPrefix,
                           bool looksLikeHls);

// Inconclusive results worth one more try: "Slow", "Busy", or an empty-note UNKNOWN.
// HTTP 401/403 and "Web player" are stable answers and are not retried.
bool shouldRetry(const SourceHealth& health);

bool isTorrentUrl(const std::string& url);

// Torrents are judged by seeders: -1 unknown -> UNKNOWN "Torrent"; 0 -> DEAD; >0 -> WORKING.
SourceHealth judgeTorrent(int seeders);

// Sort in place: WORKING, CHECKING, UNKNOWN, DEAD; direct links before torrents;
// higher quality first; lower latency first.
void sortSources(std::vector<StreamSource>& sources);

// Vidiio Anime: the same order as sortSources(), with the chosen audio first within the
// same health / direct / quality tier. Releases tagged for the other audio (or another
// language) go last, so page 1 of the source list holds the best links for the sub/dub
// choice.
void sortSourcesForAudio(std::vector<StreamSource>& sources, AnimeAudio audio);

// Probe every direct source concurrently (at most 6 at a time), one retry for inconclusive
// results after 600 ms, judge torrents by seeders, then sortSources().
void verifySources(HttpClient& http,
                   std::vector<StreamSource>& sources,
                   const std::function<void(int done, int total)>& progress = nullptr);

// verifySources() with the Vidiio Anime audio sort (sortSourcesForAudio at the end).
void verifySourcesForAudio(HttpClient& http,
                           std::vector<StreamSource>& sources,
                           AnimeAudio audio,
                           const std::function<void(int done, int total)>& progress = nullptr);
