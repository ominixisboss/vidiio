// Finished One Pace episodes and arc progress. See arcprogress.h.
#include "arcprogress.h"

#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace {

using nlohmann::json;

bool readWholeFile(const std::string& path, std::string& out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    return ok;
}

bool writeWholeFile(const std::string& path, const std::string& data) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(data.data(), 1, data.size(), f);
    const bool closed = std::fclose(f) == 0;
    return written == data.size() && closed;
}

std::string episodeKey(const std::string& seriesId, int season, int episode) {
    return seriesId + ":" + std::to_string(season) + ":" + std::to_string(episode);
}

}  // namespace

bool isOnePaceEpisodeKey(const std::string& key) {
    const size_t c1 = key.find(':');
    if (c1 == std::string::npos) return false;
    const std::string seriesId = key.substr(0, c1);
    return seriesId.size() > 3 && seriesId.compare(0, 3, "pp_") == 0;
}

bool FinishedEpisodesStore::load(const std::string& path) {
    keys_.clear();
    if (path.empty()) return false;

    std::string text;
    if (!readWholeFile(path, text)) {
        applog::info("arcs", "no finished episodes at " + path + " (starting empty)");
        return false;
    }
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        applog::warn("arcs", "arc progress file is not valid JSON, starting empty: " + path);
        return false;
    }
    auto arrIt = root.find("finished");
    if (arrIt == root.end() || !arrIt->is_array()) {
        applog::warn("arcs", "arc progress file has no finished list, starting empty: " + path);
        return false;
    }
    for (const json& v : *arrIt) {
        if (!v.is_string()) continue;
        const std::string key = strutil::trim(v.get<std::string>());
        if (key.empty()) continue;
        if (std::find(keys_.begin(), keys_.end(), key) != keys_.end()) continue;
        keys_.push_back(key);
    }
    if (keys_.size() > kMaxKeys) {
        keys_.erase(keys_.begin(), keys_.end() - static_cast<std::ptrdiff_t>(kMaxKeys));
    }
    applog::info("arcs", "loaded " + std::to_string(keys_.size()) + " finished episodes from " + path);
    return true;
}

bool FinishedEpisodesStore::save(const std::string& path) const {
    if (path.empty()) {
        applog::warn("arcs", "save failed: empty path");
        return false;
    }
    json list = json::array();
    for (const std::string& key : keys_) list.push_back(key);
    json root;
    root["version"] = 1;
    root["finished"] = std::move(list);
    const std::string data = root.dump();

    const std::string tmp = path + ".tmp";
    if (!writeWholeFile(tmp, data)) {
        std::remove(tmp.c_str());
        applog::warn("arcs", "could not write " + tmp);
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // The Switch SD filesystem and the Windows CRT rename() refuse to replace a file:
        // remove the old file first (same rule as the progress and theme stores).
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) {
            applog::info("arcs", "saved " + std::to_string(keys_.size()) + " finished episodes to " + path);
            return true;
        }
        std::remove(tmp.c_str());
        applog::warn("arcs", "could not replace " + path);
        return false;
    }
    applog::info("arcs", "saved " + std::to_string(keys_.size()) + " finished episodes to " + path);
    return true;
}

bool FinishedEpisodesStore::contains(const std::string& episodeKey) const {
    return std::find(keys_.begin(), keys_.end(), episodeKey) != keys_.end();
}

bool FinishedEpisodesStore::mark(const std::string& episodeKey) {
    if (episodeKey.empty()) return false;
    if (contains(episodeKey)) return false;
    keys_.push_back(episodeKey);
    if (keys_.size() > kMaxKeys) {
        keys_.erase(keys_.begin(), keys_.begin() + static_cast<std::ptrdiff_t>(keys_.size() - kMaxKeys));
    }
    return true;
}

bool FinishedEpisodesStore::unmark(const std::string& episodeKey) {
    auto it = std::find(keys_.begin(), keys_.end(), episodeKey);
    if (it == keys_.end()) return false;
    keys_.erase(it);
    return true;
}

size_t FinishedEpisodesStore::unmarkSeason(const std::string& seriesId, int season) {
    if (seriesId.empty()) return 0;
    const std::string prefix = seriesId + ":" + std::to_string(season) + ":";
    const size_t before = keys_.size();
    keys_.erase(std::remove_if(keys_.begin(), keys_.end(),
                               [&prefix](const std::string& k) { return k.compare(0, prefix.size(), prefix) == 0; }),
                keys_.end());
    return before - keys_.size();
}

std::string arcSeasonLabel(int season) {
    return season <= 0 ? std::string("Specials") : ("Season " + std::to_string(season));
}

std::string arcName(const std::vector<std::pair<int, std::string>>& seasonNames, int season) {
    for (const auto& kv : seasonNames) {
        if (kv.first == season && !kv.second.empty()) return kv.second;
    }
    return arcSeasonLabel(season);
}

std::vector<ArcProgress> arcProgressFor(const std::string& seriesId,
                                        const std::vector<Episode>& episodes,
                                        const std::vector<std::pair<int, std::string>>& seasonNames,
                                        const FinishedEpisodesStore& finished) {
    std::vector<ArcProgress> arcs;
    for (const Episode& e : episodes) {
        ArcProgress* arc = nullptr;
        for (ArcProgress& existing : arcs) {
            if (existing.season == e.season) {
                arc = &existing;
                break;
            }
        }
        if (!arc) {
            ArcProgress na;
            na.season = e.season;
            na.name = arcName(seasonNames, e.season);
            arcs.push_back(std::move(na));
            arc = &arcs.back();
        }
        ++arc->episodeCount;
        if (finished.contains(episodeKey(seriesId, e.season, e.episode))) ++arc->finishedCount;
    }
    std::sort(arcs.begin(), arcs.end(), [](const ArcProgress& a, const ArcProgress& b) {
        return a.season < b.season;
    });
    for (ArcProgress& arc : arcs) {
        arc.finished = arc.episodeCount > 0 && arc.finishedCount == arc.episodeCount;
    }
    return arcs;
}

bool isArcEnd(const std::vector<Episode>& episodes, int season, int episode) {
    bool present = false;
    int highest = 0;
    for (const Episode& e : episodes) {
        if (e.season != season) continue;
        if (e.episode == episode) present = true;
        if (e.episode > highest) highest = e.episode;
    }
    return present && episode == highest;
}

const Episode* nextArcFirstEpisode(const std::vector<Episode>& episodes, int currentSeason) {
    int nextSeason = 0;
    bool foundSeason = false;
    for (const Episode& e : episodes) {
        if (e.season <= currentSeason) continue;
        if (!foundSeason || e.season < nextSeason) {
            nextSeason = e.season;
            foundSeason = true;
        }
    }
    if (!foundSeason) return nullptr;
    const Episode* first = nullptr;
    for (const Episode& e : episodes) {
        if (e.season != nextSeason) continue;
        if (!first || e.episode < first->episode) first = &e;
    }
    return first;
}
