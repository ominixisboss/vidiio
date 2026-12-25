// Favorites ("My List") store: JSON persistence with an atomic save.
#include "favorites.h"

#include "json.hpp"
#include "log.h"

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

std::string stringOf(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

void epochOf(const json& obj, long long& out) {
    auto it = obj.find("addedAt");
    if (it == obj.end()) return;
    if (it->is_number_integer()) {
        out = it->get<long long>();
    } else if (it->is_number_unsigned()) {
        out = static_cast<long long>(it->get<unsigned long long>());
    } else if (it->is_number_float()) {
        out = static_cast<long long>(it->get<double>());
    }
}

bool newerFirst(const FavoriteEntry& a, const FavoriteEntry& b) {
    if (a.addedAt != b.addedAt) return a.addedAt > b.addedAt;
    return a.id < b.id;
}

}  // namespace

bool FavoriteStore::load(const std::string& path) {
    entries_.clear();
    if (path.empty()) return false;

    std::string text;
    if (!readWholeFile(path, text)) {
        applog::info("favorites", "no saved list at " + path + " (starting empty)");
        return false;
    }

    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        applog::warn("favorites", "favorites file is not valid JSON, starting empty: " + path);
        return false;
    }
    auto arrIt = root.find("entries");
    if (arrIt == root.end() || !arrIt->is_array()) {
        applog::warn("favorites", "favorites file has no entries list, starting empty: " + path);
        return false;
    }

    std::vector<FavoriteEntry> parsed;
    parsed.reserve(arrIt->size());
    for (const json& obj : *arrIt) {
        if (!obj.is_object()) continue;
        auto idIt = obj.find("id");
        if (idIt == obj.end() || !idIt->is_string()) continue;

        FavoriteEntry e;
        e.id = idIt->get<std::string>();
        if (e.id.empty()) continue;
        e.type = stringOf(obj, "type");
        e.name = stringOf(obj, "name");
        e.poster = stringOf(obj, "poster");
        e.releaseInfo = stringOf(obj, "releaseInfo");
        e.imdbRating = stringOf(obj, "imdbRating");
        e.description = stringOf(obj, "description");
        epochOf(obj, e.addedAt);

        bool replaced = false;
        for (FavoriteEntry& existing : parsed) {
            if (existing.id != e.id) continue;
            if (existing.addedAt <= e.addedAt) existing = std::move(e);
            replaced = true;
            break;
        }
        if (!replaced) parsed.push_back(std::move(e));
    }

    entries_ = std::move(parsed);
    std::stable_sort(entries_.begin(), entries_.end(), newerFirst);
    if (entries_.size() > kMaxEntries) entries_.resize(kMaxEntries);
    applog::info("favorites", "loaded " + std::to_string(entries_.size()) + " titles from " + path);
    return true;
}

bool FavoriteStore::save(const std::string& path) const {
    if (path.empty()) {
        applog::warn("favorites", "save failed: empty path");
        return false;
    }

    std::vector<const FavoriteEntry*> ordered;
    ordered.reserve(entries_.size());
    for (const FavoriteEntry& e : entries_) ordered.push_back(&e);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const FavoriteEntry* a, const FavoriteEntry* b) { return newerFirst(*a, *b); });

    json entries = json::array();
    for (const FavoriteEntry* e : ordered) {
        json o;
        o["id"] = e->id;
        o["type"] = e->type;
        o["name"] = e->name;
        o["poster"] = e->poster;
        o["releaseInfo"] = e->releaseInfo;
        o["imdbRating"] = e->imdbRating;
        o["description"] = e->description;
        o["addedAt"] = e->addedAt;
        entries.push_back(std::move(o));
    }
    json root;
    root["version"] = 1;
    root["entries"] = std::move(entries);
    const std::string data = root.dump();

    const std::string tmp = path + ".tmp";
    if (!writeWholeFile(tmp, data)) {
        std::remove(tmp.c_str());
        applog::warn("favorites", "could not write " + tmp);
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // POSIX rename() replaces the target, but the Switch SD filesystem and the Windows
        // CRT rename() refuse to rename onto an existing file: remove the old file first.
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) {
            applog::info("favorites", "saved " + std::to_string(entries_.size()) + " titles to " + path);
            return true;
        }
        std::remove(tmp.c_str());
        applog::warn("favorites", "could not replace " + path);
        return false;
    }
    applog::info("favorites", "saved " + std::to_string(entries_.size()) + " titles to " + path);
    return true;
}

bool FavoriteStore::add(const FavoriteEntry& item, long long nowEpochSeconds) {
    if (item.id.empty()) return false;
    FavoriteEntry e = item;
    if (e.addedAt == 0) e.addedAt = nowEpochSeconds;
    for (FavoriteEntry& existing : entries_) {
        if (existing.id != e.id) continue;
        existing = std::move(e);
        existing.addedAt = nowEpochSeconds;
        capToNewest();
        applog::info("favorites", "updated \"" + (existing.name.empty() ? existing.id : existing.name) + "\"");
        return true;
    }
    const std::string label = e.name.empty() ? e.id : e.name;
    entries_.push_back(std::move(e));
    capToNewest();
    applog::info("favorites", "added \"" + label + "\"");
    return true;
}

bool FavoriteStore::remove(const std::string& id) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id != id) continue;
        applog::info("favorites", "removed \"" +
                                       (entries_[i].name.empty() ? entries_[i].id : entries_[i].name) + "\"");
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
    }
    return false;
}

bool FavoriteStore::has(const std::string& id) const {
    return get(id) != nullptr;
}

const FavoriteEntry* FavoriteStore::get(const std::string& id) const {
    if (id.empty()) return nullptr;
    for (const FavoriteEntry& e : entries_) {
        if (e.id == id) return &e;
    }
    return nullptr;
}

std::vector<FavoriteEntry> FavoriteStore::recent() const {
    std::vector<FavoriteEntry> out = entries_;
    std::stable_sort(out.begin(), out.end(), newerFirst);
    return out;
}

void FavoriteStore::capToNewest() {
    if (entries_.size() <= kMaxEntries) return;
    std::stable_sort(entries_.begin(), entries_.end(), newerFirst);
    entries_.resize(kMaxEntries);
}
