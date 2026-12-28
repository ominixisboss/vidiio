// Shared data types for the Vidiio Switch port.
// Pure C++17: no SDL, no libnx, no libcurl. Unit-tested on the host.
#pragma once

#include <string>
#include <utility>
#include <vector>

// The Switch player cannot seek in HTTP streams larger than 4 GB, so bigger files are hidden.
constexpr long long kMaxPlayableStreamBytes = 4LL * 1024 * 1024 * 1024;

struct Header {
    std::string name;
    std::string value;
};

// One film or series shown in a catalogue or search result.
struct MediaItem {
    std::string id;           // IMDb id from Cinemeta, e.g. "tt0816692"
    std::string type;         // "movie" or "series"
    std::string name;
    std::string poster;       // image URL (may be empty)
    std::string releaseInfo;  // year or "2020-2022"
    std::string imdbRating;
    std::string description;
};

// One episode of a series, from a Cinemeta or One Pace meta response.
struct Episode {
    int season = 0;
    int episode = 0;
    std::string name;
    std::string overview;
    std::string released;
    std::string id;  // add-on episode id: Cinemeta "tt123:1:2", One Pace video id "RO_1"
};

// Order is the sort order: better states first.
enum class SourceStatus { WORKING = 0, CHECKING = 1, UNKNOWN = 2, DEAD = 3 };

struct SourceHealth {
    SourceStatus status = SourceStatus::UNKNOWN;
    long latencyMs = -1;  // time to first byte, for verified direct links
    std::string note;     // short reason: "481 ms", "HTTP 403", "Not a video", ...

    static SourceHealth checking() {
        SourceHealth h;
        h.status = SourceStatus::CHECKING;
        h.note = "Checking";
        return h;
    }
    static SourceHealth unknown(const std::string& note) {
        SourceHealth h;
        h.status = SourceStatus::UNKNOWN;
        h.note = note;
        return h;
    }
    static SourceHealth dead(const std::string& note) {
        SourceHealth h;
        h.status = SourceStatus::DEAD;
        h.note = note;
        return h;
    }
    static SourceHealth working(long latency, const std::string& note) {
        SourceHealth h;
        h.status = SourceStatus::WORKING;
        h.latencyMs = latency;
        h.note = note;
        return h;
    }
};

inline const char* sourceStatusLabel(SourceStatus s) {
    switch (s) {
        case SourceStatus::WORKING: return "Working";
        case SourceStatus::CHECKING: return "Checking";
        case SourceStatus::DEAD: return "Dead";
        default: return "Unverified";
    }
}

// One playable (or, for torrents, flagged) link offered by an addon.
struct StreamSource {
    std::string serverName;  // display label, e.g. "HdHub 720p · HdHub 720p"
    std::string url;         // direct http(s) URL; a magnet URI when isTorrent is true
    std::string sourceName;  // addon name, e.g. "HDHub"
    std::string quality;     // "1080P", "720P", ... or empty
    std::string size;        // "1.6 GB" or empty
    bool isM3u8 = false;
    bool isTorrent = false;
    int seeders = -1;        // -1 when unknown
    int fileIndex = -1;      // file the addon chose inside a torrent (Stremio fileIdx), -1 = auto
    std::vector<Header> headers;
    SourceHealth health;
};
