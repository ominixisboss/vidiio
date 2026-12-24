// Watch progress store: JSON persistence with an atomic save, plus the Android save rules.
#include "progress.h"

#include "json.hpp"
#include "log.h"

#include <algorithm>
#include <cmath>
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

bool numberOf(const json& obj, const char* key, double& out) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_number()) return false;
    const double v = it->get<double>();
    if (!std::isfinite(v)) return false;
    out = v;
    return true;
}

bool epochOf(const json& v, long long& out) {
    if (v.is_number_integer()) {
        out = v.get<long long>();
        return true;
    }
    if (v.is_number_unsigned()) {
        out = static_cast<long long>(v.get<unsigned long long>());
        return true;
    }
    if (v.is_number_float()) {
        const double d = v.get<double>();
        if (!std::isfinite(d)) return false;
        out = static_cast<long long>(d);
        return true;
    }
    return false;
}

bool newerFirst(const ProgressEntry& a, const ProgressEntry& b) {
    if (a.updatedAt != b.updatedAt) return a.updatedAt > b.updatedAt;
    return a.key < b.key;
}

}  // namespace

std::string ProgressStore::episodeKey(const std::string& seriesId, int season, int episode) {
    return seriesId + ":" + std::to_string(season) + ":" + std::to_string(episode);
}

bool ProgressStore::load(const std::string& path) {
    entries_.clear();
    if (path.empty()) return false;

    std::string text;
    if (!readWholeFile(path, text)) {
        applog::info("progress", "no saved progress at " + path + " (starting empty)");
        return false;
    }

    const json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        applog::warn("progress", "progress file is not valid JSON, starting empty: " + path);
        return false;
    }
    auto arrIt = root.find("entries");
    if (arrIt == root.end() || !arrIt->is_array()) {
        applog::warn("progress", "progress file has no entries list, starting empty: " + path);
        return false;
    }

    // Duplicate keys can only come from a hand-edited file; the newest copy wins.
    std::vector<ProgressEntry> parsed;
    parsed.reserve(arrIt->size());
    for (const json& obj : *arrIt) {
        if (!obj.is_object()) continue;
        auto keyIt = obj.find("key");
        if (keyIt == obj.end() || !keyIt->is_string()) continue;

        ProgressEntry e;
        e.key = keyIt->get<std::string>();
        if (e.key.empty()) continue;
        auto titleIt = obj.find("title");
        if (titleIt != obj.end() && titleIt->is_string()) e.title = titleIt->get<std::string>();
        if (!numberOf(obj, "positionSec", e.positionSec)) continue;
        if (!numberOf(obj, "durationSec", e.durationSec)) continue;
        if (e.durationSec <= 0.0 || e.positionSec < 0.0) continue;
        // Finished titles never belong in Continue Watching.
        if (e.positionSec / e.durationSec > kCompleteFraction) continue;
        auto updIt = obj.find("updatedAt");
        if (updIt != obj.end()) epochOf(*updIt, e.updatedAt);

        bool replaced = false;
        for (ProgressEntry& existing : parsed) {
            if (existing.key != e.key) continue;
            if (existing.updatedAt <= e.updatedAt) existing = std::move(e);
            replaced = true;
            break;
        }
        if (!replaced) parsed.push_back(std::move(e));
    }

    entries_ = std::move(parsed);
    std::stable_sort(entries_.begin(), entries_.end(), newerFirst);
    if (entries_.size() > kMaxEntries) entries_.resize(kMaxEntries);
    applog::info("progress", "loaded " + std::to_string(entries_.size()) + " entries from " + path);
    return true;
}

