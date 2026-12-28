// Nami Catalogs through the bundled add-on URL. See nami.h.
#include "nami.h"

#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

namespace {

using nlohmann::json;

const size_t kMaxBytes = 4 * 1024 * 1024;

std::string strField(const json& obj, const char* key) {
    if (!obj.is_object()) return std::string();
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

// Integer field: JSON numbers or a numeric string. Missing or non-numeric gives 0.
int intField(const json& obj, const char* key) {
    if (!obj.is_object()) return 0;
    auto it = obj.find(key);
    if (it == obj.end()) return 0;
    if (it->is_number_integer()) return it->get<int>();
    if (it->is_number_unsigned()) return static_cast<int>(it->get<unsigned int>());
    if (it->is_number_float()) return static_cast<int>(it->get<double>());
    if (it->is_string()) {
        const std::string s = strutil::trim(it->get<std::string>());
        if (s.empty()) return 0;
        char* end = nullptr;
        const long v = std::strtol(s.c_str(), &end, 10);
        if (end == s.c_str() || (end != nullptr && *end != '\0')) return 0;
        return static_cast<int>(v);
    }
    return 0;
}

// Rating field: a number or a numeric string. Anything unusable gives 0.
double doubleField(const json& obj, const char* key) {
    if (!obj.is_object()) return 0.0;
    auto it = obj.find(key);
    if (it == obj.end()) return 0.0;
    double v = 0.0;
    if (it->is_number()) {
        v = it->get<double>();
    } else if (it->is_string()) {
        const std::string s = strutil::trim(it->get<std::string>());
        if (s.empty()) return 0.0;
        char* end = nullptr;
        v = std::strtod(s.c_str(), &end);
        if (end == s.c_str() || (end != nullptr && *end != '\0')) return 0.0;
    } else {
        return 0.0;
    }
    if (v < 0.0) return 0.0;
    if (v > 10.0) return 10.0;
    return v;
}

// First four-digit year of a releaseInfo string ("2013", "2020-2021", "1999-"), else 0.
int leadingYear(const std::string& raw) {
    for (size_t i = 0; i + 4 <= raw.size(); ++i) {
        if (raw[i] < '0' || raw[i] > '9') continue;
        if (i + 4 < raw.size() && raw[i + 4] >= '0' && raw[i + 4] <= '9') continue;
        bool digits = true;
        for (size_t k = i; k < i + 4; ++k) {
            if (raw[k] < '0' || raw[k] > '9') {
                digits = false;
                break;
            }
        }
        if (!digits) continue;
        const int y = std::atoi(raw.substr(i, 4).c_str());
        if (y >= 1900 && y <= 2100) return y;
    }
    return 0;
}

// Strip HTML tags and collapse every run of whitespace into one space, like the AniList
// descriptions on the details page.
std::string cleanText(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    bool inTag = false;
    bool pendingSpace = false;
    for (char c : raw) {
        if (c == '<') {
            inTag = true;
            pendingSpace = true;
            continue;
        }
        if (inTag) {
            if (c == '>') inTag = false;
            continue;
        }
        const unsigned char u = static_cast<unsigned char>(c);
        if (u == ' ' || u == '\t' || u == '\n' || u == '\r' || u == '\f' || u == '\v') {
            pendingSpace = true;
            continue;
        }
        if (pendingSpace && !out.empty()) out.push_back(' ');
        pendingSpace = false;
        out.push_back(c);
    }
    return strutil::trim(out);
}

// Genres list: strings joined with ", " (a plain string is kept as is).
std::string genresField(const json& obj, const char* key) {
    if (!obj.is_object()) return std::string();
    auto it = obj.find(key);
    if (it == obj.end()) return std::string();
    if (it->is_string()) return strutil::trim(it->get<std::string>());
    if (!it->is_array()) return std::string();
    std::string out;
    for (const json& g : *it) {
        if (!g.is_string()) continue;
        const std::string s = strutil::trim(g.get<std::string>());
        if (s.empty()) continue;
        if (!out.empty()) out += ", ";
        out += s;
    }
    return out;
}

// Digits starting at pos. Returns 0 when there is none or the number is too long.
int digitsAt(const std::string& s, size_t pos) {
    size_t end = pos;
    while (end < s.size() && s[end] >= '0' && s[end] <= '9') ++end;
    if (end == pos || end - pos > 8) return 0;
    const long v = std::strtol(s.substr(pos, end - pos).c_str(), nullptr, 10);
    return v > 0 ? static_cast<int>(v) : 0;
}

int idAfter(const std::string& url, const char* needle) {
    const std::string lower = strutil::toLower(url);
    const size_t at = lower.find(needle);
    if (at == std::string::npos) return 0;
    return digitsAt(lower, at + std::char_traits<char>::length(needle));
}

}  // namespace

std::string namiBaseUrl() {
    // The add-on configuration URL: base64 JSON with language english, product kitsu and
    // the 11 catalogues in namiCatalogs().
    return "https://nami-catalogs.onrender.com/"
           "eyJ2IjoyLCJsIjoiZW5nbGlzaCIsIm4iOjAsInAiOiJraXRzdSIsImMiOlsia2l0c3UtdHJlbmRpbmciLCJraXRzdS1wb3B1bGFyIiwia2l0c3UtdG9wIiwia2l0c3Utc2Vhc29uIiwia2l0c3UtdXBjb21pbmciLCJraXRzdS1tb3ZpZXMiLCJhbmltZS1wb3B1bGFyIiwiYW5pbWUtc2Vhc29uIiwiYW5pbWUtdHJlbmRpbmciLCJhbmltZS10b3AiLCJhbmltZS1tb3ZpZXMiXX0/"
           ;
}

std::string namiManifestUrl() {
    static const std::string url = namiBaseUrl() + "manifest.json";
    return url;
}

AddonManifest namiAddonManifest() {
    AddonManifest m;
    m.id = "community.nami.catalogs";
    m.name = "Nami Catalogs";
    m.description = "Anime catalogues and metadata from Kitsu with AniList, MyAnimeList and IMDb links.";
    m.version = "1.8.0";
    m.manifestUrl = namiManifestUrl();
    m.baseUrl = namiBaseUrl();
    m.types = {"series", "movie", "anime"};
    m.resources = {"catalog", "meta"};
    m.logos = {namiBaseUrl() + "logo.jpg"};
    return m;
}

bool isNamiAddonId(const std::string& id) {
    return id == "community.nami.catalogs";
}

const std::vector<NamiCatalog>& namiCatalogs() {
    static const std::vector<NamiCatalog> catalogs = {
        {"Kitsu Trending", "series", "kitsu-trending"},
        {"Kitsu Popular", "series", "kitsu-popular"},
        {"Kitsu Top Rated", "series", "kitsu-top"},
        {"Kitsu Season", "series", "kitsu-season"},
        {"Kitsu Upcoming", "series", "kitsu-upcoming"},
        {"Kitsu Movies", "movie", "kitsu-movies"},
        {"Nami Popular", "anime", "anime-popular"},
        {"Nami Seasonal", "anime", "anime-season"},
        {"Nami Trending", "anime", "anime-trending"},
        {"Nami Top Rated", "anime", "anime-top"},
        {"Nami Movies", "anime", "anime-movies"},
    };
    return catalogs;
}

int namiAnilistIdFromUrl(const std::string& url) {
    return idAfter(url, "anilist.co/anime/");
}

int namiMalIdFromUrl(const std::string& url) {
    return idAfter(url, "myanimelist.net/anime/");
}

std::string namiImdbIdFromUrl(const std::string& url) {
    const std::string lower = strutil::toLower(url);
    const char* const needle = "imdb.com/title/";
    const size_t at = lower.find(needle);
    if (at == std::string::npos) return std::string();
    const size_t pos = at + std::char_traits<char>::length(needle);
    if (pos + 2 >= lower.size() || lower[pos] != 't' || lower[pos + 1] != 't') return std::string();
    size_t end = pos + 2;
    while (end < lower.size() && lower[end] >= '0' && lower[end] <= '9') ++end;
    const size_t digits = end - (pos + 2);
    if (digits < 5 || digits > 12) return std::string();
    return "tt" + lower.substr(pos + 2, digits);
}

std::vector<NamiItem> parseNamiCatalog(const std::string& body) {
    std::vector<NamiItem> out;
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;
    auto metasIt = root.find("metas");
    if (metasIt == root.end() || !metasIt->is_array()) return out;

    for (const json& m : *metasIt) {
        if (!m.is_object()) continue;
        NamiItem item;
        item.id = strutil::trim(strField(m, "id"));
        item.name = strutil::trim(strField(m, "name"));
        if (item.id.empty() || item.name.empty()) continue;
        item.isMovie = strutil::toLower(strField(m, "type")) == "movie";
        item.poster = strField(m, "poster");
        item.background = strField(m, "background");
        item.description = cleanText(strField(m, "description"));
        item.year = leadingYear(strField(m, "releaseInfo"));
        item.rating = doubleField(m, "imdbRating");
        item.genres = genresField(m, "genres");
        out.push_back(std::move(item));
    }
    return out;
}

bool parseNamiMeta(const std::string& body, NamiMeta& out) {
    out = NamiMeta();
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;
    auto metaIt = root.find("meta");
    if (metaIt == root.end() || !metaIt->is_object()) return false;
    const json& m = *metaIt;

    NamiMeta meta;
    meta.id = strutil::trim(strField(m, "id"));
    if (meta.id.empty()) return false;
    meta.valid = true;
    meta.isMovie = strutil::toLower(strField(m, "type")) == "movie";
    meta.name = strutil::trim(strField(m, "name"));
    meta.poster = strField(m, "poster");
    meta.background = strField(m, "background");
    meta.description = cleanText(strField(m, "description"));
    meta.year = leadingYear(strField(m, "releaseInfo"));
    meta.rating = doubleField(m, "imdbRating");

    auto linksIt = m.find("links");
    if (linksIt != m.end() && linksIt->is_array()) {
        for (const json& l : *linksIt) {
            if (!l.is_object()) continue;
            NamiLink link;
            link.name = strutil::trim(strField(l, "name"));
            link.url = strutil::trim(strField(l, "url"));
            if (link.url.empty()) continue;
            if (meta.anilistId <= 0) meta.anilistId = namiAnilistIdFromUrl(link.url);
            if (meta.malId <= 0) meta.malId = namiMalIdFromUrl(link.url);
            if (meta.imdbId.empty()) meta.imdbId = namiImdbIdFromUrl(link.url);
            meta.links.push_back(std::move(link));
        }
    }

    auto videosIt = m.find("videos");
    if (videosIt != m.end() && videosIt->is_array()) {
        for (const json& v : *videosIt) {
            if (!v.is_object()) continue;
            NamiVideo video;
            video.id = strutil::trim(strField(v, "id"));
            if (video.id.empty()) continue;
            video.title = strutil::trim(strField(v, "title"));
            video.season = intField(v, "season");
            if (video.season < 1) video.season = 1;
            video.episode = intField(v, "episode");
            meta.videos.push_back(std::move(video));
        }
    }

    out = std::move(meta);
    return true;
}

std::vector<NamiItem> fetchNamiCatalog(HttpClient& http, const NamiCatalog& catalog, long timeoutMs) {
    const std::string url = namiBaseUrl() + "catalog/" + catalog.type + "/" + catalog.id + ".json";
    const HttpResponse r = http.get(url, {}, timeoutMs, kMaxBytes);
    if (r.code < 200 || r.code >= 300 || r.body.empty()) {
        applog::warn("nami", "catalogue \"" + catalog.id + "\" failed: HTTP " + std::to_string(r.code) + " " + url);
        return {};
    }
    std::vector<NamiItem> items = parseNamiCatalog(r.body);
    if (items.empty()) {
        applog::warn("nami", "catalogue \"" + catalog.id + "\": no items in the answer");
    }
    return items;
}

NamiMeta fetchNamiMeta(HttpClient& http, const std::string& id, bool isMovie, long timeoutMs) {
    const std::string url = namiBaseUrl() + "meta/" + (isMovie ? "movie" : "series") + "/" + id + ".json";
    const HttpResponse r = http.get(url, {}, timeoutMs, kMaxBytes);
    if (r.code < 200 || r.code >= 300 || r.body.empty()) {
        applog::warn("nami", "meta failed for " + id + ": HTTP " + std::to_string(r.code) + " " + url);
        return NamiMeta();
    }
    NamiMeta meta;
    if (!parseNamiMeta(r.body, meta)) {
        applog::warn("nami", "meta parse failed for " + id);
        return NamiMeta();
    }
    return meta;
}
