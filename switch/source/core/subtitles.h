// Stremio subtitle addons: selectable subtitle tracks for one movie or episode.
// Port of the Android AddonManager.getSubtitles() + SubtitleTrack mapping, without Android.
#pragma once

#include "addons.h"
#include "http.h"
#include <functional>
#include <string>
#include <vector>

struct SubtitleTrack {
    std::string addonName;  // addon display name, e.g. "OpenSubtitles v3"
    std::string id;         // stable key: "stremio:<addon name>:<track id>"
    std::string url;        // direct http(s) subtitle file URL (.srt, .vtt, ...)
    std::string lang;       // language code or name as the addon sent it ("en", "eng", ...)
    std::string label;      // release name, or the addon name when the track has no useful id
};

// Human name for a subtitle language ("en" or "eng" -> "English", "spa" -> "Spanish").
// An empty code gives "Unknown"; an unknown code is passed through with its first letter
// uppercased, like the Android app does.
std::string subtitleLanguageName(const std::string& lang);

// One line for the player's subtitle picker: "English - OpenSubtitles v3".
// When the track has a release name it is shown with the addon in parentheses.
std::string formatSubtitleLabel(const SubtitleTrack& track);

// Parse one addon's /subtitles/{type}/{id}.json body. Entries without an http(s) URL are
// dropped, duplicate URLs are kept once, and the list is capped at 60 tracks.
std::vector<SubtitleTrack> parseSubtitlesResponse(const std::string& json,
                                                  const std::string& addonName);

// English tracks first, then alphabetical by language name, then by label (stable).
void sortSubtitles(std::vector<SubtitleTrack>& tracks);

// Query every addon that has the "subtitles" resource and accepts the type, concurrently
// (one worker per addon, capped at 6, 15 s per addon). A failed addon is skipped and
// logged, so it never costs the tracks the other addons returned. The merged list is
// deduplicated by URL, capped at 120 tracks and ordered with sortSubtitles().
// failedCount, when given, receives the number of addons whose request failed (network
// error, HTTP error or empty body); an addon that answered with no tracks is not a failure.
std::vector<SubtitleTrack> fetchSubtitles(
    HttpClient& http,
    const std::vector<AddonManifest>& addons,
    const std::string& type,
    const std::string& id,
    const std::function<void(int done, int total)>& progress = nullptr,
    int* failedCount = nullptr);