bool ProgressStore::save(const std::string& path) const {
    if (path.empty()) {
        applog::warn("progress", "save failed: empty path");
        return false;
    }

    std::vector<const ProgressEntry*> ordered;
    ordered.reserve(entries_.size());
    for (const ProgressEntry& e : entries_) ordered.push_back(&e);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const ProgressEntry* a, const ProgressEntry* b) { return newerFirst(*a, *b); });

    json entries = json::array();
    for (const ProgressEntry* e : ordered) {
        json o;
        o["key"] = e->key;
        o["title"] = e->title;
        o["positionSec"] = e->positionSec;
        o["durationSec"] = e->durationSec;
        o["updatedAt"] = e->updatedAt;
        entries.push_back(std::move(o));
    }
    json root;
    root["version"] = 1;
    root["entries"] = std::move(entries);
    const std::string data = root.dump();

    const std::string tmp = path + ".tmp";
    if (!writeWholeFile(tmp, data)) {
        std::remove(tmp.c_str());
        applog::warn("progress", "could not write " + tmp);
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // POSIX rename() replaces the target, but the Switch SD filesystem and the Windows
        // CRT rename() refuse to rename onto an existing file: remove the old file first.
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) {
            applog::info("progress", "saved " + std::to_string(entries_.size()) + " entries to " + path);
            return true;
        }
        std::remove(tmp.c_str());
        applog::warn("progress", "could not replace " + path);
        return false;
    }
    applog::info("progress", "saved " + std::to_string(entries_.size()) + " entries to " + path);
    return true;
}

void ProgressStore::update(const std::string& key,
                           const std::string& title,
                           double positionSec,
                           double durationSec,
                           long long nowEpochSeconds) {
    if (key.empty()) return;
    if (!std::isfinite(durationSec) || durationSec <= 0.0) return;
    if (!std::isfinite(positionSec)) return;

    // Same order as WatchProgressRepository.save(): nothing under 30 s is stored (the old
    // entry, if any, stays), and past 92% the title counts as finished and is removed.
    if (positionSec < kMinPositionSec) return;
    if (positionSec / durationSec > kCompleteFraction) {
        if (removeInternal(key)) {
            applog::info("progress", "finished, removed \"" + (title.empty() ? key : title) + "\"");
        }
        return;
    }

    for (ProgressEntry& e : entries_) {
        if (e.key != key) continue;
        e.positionSec = positionSec;
        e.durationSec = durationSec;
        e.updatedAt = nowEpochSeconds;
        if (!title.empty()) e.title = title;
        return;
    }

    ProgressEntry e;
    e.key = key;
    e.title = title;
    e.positionSec = positionSec;
    e.durationSec = durationSec;
    e.updatedAt = nowEpochSeconds;
    entries_.push_back(std::move(e));
    capToNewest();
    applog::info("progress", "started tracking \"" + (title.empty() ? key : title) + "\" at " +
                                 std::to_string(static_cast<long long>(positionSec)) + " s of " +
                                 std::to_string(static_cast<long long>(durationSec)) + " s");
}

double ProgressStore::resumePosition(const std::string& key) const {
    const ProgressEntry* e = get(key);
    if (!e || e->durationSec <= 0.0) return 0.0;
    // Android only prompts above 30 s and not in the last 60 s (that one starts over).
    if (e->positionSec < kMinPositionSec) return 0.0;
    if (e->positionSec >= e->durationSec - kNearEndSec) return 0.0;
    return e->positionSec;
}

std::vector<ProgressEntry> ProgressStore::recent(size_t max) const {
    std::vector<ProgressEntry> out = entries_;
    std::stable_sort(out.begin(), out.end(), newerFirst);
    if (out.size() > max) out.resize(max);
    return out;
}

const ProgressEntry* ProgressStore::get(const std::string& key) const {
    for (const ProgressEntry& e : entries_) {
        if (e.key == key) return &e;
    }
    return nullptr;
}

void ProgressStore::remove(const std::string& key) {
    if (removeInternal(key)) applog::info("progress", "removed " + key);
}

bool ProgressStore::removeInternal(const std::string& key) {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].key != key) continue;
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
        return true;
    }
    return false;
}

void ProgressStore::capToNewest() {
    if (entries_.size() <= kMaxEntries) return;
    std::stable_sort(entries_.begin(), entries_.end(), newerFirst);
    entries_.resize(kMaxEntries);
}
