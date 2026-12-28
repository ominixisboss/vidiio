// Arc progress for One Pace (the One Pace side of the Switch-only Vidiio Anime NRO).
//
// One Pace titles use the add-on's seasons as story arcs (season 0 = Specials, then
// Romance Dawn, Orange Town, ...). This module keeps the set of finished One Pace episodes
// on the SD card and works out which arcs are finished from the episode list.
// Plain data: no SDL, no libnx, no libcurl. Not thread-safe: use it from one thread.
#pragma once

#include "models.h"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

// True for a "<one pace id>:<season>:<episode>" key ("pp_onepace:1:12").
bool isOnePaceEpisodeKey(const std::string& episodeKey);

// Persisted set of finished episode keys, oldest first.
class FinishedEpisodesStore {
public:
    static constexpr size_t kMaxKeys = 4000;  // newest keys kept

    // Read the keys from a JSON file ({"version":1,"finished":[...]}). A missing, unreadable
    // or bad file leaves the store empty and returns false.
    bool load(const std::string& path);

    // Write the keys as JSON: first to <path>.tmp, then renamed over path, so a failed write
    // cannot leave a half-written file. Returns false on failure.
    bool save(const std::string& path) const;

    bool contains(const std::string& episodeKey) const;

    // Add one key. Returns true when it was not stored before and is now stored. The oldest
    // keys are dropped past kMaxKeys.
    bool mark(const std::string& episodeKey);

    // Remove one key. Returns true when it was stored and is now removed.
    bool unmark(const std::string& episodeKey);

    // Remove every key of one arc (keys "<seriesId>:<season>:<episode>"). Other seasons
    // (season 1 does not touch season 10) and other series keep their keys. Returns the
    // number of keys removed.
    size_t unmarkSeason(const std::string& seriesId, int season);

    size_t size() const { return keys_.size(); }
    const std::vector<std::string>& keys() const { return keys_; }

private:
    std::vector<std::string> keys_;
};

// One arc (season) of a One Pace title with its finished state.
struct ArcProgress {
    int season = 0;
    std::string name;       // arc name ("Romance Dawn"), "Specials" or "Season N"
    int episodeCount = 0;
    int finishedCount = 0;  // finished episodes of this arc
    bool finished = false;  // every episode of the arc is finished (episodeCount > 0)
};

// "Specials" for season 0, "Season N" otherwise.
std::string arcSeasonLabel(int season);

// Arc name for a season from the add-on's seasonNames, else arcSeasonLabel(season).
std::string arcName(const std::vector<std::pair<int, std::string>>& seasonNames, int season);

// Arc list for a One Pace title: one entry per season that has episodes, ordered by season
// number. Finished counts come from the store, keyed "<seriesId>:<season>:<episode>".
std::vector<ArcProgress> arcProgressFor(const std::string& seriesId,
                                        const std::vector<Episode>& episodes,
                                        const std::vector<std::pair<int, std::string>>& seasonNames,
                                        const FinishedEpisodesStore& finished);

// True when (season, episode) is the last episode (highest episode number) of its season.
bool isArcEnd(const std::vector<Episode>& episodes, int season, int episode);

// First episode (lowest episode number) of the next season after currentSeason, or nullptr
// when there is no later season. Season 0 (Specials) counts as the first season.
// The returned pointer refers into `episodes`.
const Episode* nextArcFirstEpisode(const std::vector<Episode>& episodes, int currentSeason);
