// Cinemeta catalogues, search, and episode lists. See cinemeta.h.
#include "cinemeta.h"

#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace {

const char* const kBase = "https://v3-cinemeta.strem.io";

// String field: strings as-is, numbers rendered as text (e.g. imdbRating 8.4 -> "8.4").
std::string jsonString(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return "";
    auto it = obj.find(key);
    if (it == obj.end()) return "";
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<long long>());
    if (it->is_number_unsigned()) return std::to_string(it->get<unsigned long long>());
    if (it->is_number_float()) return it->dump();
    return "";
}

// Integer field. Missing, null, or non-numeric values return false.
bool jsonInt(const nlohmann::json& obj, const char* key, int& out) {
    if (!obj.is_object()) return false;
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
    if (it->is_number_float()) {
        out = static_cast<int>(it->get<double>());
        return true;
    }
    if (it->is_string()) {
        std::string s = strutil::trim(it->get<std::string>());
        if (s.empty()) return false;
        char* end = nullptr;
        long v = std::strtol(s.c_str(), &end, 10);
        if (end == s.c_str() || (end != nullptr && *end != '\0')) return false;
        out = static_cast<int>(v);
        return true;
    }
    return false;
}

}  // namespace

std::vector<MediaItem> parseCatalogResponse(const std::string& json) {
    std::vector<MediaItem> out;
    if (json.empty()) return out;

    nlohmann::json root = nlohmann::json::parse(json, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;

    auto metas = root.find("metas");
    if (metas == root.end() || !metas->is_array()) return out;

    for (const auto& m : *metas) {
        if (!m.is_object()) continue;
        MediaItem item;
        item.id = strutil::trim(jsonString(m, "id"));
        item.name = strutil::trim(jsonString(m, "name"));
        if (item.id.empty() || item.name.empty()) continue;
        item.type = jsonString(m, "type");
        item.poster = jsonString(m, "poster");
        item.releaseInfo = jsonString(m, "releaseInfo");
        item.imdbRating = jsonString(m, "imdbRating");
        item.description = jsonString(m, "description");
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<MediaItem> fetchCatalog(HttpClient& http,
                                    const std::string& type,
                                    const std::string& catalogId,
                                    const std::string& searchQuery) {
    std::string q = strutil::trim(searchQuery);
    std::string url = std::string(kBase) + "/catalog/" + type + "/" + catalogId;
    if (!q.empty()) url += "/search=" + strutil::urlEncode(q);
    url += ".json";

    HttpResponse r = http.get(url, {}, 8000);
    if (r.code < 200 || r.code > 299) {
        applog::warn("cinemeta", "catalog " + type + " failed: " + describeHttp(r) + " " + url);
        return {};
    }
    std::vector<MediaItem> items = parseCatalogResponse(r.body);
    applog::info("cinemeta", "catalog " + type + (q.empty() ? "" : " (search)") + ": " +
                                 std::to_string(items.size()) + " items");
    return items;
}

std::vector<MediaItem> fetchCatalogGenre(HttpClient& http,
                                         const std::string& type,
                                         const std::string& catalogId,
                                         const std::string& genre) {
    const std::string g = strutil::trim(genre);
    std::string url = std::string(kBase) + "/catalog/" + type + "/" + catalogId;
    if (!g.empty()) url += "/genre=" + strutil::urlEncode(g);
    url += ".json";

    HttpResponse r = http.get(url, {}, 8000);
    if (r.code < 200 || r.code > 299) {
        applog::warn("cinemeta", "catalog " + type + " failed: " + describeHttp(r) + " " + url);
        return {};
    }
    std::vector<MediaItem> items = parseCatalogResponse(r.body);
    applog::info("cinemeta", "catalog " + type + " (" + g + "): " + std::to_string(items.size()) +
                                 " items");
    return items;
}

std::vector<Episode> parseMetaVideos(const std::string& json) {
    std::vector<Episode> out;
    if (json.empty()) return out;

    nlohmann::json root = nlohmann::json::parse(json, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;

    auto meta = root.find("meta");
    if (meta == root.end() || !meta->is_object()) return out;
    auto videos = meta->find("videos");
    if (videos == meta->end() || !videos->is_array()) return out;

    for (const auto& v : *videos) {
        if (!v.is_object()) continue;
        int season = 0;
        int episode = 0;
        if (!jsonInt(v, "season", season)) continue;
        if (!jsonInt(v, "episode", episode)) continue;
        if (season < 0 || episode <= 0) continue;

        Episode e;
        e.season = season;
        e.episode = episode;
        e.id = strutil::trim(jsonString(v, "id"));
        e.name = strutil::trim(jsonString(v, "name"));
        if (e.name.empty()) e.name = strutil::trim(jsonString(v, "title"));
        e.overview = jsonString(v, "overview");
        e.released = jsonString(v, "released");
        out.push_back(std::move(e));
    }

    std::stable_sort(out.begin(), out.end(), [](const Episode& a, const Episode& b) {
        if (a.season != b.season) return a.season < b.season;
        return a.episode < b.episode;
    });

    // One entry per season+episode; the first one in the addon's order wins.
    std::vector<Episode> unique;
    unique.reserve(out.size());
    for (const auto& e : out) {
        if (!unique.empty() && unique.back().season == e.season && unique.back().episode == e.episode) {
            continue;
        }
        unique.push_back(e);
    }
    return unique;
}

std::vector<Episode> fetchEpisodes(HttpClient& http, const std::string& id) {
    std::string url = std::string(kBase) + "/meta/series/" + strutil::urlEncode(id) + ".json";
    HttpResponse r = http.get(url, {}, 8000);
    if (r.code < 200 || r.code > 299) {
        applog::warn("cinemeta", "episodes of " + id + " failed: " + describeHttp(r) + " " + url);
        return {};
    }
    std::vector<Episode> episodes = parseMetaVideos(r.body);
    applog::info("cinemeta", "episodes of " + id + ": " + std::to_string(episodes.size()));
    return episodes;
}
