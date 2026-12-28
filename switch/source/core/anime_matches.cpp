// Chosen anime stream matches on the SD card: JSON persistence with an atomic save.
#include "anime_matches.h"

#include "json.hpp"
#include "log.h"

#include <algorithm>
#include <cctype>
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

bool looksLikeImdbId(const std::string& id) {
    if (id.size() < 4 || id.compare(0, 2, "tt") != 0) return false;
    for (size_t i = 2; i < id.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(id[i]))) return false;
    }
    return true;
}

std::string stringOf(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

bool intOf(const json& obj, const char* key, int& out) {
    auto it = obj.find(key);
    if (it == obj.end()) return false;
    if (it->is_number_integer()) {
        out = it->get<int>();
        return true;
    }
    if (it->is_number_unsigned()) {
        out = static_cast<int>(it->get<unsigned int>());
        return true;
    }
    return false;
}

long long epochOf(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end()) return 0;
    if (it->is_number_integer()) return it->get<long long>();
    if (it->is_number_unsigned()) return static_cast<long long>(it->get<unsigned long long>());
    if (it->is_number_float()) return static_cast<long long>(it->get<double>());
    return 0;
}

bool newerFirst(const AnimeMatchEntry& a, const AnimeMatchEntry& b) {
    if (a.savedAt != b.savedAt) return a.savedAt > b.savedAt;
    return a.anilistId < b.anilistId;
}

}  // namespace

bool AnimeMatchStore::load(const std::string& path) {
    entries_.clear();
    if (path.empty()) return false;

    std::string text;
    if (!readWholeFile(path, text)) {
        applog::info("animematch", "no saved anime matches at " + path + " (starting empty)");
        return false;
    }
    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        applog::warn("animematch", "anime matches file is not valid JSON, starting empty: " + path);
        return false;
    }
    auto arrIt = root.find("matches");
    if (arrIt == root.end() || !arrIt->is_array()) {
        applog::warn("animematch", "anime matches file has no matches list, starting empty: " + path);
        return false;
    }

    std::vector<AnimeMatchEntry> parsed;
    parsed.reserve(arrIt->size());
    for (const json& obj : *arrIt) {
        if (!obj.is_object()) continue;
        AnimeMatchEntry e;
        if (!intOf(obj, "anilistId", e.anilistId) || e.anilistId <= 0) continue;
        e.imdbId = stringOf(obj, "imdbId");
        if (!looksLikeImdbId(e.imdbId)) continue;
        e.type = stringOf(obj, "type") == "movie" ? "movie" : "series";
        e.name = stringOf(obj, "name");
        e.poster = stringOf(obj, "poster");
        e.releaseInfo = stringOf(obj, "releaseInfo");
        e.description = stringOf(obj, "description");
        e.savedAt = epochOf(obj, "savedAt");

        bool replaced = false;
        for (AnimeMatchEntry& existing : parsed) {
            if (existing.anilistId != e.anilistId) continue;
            if (existing.savedAt <= e.savedAt) existing = std::move(e);
            replaced = true;
            break;
        }
        if (!replaced) parsed.push_back(std::move(e));
    }

    entries_ = std::move(parsed);
    capToNewest();
    applog::info("animematch", "loaded " + std::to_string(entries_.size()) + " saved matches from " + path);
    return true;
}

bool AnimeMatchStore::save(const std::string& path) const {
    if (path.empty()) {
        applog::warn("animematch", "save failed: empty path");
        return false;
    }

    json matches = json::array();
    for (const AnimeMatchEntry& e : entries_) {
        json o;
        o["anilistId"] = e.anilistId;
        o["imdbId"] = e.imdbId;
        o["type"] = e.type;
        o["name"] = e.name;
        o["poster"] = e.poster;
        o["releaseInfo"] = e.releaseInfo;
        o["description"] = e.description;
        o["savedAt"] = e.savedAt;
        matches.push_back(std::move(o));
    }
    json root;
    root["version"] = 1;
    root["matches"] = std::move(matches);

    const std::string tmp = path + ".tmp";
    if (!writeWholeFile(tmp, root.dump())) {
        std::remove(tmp.c_str());
        applog::warn("animematch", "could not write " + tmp);
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // POSIX rename() replaces the target, but the Switch SD filesystem and the Windows
        // CRT rename() refuse to rename onto an existing file: remove the old file first.
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) {
            applog::info("animematch", "saved " + std::to_string(entries_.size()) + " matches to " + path);
            return true;
        }
        std::remove(tmp.c_str());
        applog::warn("animematch", "could not replace " + path);
        return false;
    }
    applog::info("animematch", "saved " + std::to_string(entries_.size()) + " matches to " + path);
    return true;
}

bool AnimeMatchStore::set(int anilistId, const MediaItem& item, long long nowEpochSeconds) {
    if (anilistId <= 0 || !looksLikeImdbId(item.id)) return false;
    AnimeMatchEntry e;
    e.anilistId = anilistId;
    e.imdbId = item.id;
    e.type = item.type == "movie" ? "movie" : "series";
    e.name = item.name;
    e.poster = item.poster;
    e.releaseInfo = item.releaseInfo;
    e.description = item.description;
    e.savedAt = nowEpochSeconds;
    for (AnimeMatchEntry& existing : entries_) {
        if (existing.anilistId != e.anilistId) continue;
        existing = std::move(e);
        applog::info("animematch", "updated AniList " + std::to_string(anilistId) + " -> " + existing.imdbId);
        return true;
    }
    applog::info("animematch", "added AniList " + std::to_string(anilistId) + " -> " + e.imdbId);
    entries_.push_back(std::move(e));
    capToNewest();
    return true;
}

bool AnimeMatchStore::remove(int anilistId) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].anilistId != anilistId) continue;
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
    }
    return false;
}

const AnimeMatchEntry* AnimeMatchStore::get(int anilistId) const {
    if (anilistId <= 0) return nullptr;
    for (const AnimeMatchEntry& e : entries_) {
        if (e.anilistId == anilistId) return &e;
    }
    return nullptr;
}

void AnimeMatchStore::capToNewest() {
    if (entries_.size() <= kMaxEntries) return;
    std::stable_sort(entries_.begin(), entries_.end(), newerFirst);
    entries_.resize(kMaxEntries);
}
