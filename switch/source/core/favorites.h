// Favorites ("My List") store for the Switch port. It mirrors the Android FavoriteRepository:
//   - one saved copy per title id (IMDb id)
//   - newest saved titles come first
//   - JSON persistence with an atomic save (path.tmp then rename)
// Plain data: no SDL, no libnx, no libcurl. Not thread-safe: use it from one thread.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct FavoriteEntry {
    std::string id;
    std::string type;         // "movie" or "series"
    std::string name;
    std::string poster;       // image URL (may be empty)
    std::string releaseInfo;  // year or "2020-2022"
    std::string imdbRating;
    std::string description;
    long long addedAt = 0;  // unix seconds, sorts newest first
};

class FavoriteStore {
public:
    static constexpr size_t kMaxEntries = 200;

    // Read entries from a JSON file. A missing or unreadable file or bad JSON leaves the store
    // empty and returns false; no exception escapes.
    bool load(const std::string& path);

    // Write the entries as JSON: first to <path>.tmp, then renamed over path, so a failed write
    // cannot leave a half-written file. Returns false on failure.
    bool save(const std::string& path) const;

    // Add one title (or refresh an existing one) with the given time. Empty id is ignored.
    bool add(const FavoriteEntry& item, long long nowEpochSeconds);

    // Remove one title by id. Returns true when it existed.
    bool remove(const std::string& id);

    bool has(const std::string& id) const;
    const FavoriteEntry* get(const std::string& id) const;

    // Saved entries, newest first.
    std::vector<FavoriteEntry> recent() const;

    size_t size() const { return entries_.size(); }

private:
    void capToNewest();

    std::vector<FavoriteEntry> entries_;
};
