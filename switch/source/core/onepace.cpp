// One Pace through the two bundled One Pace Stremio addons. See onepace.h.
#include "onepace.h"

#include "addons.h"
#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>

namespace {

using nlohmann::json;

std::string strField(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

// Integer field: JSON numbers or a numeric string. ok is false when the field is absent or
// is not a number.
int intField(const json& obj, const char* key, bool& ok) {
    ok = false;
    if (!obj.is_object()) return 0;
    auto it = obj.find(key);
    if (it == obj.end()) return 0;
    if (it->is_number_integer()) {
        ok = true;
        return it->get<int>();
    }
    if (it->is_number_unsigned()) {
        ok = true;
        return static_cast<int>(it->get<unsigned int>());
    }
    if (it->is_number_float()) {
        ok = true;
        return static_cast<int>(it->get<double>());
    }
    if (it->is_string()) {
        const std::string s = strutil::trim(it->get<std::string>());
        if (s.empty()) return 0;
        char* end = nullptr;
        long v = std::strtol(s.c_str(), &end, 10);
        if (end == s.c_str() || (end != nullptr && *end != '\0')) return 0;
        ok = true;
        return static_cast<int>(v);
    }
    return 0;
}

// One Pace video-id prefix -> arc name (the same table as the Android app). Source One's
// meta has no season names, so the arc comes from the first video id of the season.
std::string arcNameForVideoId(const std::string& videoId) {
    const std::string prefix = strutil::toUpper(videoId.substr(0, videoId.find('_')));
    static const struct {
        const char* prefix;
        const char* name;
    } kArcs[] = {
        {"RO", "Romance Dawn"},        {"OR", "Orange Town"},           {"SY", "Syrup Village"},
        {"GA", "Gaimon"},              {"BA", "Baratie"},               {"AR", "Arlong Park"},
        {"LO", "Loguetown"},           {"RM", "Reverse Mountain"},      {"WH", "Whisky Peak"},
        {"LI", "Little Garden"},       {"DI", "Drum Island"},           {"AL", "Arabasta"},
        {"JA", "Jaya"},                {"SK", "Skypiea"},               {"LR", "Long Ring Long Land"},
        {"WS", "Water Seven"},         {"EN", "Enies Lobby"},           {"PEN", "Post-Enies Lobby"},
        {"TB", "Thriller Bark"},       {"SAB", "Sabaody Archipelago"},  {"AM", "Amazon Lily"},
        {"IM", "Impel Down"},          {"MA", "Marineford"},            {"PW", "Post-War"},
        {"RTS", "Return to Sabaody"},  {"FI", "Fish-Man Island"},       {"PH", "Punk Hazard"},
        {"DR", "Dressrosa"},           {"ZO", "Zou"},                   {"WC", "Whole Cake Island"},
        {"REV", "Reverie"},            {"WA", "Wano"},                  {"EH", "Egghead"},
    };
    for (const auto& arc : kArcs) {
        if (prefix == arc.prefix) return arc.name;
    }
    return std::string();
}

// Base URL up to and including the last '/' of a manifest URL.
std::string baseOf(const std::string& url) {
    const size_t slash = url.rfind('/');
    return slash == std::string::npos ? url + "/" : url.substr(0, slash + 1);
}

// Base URL of the first manifest URL containing needle, or "" when none does.
std::string baseForNeedle(const std::vector<std::string>& urls, const char* needle) {
    for (const std::string& u : urls) {
        if (strutil::contains(strutil::toLower(u), needle)) return baseOf(u);
    }
    return std::string();
}

std::mutex gAddonUrlsMutex;
std::vector<std::string> gAddonUrls;  // active add-on list; empty = builtinAddonUrls()

}  // namespace

bool isOnePaceId(const std::string& id) {
    return id.size() > 3 && id.compare(0, 3, "pp_") == 0;
}

bool isOnePaceAddonUrl(const std::string& manifestUrl) {
    const std::string lower = strutil::toLower(manifestUrl);
    return strutil::contains(lower, "onepacestremio") || strutil::contains(lower, "onepace.e6ip.com");
}

const std::vector<std::string>& onePaceManifestUrls() {
    static const std::vector<std::string> urls = {
        "https://fedew04.github.io/OnePaceStremio/manifest.json",
        "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json",
    };
    return urls;
}

void ensureOnePaceManifestUrls(std::vector<std::string>& manifestUrls) {
    const std::vector<std::string>& canonical = onePaceManifestUrls();
    for (size_t k = 0; k < canonical.size(); ++k) {
        const char* needle = k == 0 ? "onepacestremio" : "onepace.e6ip.com";
        bool replaced = false;
        for (size_t i = 0; i < manifestUrls.size();) {
            if (!strutil::contains(strutil::toLower(manifestUrls[i]), needle)) {
                ++i;
                continue;
            }
            if (!replaced) {
                if (manifestUrls[i] != canonical[k]) manifestUrls[i] = canonical[k];
                replaced = true;
                ++i;
            } else {
                manifestUrls.erase(manifestUrls.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
        if (!replaced) manifestUrls.push_back(canonical[k]);
    }
}

void setOnePaceAddonUrls(const std::vector<std::string>& manifestUrls) {
    std::lock_guard<std::mutex> lk(gAddonUrlsMutex);
    gAddonUrls = manifestUrls;
}

std::vector<OnePaceSource> onePaceSources() {
    std::vector<std::string> urls;
    {
        std::lock_guard<std::mutex> lk(gAddonUrlsMutex);
        urls = gAddonUrls;
    }
    if (urls.empty()) urls = builtinAddonUrls();
    // A list that misses one of the bundled One Pace add-ons still uses its canonical URL.
    std::string sourceOne = baseForNeedle(urls, "onepacestremio");
    std::string sourceTwo = baseForNeedle(urls, "onepace.e6ip.com");
    if (sourceOne.empty()) sourceOne = baseOf(onePaceManifestUrls()[0]);
    if (sourceTwo.empty()) sourceTwo = baseOf(onePaceManifestUrls()[1]);
    return {
        {"One Pace Source One", "Source One", sourceOne, "series", "seriesCatalog"},
        {"One Pace Source Two (P2P)", "Source Two (P2P)", sourceTwo, "anime", "seriesCatalog"},
    };
}

std::string onePaceBaseUrlFor(const std::string& id) {
    if (!isOnePaceId(id)) return std::string();
    const std::vector<OnePaceSource> sources = onePaceSources();
    if (id == "pp_onepace" && !sources.empty()) return sources[0].baseUrl;
    return sources.size() > 1 ? sources[1].baseUrl : std::string();
}

std::string cleanAddonTitle(const std::string& raw) {
    std::string title = strutil::trim(raw);
    static const char* const kMarkers[] = {"OUTDATED - CHECK DESCRIPTION -", "OUTDATED -"};
    for (const char* marker : kMarkers) {
        const std::string m = marker;
        if (title.size() >= m.size() &&
            strutil::toLower(title.substr(0, m.size())) == strutil::toLower(m)) {
            title = strutil::trim(title.substr(m.size()));
            break;
        }
    }
    return title.empty() ? raw : title;
}

std::vector<OnePaceTitle> parseOnePaceCatalog(const std::string& body, const OnePaceSource& source) {
    std::vector<OnePaceTitle> out;
    if (body.empty()) return out;
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;
    auto metas = root.find("metas");
    if (metas == root.end() || !metas->is_array()) return out;
    for (const json& m : *metas) {
        if (!m.is_object()) continue;
        const std::string id = strutil::trim(strField(m, "id"));
        const std::string rawName = strutil::trim(strField(m, "name"));
        if (id.empty() || rawName.empty()) continue;
        OnePaceTitle t;
        t.item.id = id;
        t.item.type = "series";
        t.item.name = cleanAddonTitle(rawName) + " - " + source.shortLabel;
        t.item.poster = strField(m, "poster");
        t.item.releaseInfo = source.shortLabel;
        t.item.imdbRating = strField(m, "imdbRating");
        t.item.description = cleanAddonDescription(strField(m, "description"));
        t.addonName = source.label;
        t.baseUrl = source.baseUrl;
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<OnePaceTitle> fetchOnePaceTitles(HttpClient& http) {
    std::vector<OnePaceTitle> out;
    for (const OnePaceSource& s : onePaceSources()) {
        if (s.baseUrl.empty()) continue;
        const std::string url = s.baseUrl + "catalog/" + s.catalogType + "/" + s.catalogId + ".json";
        const HttpResponse r = http.get(url, {}, 15000);
        if (r.code < 200 || r.code >= 300 || r.body.empty()) {
            applog::warn("onepace", "catalogue failed: " + describeHttp(r) + " " + url);
            continue;
        }
        std::vector<OnePaceTitle> titles = parseOnePaceCatalog(r.body, s);
        applog::info("onepace", "catalogue " + s.label + ": " + std::to_string(titles.size()) + " titles");
        for (OnePaceTitle& t : titles) out.push_back(std::move(t));
    }
    return out;
}

std::vector<OnePaceTitle> searchOnePaceTitles(const std::vector<OnePaceTitle>& titles, const std::string& query) {
    const std::string q = strutil::toLower(strutil::trim(query));
    if (q.empty()) return titles;
    std::vector<OnePaceTitle> out;
    for (const OnePaceTitle& t : titles) {
        if (strutil::toLower(t.item.name).find(q) != std::string::npos ||
            strutil::toLower(t.addonName).find(q) != std::string::npos) {
            out.push_back(t);
        }
    }
    return out;
}

bool parseOnePaceMeta(const std::string& body, OnePaceMeta& out) {
    out = OnePaceMeta();
    if (body.empty()) return false;
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;
    auto metaIt = root.find("meta");
    if (metaIt == root.end() || !metaIt->is_object()) return false;
    const json& meta = *metaIt;

    OnePaceMeta parsed;
    parsed.id = strutil::trim(strField(meta, "id"));
    if (parsed.id.empty()) return false;
    parsed.name = cleanAddonTitle(strField(meta, "name"));
    parsed.poster = strField(meta, "poster");
    parsed.description = cleanAddonDescription(strField(meta, "description"));

    // Arc names from the add-on ("seasons": [{"season": 1, "name": "Romance Dawn"}]).
    std::vector<std::pair<int, std::string>> names;
    auto seasonsIt = meta.find("seasons");
    if (seasonsIt != meta.end() && seasonsIt->is_array()) {
        for (const json& s : *seasonsIt) {
            if (!s.is_object()) continue;
            bool okSeason = false;
            const int number = intField(s, "season", okSeason);
            const std::string name = strutil::trim(strField(s, "name"));
            if (okSeason && !name.empty()) names.push_back({number, name});
        }
    }

    auto videosIt = meta.find("videos");
    if (videosIt != meta.end() && videosIt->is_array()) {
        for (const json& v : *videosIt) {
            if (!v.is_object()) continue;
            const std::string vid = strutil::trim(strField(v, "id"));
            if (vid.empty()) continue;
            bool okSeason = false;
            const int season = intField(v, "season", okSeason);
            bool okEp = false;
            int ep = intField(v, "episode", okEp);
            if (!okEp || ep <= 0) ep = static_cast<int>(parsed.episodes.size()) + 1;
            Episode e;
            e.id = vid;
            e.season = okSeason ? season : 1;
            e.episode = ep;
            e.name = strutil::trim(strField(v, "title"));
            if (e.name.empty()) e.name = strutil::trim(strField(v, "name"));
            e.overview = strField(v, "overview");
            if (e.overview.empty()) e.overview = strField(v, "description");
            e.released = strField(v, "released");
            parsed.episodes.push_back(std::move(e));
        }
    }

    std::stable_sort(parsed.episodes.begin(), parsed.episodes.end(), [](const Episode& a, const Episode& b) {
        if (a.season != b.season) return a.season < b.season;
        return a.episode < b.episode;
    });

    // Season names: the add-on's list first, else the arc table from the first video id of
    // the season, else "Specials" / "Season N".
    std::vector<int> seen;
    for (const Episode& e : parsed.episodes) {
        if (std::find(seen.begin(), seen.end(), e.season) != seen.end()) continue;
        seen.push_back(e.season);
        std::string name;
        for (const auto& kv : names) {
            if (kv.first == e.season && !kv.second.empty()) {
                name = kv.second;
                break;
            }
        }
        if (name.empty()) name = arcNameForVideoId(e.id);
        if (name.empty()) name = e.season == 0 ? "Specials" : ("Season " + std::to_string(e.season));
        parsed.seasonNames.push_back({e.season, name});
    }
    std::sort(parsed.seasonNames.begin(), parsed.seasonNames.end(),
              [](const std::pair<int, std::string>& a, const std::pair<int, std::string>& b) {
                  return a.first < b.first;
              });

    parsed.valid = true;
    out = std::move(parsed);
    return true;
}

OnePaceMeta fetchOnePaceMeta(HttpClient& http, const std::string& baseUrl, const std::string& id) {
    OnePaceMeta out;
    if (baseUrl.empty() || id.empty()) return out;
    const std::string url = baseUrl + "meta/series/" + strutil::urlEncode(id) + ".json";
    const HttpResponse r = http.get(url, {}, 20000);
    if (r.code < 200 || r.code >= 300 || r.body.empty()) {
        applog::warn("onepace", "meta failed: " + describeHttp(r) + " " + url);
        return out;
    }
    if (!parseOnePaceMeta(r.body, out)) {
        applog::warn("onepace", "meta failed: invalid JSON " + url);
        return out;
    }
    applog::info("onepace", "meta " + out.id + ": " + std::to_string(out.episodes.size()) + " episodes, " +
                                std::to_string(out.seasonNames.size()) + " seasons");
    return out;
}

std::string onePaceVideoId(const OnePaceMeta& meta, int season, int episode) {
    for (const Episode& e : meta.episodes) {
        if (e.season == season && e.episode == episode) return e.id;
    }
    return std::string();
}
