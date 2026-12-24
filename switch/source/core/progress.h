// Watch progress ("Continue Watching") store for the Switch port. It mirrors the Android rules
// in WatchProgressRepository.kt / PlayerViewModel.kt:
//   - a position shorter than 30 s is not saved (an existing entry is left as it is)
//   - once playback passes 92% of the duration, the entry is removed (title finished)
//   - saved entries are the Continue Watching row: only titles part-way through
//   - a saved point within 60 s of the end resumes from the beginning instead
// Keys: a movie's IMDb id ("tt0816692"), or episodeKey(seriesId, season, episode) for one
// episode of a series.
// Plain data: no SDL, no libnx, no libcurl. Not thread-safe: use it from one thread.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct ProgressEntry {
    std::string key;
    std::string title;
    double positionSec = 0.0;
    double durationSec = 0.0;
    long long updatedAt = 0;  // unix seconds, sorts newest first
};

class ProgressStore {
public:
    static constexpr double kMinPositionSec = 30.0;    // Android: positionMs < 30_000 -> ignore
    static constexpr double kCompleteFraction = 0.92;  // Android: position / duration > 0.92 -> finished
    static constexpr double kNearEndSec = 60.0;        // Android: nearEnd = duration - 60 s
    static constexpr size_t kMaxEntries = 200;         // newest entries kept (Continue Watching shows 20)

    // Read entries from a JSON file. A missing or unreadable file or bad JSON leaves the store
    // empty and returns false; no exception escapes. Finished entries are dropped on load.
    bool load(const std::string& path);

    // Write the entries as JSON: first to <path>.tmp, then renamed over path, so a failed write
    // cannot leave a half-written file. Returns false on failure.
    bool save(const std::string& path) const;

    // Save one progress update, applying the Android thresholds above.
    void update(const std::string& key,
                const std::string& title,
                double positionSec,
                double durationSec,
                long long nowEpochSeconds);

    // Seconds to resume from, or 0 when there is no saved point or it is too close to the end.
    double resumePosition(const std::string& key) const;

    // Saved entries, newest first, at most max entries.
    std::vector<ProgressEntry> recent(size_t max) const;

    // The saved entry for key, or nullptr. The pointer is valid until the next change.
    const ProgressEntry* get(const std::string& key) const;

    // Remove one entry (logs when it existed).
    void remove(const std::string& key);

    size_t size() const { return entries_.size(); }

    // Key for one episode of a series, e.g. episodeKey("tt0944947", 1, 2) -> "tt0944947:1:2".
    static std::string episodeKey(const std::string& seriesId, int season, int episode);

private:
    bool removeInternal(const std::string& key);
    void capToNewest();

    std::vector<ProgressEntry> entries_;
};
