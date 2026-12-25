// Download helpers and the persisted download queue for the Vidiio Switch port.
// Pure C++17: no SDL, no libnx, no libcurl. Unit-tested on the host.
#pragma once

#include "models.h"

#include <string>
#include <vector>

// Order is the life cycle: Queued -> Downloading -> Done / Paused / Failed / Cancelled.
enum class DownloadState { Queued, Downloading, Paused, Done, Failed, Cancelled };

// Display label: "Queued", "Downloading", "Paused", "Done", "Failed", "Cancelled".
const char* downloadStateLabel(DownloadState s);

// Lower-case key used in the index JSON: "queued", "downloading", ...
const char* downloadStateKey(DownloadState s);

// Parse a key from the index JSON. Unknown or empty keys give Paused.
// "queued" and "downloading" (a download that was running when the app closed) also give Paused.
DownloadState downloadStateFromKey(const std::string& key);

// One download shown in the Downloads screen and stored in the index.
struct DownloadEntry {
    std::string id;
    std::string title;
    std::string url;                 // direct http(s) URL to download
    std::string fileName;            // bare file name inside the download folder, e.g. "Movie 1080p.mp4"
    std::string filePath;            // full SD path, e.g. "sdmc:/switch/vidiio_downloads/Movie 1080p.mp4"
    std::vector<Header> headers;     // request headers the source needs (Referer, User-Agent, ...)
    long long bytesDone = 0;
    long long bytesTotal = -1;       // -1 when the server did not say
    DownloadState state = DownloadState::Queued;
    std::string error;               // short reason when state is Failed
    std::string quality;             // "1080P", "720P", ... or empty
};

// Video extension found at the end of the URL path ("mp4" -> ".mp4"), or "" when none.
// Recognises .mp4 .mkv .webm .mov .m4v .avi .ts .m2ts .mts .mpg .mpeg .vob .flv .wmv
// .asf .ogv .3gp .rmvb .divx and .f4v. Query and fragment are ignored.
std::string downloadExtensionHint(const std::string& url);

// True when the URL path ends in .m3u8 (an HLS playlist that cannot be saved as one file).
bool isHlsUrl(const std::string& url);

// Build a safe SD file name for a download: "<title> <quality>.<ext>".
// Only ASCII letters, digits, space, '.', '_' and '-' are kept; everything else becomes '_'.
// Separator runs are collapsed, leading/trailing junk is removed, the stem is capped at
// 80 characters, and a known video extension is always present (.mp4 when the URL gives none).
// Never empty, never "." or "..", never contains a path separator.
std::string sanitizeFileName(const std::string& title,
                             const std::string& quality,
                             const std::string& url);

// "Movie.mp4" + {"Movie.mp4", "movie (2).mp4"} -> "Movie (3).mp4".
// Comparison ignores case because the SD card's filesystem does. The extension stays at the end.
std::string uniqueFileName(const std::string& wanted, const std::vector<std::string>& taken);

// 0 -> "0 B", 512 -> "512 B", 1536 -> "1.5 KB", 24536678 -> "23.4 MB", 1744830464 -> "1.6 GB".
std::string formatBytes(long long bytes);

// One-line status for the Downloads screen:
//   Done:        "Done · 1.6 GB"
//   Failed:      "Failed · HTTP 403"
//   Cancelled:   "Cancelled"
//   with total:  "45% · 320.0 MB / 1.6 GB"
//   no total:    "320.0 MB"   (or "0 B" before the first byte)
std::string downloadProgressText(const DownloadEntry& entry);

// The index file: {"version":1,"entries":[{id,title,url,fileName,filePath,headers,
// quality,bytesDone,bytesTotal,state,error}...]}. Empty or corrupt JSON gives an empty list.
std::string downloadIndexToJson(const std::vector<DownloadEntry>& entries);
std::vector<DownloadEntry> downloadIndexFromJson(const std::string& json);
