// Chosen anime stream matches saved on the SD card: AniList id -> IMDb id (the MediaItem
// the stream add-ons and the Cinemeta episode list use). It holds the "Change match"
// choices, so an AniList title with a saved choice is not searched again.
// JSON persistence with an atomic save (path.tmp then rename), like FavoriteStore.
// Plain data: no SDL, no libnx, no libcurl. Not thread-safe: use it from one thread.
#pragma once

#include "models.h"

#include <cstddef>
#include <string>
#include <vector>

struct AnimeMatchEntry {
    int anilistId = 0;
    std::string imdbId;      // "tt..."
    std::string type;        // "series" or "movie"
    std::string name;
    std::string poster;
    std::string releaseInfo;  // year
    std::string description;
    long long savedAt = 0;    // unix seconds; newest entries survive the cap
};

class AnimeMatchStore {
public:
    static constexpr size_t kMaxEntries = 500;

    // Read entries from a JSON file. A missing or unreadable file or bad JSON leaves the
    // store empty and returns false; no exception escapes.
    bool load(const std::string& path);

    // Write the entries as JSON: first to <path>.tmp, then renamed over path, so a failed
    // write cannot leave a half-written file. Returns false on failure.
    bool save(const std::string& path) const;

    // Save the chosen match for one AniList id (replaces an older choice for that id).
    // Invalid ids or a non-"tt..." IMDb id are ignored. Returns true when it was stored.
    bool set(int anilistId, const MediaItem& item, long long nowEpochSeconds);

    // Drop the saved choice for one AniList id. Returns true when there was one.
    bool remove(int anilistId);

    // The saved choice for one AniList id, or nullptr when there is none.
    const AnimeMatchEntry* get(int anilistId) const;

    size_t size() const { return entries_.size(); }

private:
    void capToNewest();

    std::vector<AnimeMatchEntry> entries_;
};
