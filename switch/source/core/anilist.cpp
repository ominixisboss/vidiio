// AniList anime catalogues, search and resolution onto Cinemeta ids. See anilist.h.
#include "anilist.h"

#include "cinemeta.h"
#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace {

const char* const kEndpoint = "https://graphql.anilist.co";
const int kMinMatchScore = 55;
const size_t kMaxBytes = 4 * 1024 * 1024;

const char* const kMediaFields = R"GQL(
      id idMal
      title { romaji english native }
      coverImage { extraLarge large color }
      bannerImage
      description(asHtml: false)
      format status episodes duration season seasonYear
      averageScore popularity trending genres
      studios(isMain: true) { nodes { name } }
      nextAiringEpisode { episode airingAt }
      startDate { year }
      isAdult
)GQL";

const char* const kListQuery = R"GQL(query ($page: Int, $perPage: Int, $sort: [MediaSort], $season: MediaSeason, $seasonYear: Int, $status: MediaStatus, $genre: String, $minPopularity: Int) {
  Page(page: $page, perPage: $perPage) {
    pageInfo { hasNextPage }
    media(type: ANIME, isAdult: false, sort: $sort, season: $season, seasonYear: $seasonYear, status: $status, genre: $genre, popularity_greater: $minPopularity, format_in: [TV, TV_SHORT, MOVIE, ONA]) {
      __MEDIA_FIELDS__
    }
  }
})GQL";

const char* const kSearchQuery = R"GQL(query ($page: Int, $perPage: Int, $search: String) {
  Page(page: $page, perPage: $perPage) {
    pageInfo { hasNextPage }
    media(type: ANIME, isAdult: false, search: $search, sort: [SEARCH_MATCH], format_in: [TV, TV_SHORT, MOVIE, ONA, SPECIAL]) {
      __MEDIA_FIELDS__
    }
  }
})GQL";

const char* const kDetailQuery = R"GQL(query ($id: Int) {
  Media(id: $id, type: ANIME) {
    __MEDIA_FIELDS__
    siteUrl
    streamingEpisodes { title thumbnail url site }
    externalLinks { id site url type language }
  }
})GQL";

const int kMaxDetailEpisodes = 2000;
const size_t kMaxWatchLinks = 12;

std::string lowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool looksLikeHttpUrl(const std::string& u) {
    return u.compare(0, 7, "http://") == 0 || u.compare(0, 8, "https://") == 0;
}

// Episode number inside an AniList streamingEpisodes title ("Episode 12 - ...", "Ep. 3").
// Returns 0 when the title has no episode number.
int episodeNumberFromTitle(const std::string& title) {
    static const std::regex re("(^|[^A-Za-z])(episode|ep)\\.?\\s*#?\\s*([0-9]+)",
                               std::regex::ECMAScript | std::regex::icase);
    std::smatch m;
    if (!std::regex_search(title, m, re) || m.size() < 4) return 0;
    int value = 0;
    int digits = 0;
    for (char c : m[3].str()) {
        if (c < '0' || c > '9') break;
        if (++digits > 6) return 0;
        value = value * 10 + (c - '0');
    }
    return value;
}

// Add one official watch link. Empty or non-http(s) URLs are dropped, and every service
// (site name, compared without case) appears once so regional duplicates stay merged.
void addWatchLink(std::vector<AnimeWatchLink>& links,
                  const std::string& rawSite,
                  const std::string& rawUrl) {
    if (links.size() >= kMaxWatchLinks) return;
    AnimeWatchLink link;
    link.site = strutil::trim(rawSite);
    link.url = strutil::trim(rawUrl);
    if (!looksLikeHttpUrl(link.url)) return;
    if (link.site.empty()) link.site = "Official stream";
    const std::string key = lowerAscii(link.site);
    for (const AnimeWatchLink& l : links) {
        if (lowerAscii(l.site) == key || l.url == link.url) return;
    }
    links.push_back(std::move(link));
}

std::string fillFields(const char* tmpl) {
    std::string s = tmpl;
    const std::string marker = "__MEDIA_FIELDS__";
    const size_t pos = s.find(marker);
    if (pos != std::string::npos) s.replace(pos, marker.size(), kMediaFields);
    return s;
}

// String field: strings as-is, numbers rendered as text. Null/missing gives "".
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

long long jsonInt64(const nlohmann::json& obj, const char* key, long long fallback) {
    if (!obj.is_object()) return fallback;
    auto it = obj.find(key);
    if (it == obj.end()) return fallback;
    if (it->is_number_integer()) return it->get<long long>();
    if (it->is_number_unsigned()) return static_cast<long long>(it->get<unsigned long long>());
    if (it->is_number_float()) return static_cast<long long>(it->get<double>());
    return fallback;
}

bool jsonBool(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return false;
    auto it = obj.find(key);
    return it != obj.end() && it->is_boolean() && it->get<bool>();
}

const nlohmann::json* jsonObject(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return nullptr;
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_object()) return nullptr;
    return &(*it);
}

// Strip HTML tags and decode the few entities AniList descriptions use; collapse whitespace.
std::string cleanDescription(const std::string& html) {
    std::string out;
    out.reserve(html.size());
    bool inTag = false;
    for (size_t i = 0; i < html.size(); ++i) {
        const char c = html[i];
        if (c == '<') {
            if (!inTag) {
                inTag = true;
                out.push_back(' ');  // <br>, </p>, ... become a word break
            }
            continue;
        }
        if (c == '>') {
            inTag = false;
            continue;
        }
        if (inTag) continue;
        if (c == '&') {
            const size_t semi = html.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                const std::string ent = lowerAscii(html.substr(i + 1, semi - i - 1));
                std::string rep;
                if (ent == "amp") rep = "&";
                else if (ent == "lt") rep = "<";
                else if (ent == "gt") rep = ">";
                else if (ent == "quot") rep = "\"";
                else if (ent == "apos" || ent == "#39" || ent == "#039") rep = "'";
                else if (ent == "nbsp") rep = " ";
                if (!rep.empty()) {
                    out += rep;
                    i = semi;
                    continue;
                }
            }
        }
        out.push_back(c);
    }

    std::string clean;
    clean.reserve(out.size());
    bool pendingSpace = false;
    for (unsigned char c : out) {
        if (std::isspace(c)) {
            pendingSpace = !clean.empty();
            continue;
        }
        if (pendingSpace) {
            clean.push_back(' ');
            pendingSpace = false;
        }
        clean.push_back(static_cast<char>(c));
    }
    return clean;
}

bool localTime(time_t t, struct tm& out) {
#if defined(_WIN32)
    return localtime_s(&out, &t) == 0;
#else
    return localtime_r(&t, &out) != nullptr;
#endif
}

void seasonAndYear(long long unixSeconds, std::string& season, int& year) {
    time_t t = static_cast<time_t>(unixSeconds < 0 ? std::time(nullptr) : unixSeconds);
    struct tm tmValue {};
    if (!localTime(t, tmValue)) {
        season = "WINTER";
        year = 1970;
        return;
    }
    static const char* const names[] = {"WINTER", "SPRING", "SUMMER", "FALL"};
    int idx = tmValue.tm_mon / 3;
    if (idx < 0) idx = 0;
    if (idx > 3) idx = 3;
    season = names[idx];
    year = tmValue.tm_year + 1900;
}

int clampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

nlohmann::json sortArray(const char* sort) {
    nlohmann::json arr = nlohmann::json::array();
    arr.push_back(sort);
    return arr;
}

// POST a GraphQL request. HTTP errors are logged; callers treat non-2xx as empty.
HttpResponse postAnilist(HttpClient& http,
                         const std::string& what,
                         const std::string& query,
                         const nlohmann::json& variables) {
    nlohmann::json body;
    body["query"] = query;
    body["variables"] = variables;
    const std::string payload = body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);

    std::vector<Header> headers;
    headers.push_back({"Accept", "application/json"});
    headers.push_back({"User-Agent", "Vidiio/1.0 (Nintendo Switch)"});

    HttpResponse r = http.post(kEndpoint, payload, "application/json", headers, 15000, kMaxBytes);
    if (r.code < 200 || r.code > 299) {
        applog::warn("anilist", what + " failed: " + describeHttp(r));
    }
    return r;
}

// Parse one media object. Returns false when it must not be shown.
bool parseMedia(const nlohmann::json& m, AnimeItem& item) {
    if (!m.is_object()) return false;
    if (jsonBool(m, "isAdult")) return false;

    int id = 0;
    if (!jsonInt(m, "id", id) || id <= 0) return false;
    item.id = id;

    int idMal = 0;
    if (jsonInt(m, "idMal", idMal) && idMal > 0) item.idMal = idMal;

    // format == null is allowed (the query does not filter it); otherwise it must be watchable.
    std::string format;
    auto fmtIt = m.find("format");
    if (fmtIt != m.end() && fmtIt->is_string()) format = fmtIt->get<std::string>();
    if (!format.empty()) {
        static const char* const kShown[] = {"TV", "TV_SHORT", "MOVIE", "ONA", "OVA", "SPECIAL"};
        bool shown = false;
        for (const char* f : kShown) {
            if (format == f) {
                shown = true;
                break;
            }
        }
        if (!shown) return false;
    }
    item.format = format;
    item.isMovie = (format == "MOVIE");

    std::string english, romaji, native;
    if (const nlohmann::json* title = jsonObject(m, "title")) {
        english = strutil::trim(jsonString(*title, "english"));
        romaji = strutil::trim(jsonString(*title, "romaji"));
        native = strutil::trim(jsonString(*title, "native"));
    }
    item.romaji = romaji;
    if (!english.empty()) item.title = english;
    else if (!romaji.empty()) item.title = romaji;
    else if (!native.empty()) item.title = native;
    else item.title = "Untitled";

    if (const nlohmann::json* cover = jsonObject(m, "coverImage")) {
        item.poster = strutil::trim(jsonString(*cover, "extraLarge"));
        if (item.poster.empty()) item.poster = strutil::trim(jsonString(*cover, "large"));
    }
    item.banner = strutil::trim(jsonString(m, "bannerImage"));
    item.description = cleanDescription(jsonString(m, "description"));
    item.status = strutil::trim(jsonString(m, "status"));

    jsonInt(m, "episodes", item.episodes);
    jsonInt(m, "duration", item.duration);

    int seasonYear = 0;
    jsonInt(m, "seasonYear", seasonYear);
    int startYear = 0;
    if (const nlohmann::json* start = jsonObject(m, "startDate")) jsonInt(*start, "year", startYear);
    item.year = seasonYear > 0 ? seasonYear : startYear;

    int averageScore = 0;
    if (jsonInt(m, "averageScore", averageScore) && averageScore > 0) {
        item.score = std::round((averageScore / 10.0) * 10.0) / 10.0;
    }

    auto genresIt = m.find("genres");
    if (genresIt != m.end() && genresIt->is_array()) {
        for (const auto& g : *genresIt) {
            if (!g.is_string()) continue;
            const std::string name = strutil::trim(g.get<std::string>());
            if (name.empty()) continue;
            if (!item.genres.empty()) item.genres += ", ";
            item.genres += name;
        }
    }

    if (const nlohmann::json* next = jsonObject(m, "nextAiringEpisode")) {
        jsonInt(*next, "episode", item.nextEpisode);
        item.nextAiringAt = jsonInt64(*next, "airingAt", 0);
    }
    return true;
}

int leadingYear(const std::string& releaseInfo) {
    size_t i = 0;
    while (i < releaseInfo.size() && std::isspace(static_cast<unsigned char>(releaseInfo[i]))) ++i;
    int year = 0;
    int digits = 0;
    while (i < releaseInfo.size() && digits < 4 &&
           std::isdigit(static_cast<unsigned char>(releaseInfo[i]))) {
        year = year * 10 + (releaseInfo[i] - '0');
        ++i;
        ++digits;
    }
    return digits == 4 ? year : 0;
}

// Season number inside an AniList title ("... Season 2", "... 2nd Season"); 0 when none.
int seasonNumberFromTitle(const std::string& title) {
    static const std::regex re(R"((season\s*([0-9]+)|([0-9]+)(st|nd|rd|th)\s+season))",
                               std::regex::ECMAScript | std::regex::icase);
    std::smatch m;
    if (!std::regex_search(title, m, re)) return 0;
    const std::string digits = m[2].matched ? m[2].str() : m[3].str();
    if (digits.empty() || digits.size() > 2) return 0;
    int value = 0;
    for (char c : digits) {
        if (c < '0' || c > '9') return 0;
        value = value * 10 + (c - '0');
    }
    return value;
}

// True for an IMDb placeholder season: one unnamed "Episode 1" with no air date.
bool isPlaceholderSeason(const std::map<int, const Episode*>& eps) {
    if (eps.size() != 1) return false;
    const auto& only = *eps.begin();
    if (only.first != 1) return false;
    const Episode& e = *only.second;
    if (!strutil::trim(e.released).empty()) return false;
    const std::string name = strutil::trim(e.name);
    if (name.empty()) return true;
    const std::string lower = lowerAscii(name);
    if (lower == "tba" || lower == "tbd") return true;
    return lower.compare(0, 8, "episode ") == 0;
}

const std::regex& seasonSuffixRegex() {
    static const std::regex re(
        R"(\s+(season\s*\d+|\d+(st|nd|rd|th)\s+season|part\s*\d+|cour\s*\d+)\s*$)",
        std::regex::ECMAScript | std::regex::icase);
    return re;
}

bool startsWithWord(const std::string& longer, const std::string& prefix) {
    return longer.size() > prefix.size() && longer.compare(0, prefix.size(), prefix) == 0 &&
           longer[prefix.size()] == ' ';
}

}  // namespace

const char* animeSectionLabel(AnimeSection section) {
    switch (section) {
        case AnimeSection::Trending: return "Trending";
        case AnimeSection::Popular: return "Popular";
        case AnimeSection::TopRated: return "Top Rated";
        case AnimeSection::ThisSeason: return "This Season";
        case AnimeSection::NextSeason: return "Next Season";
        case AnimeSection::Airing: return "Airing Now";
        default: return "";
    }
}

std::string animeSeasonAt(long long nowUnix, int& year) {
    std::string season;
    seasonAndYear(nowUnix, season, year);
    return season;
}

std::string animeNextSeasonAt(long long nowUnix, int& year) {
    std::string season;
    seasonAndYear(nowUnix, season, year);
    int idx = 0;
    if (season == "SPRING") idx = 1;
    else if (season == "SUMMER") idx = 2;
    else if (season == "FALL") idx = 3;
    idx += 1;
    if (idx >= 4) {
        idx = 0;
        year += 1;
    }
    static const char* const names[] = {"WINTER", "SPRING", "SUMMER", "FALL"};
    return names[idx];
}

std::vector<AnimeItem> parseAnimeResponse(const std::string& json) {
    std::vector<AnimeItem> out;
    if (json.empty()) return out;

    nlohmann::json root = nlohmann::json::parse(json, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;

    auto errors = root.find("errors");
    if (errors != root.end() && errors->is_array() && !errors->empty()) return out;

    auto data = root.find("data");
    if (data == root.end() || !data->is_object()) return out;
    auto page = data->find("Page");
    if (page == data->end() || !page->is_object()) return out;
    auto media = page->find("media");
    if (media == page->end() || !media->is_array()) return out;

    for (const auto& m : *media) {
        AnimeItem item;
        if (!parseMedia(m, item)) continue;
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<AnimeItem> fetchAnimeList(HttpClient& http,
                                      AnimeSection section,
                                      int page,
                                      int perPage,
                                      long long nowUnix) {
    if (section == AnimeSection::Count) return {};

    page = clampInt(page, 1, 500);
    perPage = clampInt(perPage, 1, 50);

    nlohmann::json vars;
    vars["page"] = page;
    vars["perPage"] = perPage;

    switch (section) {
        case AnimeSection::Trending:
            vars["sort"] = sortArray("TRENDING_DESC");
            break;
        case AnimeSection::Popular:
            vars["sort"] = sortArray("POPULARITY_DESC");
            break;
        case AnimeSection::TopRated:
            vars["sort"] = sortArray("SCORE_DESC");
            vars["minPopularity"] = 60000;  // same floor as the Android app
            break;
        case AnimeSection::ThisSeason: {
            int year = 0;
            const std::string season = animeSeasonAt(nowUnix, year);
            vars["sort"] = sortArray("POPULARITY_DESC");
            vars["season"] = season;
            vars["seasonYear"] = year;
            break;
        }
        case AnimeSection::NextSeason: {
            int year = 0;
            const std::string season = animeNextSeasonAt(nowUnix, year);
            vars["sort"] = sortArray("POPULARITY_DESC");
            vars["season"] = season;
            vars["seasonYear"] = year;
            break;
        }
        case AnimeSection::Airing:
            vars["sort"] = sortArray("POPULARITY_DESC");
            vars["status"] = "RELEASING";
            break;
        default:
            return {};
    }

    const std::string what = std::string("list ") + animeSectionLabel(section);
    HttpResponse r = postAnilist(http, what, fillFields(kListQuery), vars);
    if (r.code < 200 || r.code > 299) return {};

    std::vector<AnimeItem> items = parseAnimeResponse(r.body);
    if (section == AnimeSection::Airing) {
        // Simulcasts with an upcoming episode, like the Android "Airing Now" shelf.
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [](const AnimeItem& a) { return a.nextEpisode <= 0; }),
                    items.end());
    }
    applog::info("anilist", what + ": " + std::to_string(items.size()) + " items");
    return items;
}

std::vector<AnimeItem> fetchAnimeGenre(HttpClient& http,
                                       const std::string& genre,
                                       int page,
                                       int perPage) {
    const std::string g = strutil::trim(genre);
    if (g.empty()) return {};

    page = clampInt(page, 1, 500);
    perPage = clampInt(perPage, 1, 50);

    nlohmann::json vars;
    vars["page"] = page;
    vars["perPage"] = perPage;
    vars["sort"] = sortArray("POPULARITY_DESC");
    vars["genre"] = g;
    vars["minPopularity"] = 15000;  // same floor as the Android genre shelf

    HttpResponse r = postAnilist(http, "genre " + g, fillFields(kListQuery), vars);
    if (r.code < 200 || r.code > 299) return {};
    std::vector<AnimeItem> items = parseAnimeResponse(r.body);
    applog::info("anilist", "genre " + g + ": " + std::to_string(items.size()) + " items");
    return items;
}

std::vector<AnimeItem> searchAnime(HttpClient& http, const std::string& query, int perPage) {
    const std::string q = strutil::trim(query);
    if (q.empty()) return {};

    perPage = clampInt(perPage, 1, 50);

    nlohmann::json vars;
    vars["page"] = 1;
    vars["perPage"] = perPage;
    vars["search"] = q;

    HttpResponse r = postAnilist(http, "search", fillFields(kSearchQuery), vars);
    if (r.code < 200 || r.code > 299) return {};
    std::vector<AnimeItem> items = parseAnimeResponse(r.body);
    applog::info("anilist", "search: " + std::to_string(items.size()) + " items");
    return items;
}

bool parseAnimeDetailResponse(const std::string& json, AnimeDetail& out) {
    if (json.empty()) return false;

    nlohmann::json root = nlohmann::json::parse(json, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;

    auto errors = root.find("errors");
    if (errors != root.end() && errors->is_array() && !errors->empty()) return false;

    auto data = root.find("data");
    if (data == root.end() || !data->is_object()) return false;
    auto media = data->find("Media");
    if (media == data->end() || !media->is_object()) return false;
    const nlohmann::json& m = *media;

    AnimeDetail d;
    if (!parseMedia(m, d.item)) return false;

    const std::string siteUrl = strutil::trim(jsonString(m, "siteUrl"));
    if (looksLikeHttpUrl(siteUrl)) d.siteUrl = siteUrl;

    // Official streaming services first (AniList externalLinks with type STREAMING).
    auto external = m.find("externalLinks");
    if (external != m.end() && external->is_array()) {
        for (const auto& link : *external) {
            if (!link.is_object()) continue;
            if (jsonString(link, "type") != "STREAMING") continue;
            addWatchLink(d.watchLinks, jsonString(link, "site"), jsonString(link, "url"));
        }
    }

    // Per-episode streaming pages: number comes from the title, else the array order.
    struct StreamEpisode {
        std::string title;
        std::string url;
        std::string site;
    };
    std::map<int, StreamEpisode> byNumber;
    int order = 0;
    auto streaming = m.find("streamingEpisodes");
    if (streaming != m.end() && streaming->is_array()) {
        for (const auto& e : *streaming) {
            if (!e.is_object()) continue;
            ++order;
            StreamEpisode se;
            se.title = strutil::trim(jsonString(e, "title"));
            se.url = strutil::trim(jsonString(e, "url"));
            se.site = strutil::trim(jsonString(e, "site"));
            if (!looksLikeHttpUrl(se.url)) se.url.clear();
            int number = episodeNumberFromTitle(se.title);
            if (number <= 0) number = order;
            if (number <= 0 || number > kMaxDetailEpisodes) continue;
            if (byNumber.find(number) == byNumber.end()) byNumber[number] = se;
            if (!se.url.empty()) addWatchLink(d.watchLinks, se.site, se.url);
        }
    }

    int highest = 0;
    for (const auto& kv : byNumber) highest = std::max(highest, kv.first);
    int total = std::max(d.item.episodes, highest);
    // Airing shows often have no episode count yet: list the episodes that have aired (the
    // ones before the episode AniList gives as next airing).
    if (d.item.episodes <= 0 && d.item.nextEpisode > 1) {
        total = std::max(total, std::min(d.item.nextEpisode - 1, kMaxDetailEpisodes));
    }
    if (total > kMaxDetailEpisodes) total = kMaxDetailEpisodes;
    d.episodes.reserve(static_cast<size_t>(total));
    for (int n = 1; n <= total; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "Episode " + std::to_string(n);
        auto it = byNumber.find(n);
        if (it != byNumber.end()) {
            if (!it->second.title.empty()) ep.title = it->second.title;
            ep.watchUrl = it->second.url;
            ep.site = it->second.site;
        }
        d.episodes.push_back(std::move(ep));
    }

    d.valid = true;
    out = std::move(d);
    return true;
}

AnimeDetail fetchAnimeDetail(HttpClient& http, int anilistId) {
    AnimeDetail out;
    if (anilistId <= 0) return out;

    nlohmann::json vars;
    vars["id"] = anilistId;
    const std::string what = "detail " + std::to_string(anilistId);
    HttpResponse r = postAnilist(http, what, fillFields(kDetailQuery), vars);
    if (r.code < 200 || r.code > 299) return out;
    if (!parseAnimeDetailResponse(r.body, out)) {
        applog::warn("anilist", what + " failed: invalid response");
        return out;
    }
    applog::info("anilist", what + ": " + std::to_string(out.episodes.size()) + " episodes, " +
                                std::to_string(out.watchLinks.size()) + " official links");
    return out;
}

std::vector<AnimeEpisode> buildAnimeEpisodeList(const AnimeDetail& detail,
                                                const std::vector<Episode>& cinemeta,
                                                int* openedSeasonOut,
                                                bool* mergedOut) {
    if (openedSeasonOut) *openedSeasonOut = 1;
    if (mergedOut) *mergedOut = false;

    // Season number in the AniList title ("... Season 2", "... 2nd Season"); 0 when none.
    int hint = 0;
    if (detail.item.title != "Untitled") hint = seasonNumberFromTitle(detail.item.title);
    if (hint == 0) hint = seasonNumberFromTitle(detail.item.romaji);

    // Cinemeta episodes by season then episode number (season 0 = specials, skipped).
    std::map<int, std::map<int, const Episode*>> seasonsMap;
    for (const Episode& e : cinemeta) {
        if (e.season <= 0 || e.episode <= 0) continue;
        seasonsMap[e.season][e.episode] = &e;
    }
    // Drop IMDb placeholder seasons (one unnamed "Episode 1" with no air date, like the empty
    // Season 4 on Jujutsu Kaisen) when the show has real seasons.
    if (seasonsMap.size() > 1) {
        for (auto it = seasonsMap.begin(); it != seasonsMap.end();) {
            if (isPlaceholderSeason(it->second)) it = seasonsMap.erase(it);
            else ++it;
        }
    }
    if (seasonsMap.empty()) {
        // AniList-only list: number the episodes with the season in the title ("... Season 2"
        // -> season 2), else season 1, so the stream and subtitle add-ons get that season.
        const int season = hint > 0 ? hint : 1;
        std::vector<AnimeEpisode> eps = detail.episodes;
        for (AnimeEpisode& ep : eps) ep.season = season;
        if (openedSeasonOut) *openedSeasonOut = season;
        return eps;
    }

    const int anilistCount = detail.item.episodes > 0
                                 ? detail.item.episodes
                                 : static_cast<int>(detail.episodes.size());
    std::map<int, const AnimeEpisode*> anilistEps;
    for (const AnimeEpisode& ep : detail.episodes) anilistEps[ep.number] = &ep;

    // Which Cinemeta season is the opened AniList entry? A season suffix in its title wins;
    // otherwise its year and episode count pick the season (season 1 when nothing matches).
    // A suffix for a newer season that Cinemeta does not list yet stays as its own season.
    int openedSeason = 1;
    if (hint > 0) {
        openedSeason = hint;
    } else {
        int bestScore = 0;
        for (const auto& kv : seasonsMap) {
            int score = 0;
            bool yearHit = false;
            for (const auto& ep : kv.second) {
                if (detail.item.year > 0 && leadingYear(ep.second->released) == detail.item.year) {
                    yearHit = true;
                    break;
                }
            }
            if (yearHit) score += 20;
            if (anilistCount > 0 && static_cast<int>(kv.second.size()) == anilistCount) score += 15;
            if (score > bestScore) {
                bestScore = score;
                openedSeason = kv.first;
            }
        }
    }

    std::map<int, std::vector<AnimeEpisode>> bySeason;
    for (const auto& kv : seasonsMap) {
        const int season = kv.first;
        const std::map<int, const Episode*>& eps = kv.second;
        int maxEp = 0;
        for (const auto& e : eps) maxEp = std::max(maxEp, e.first);
        if (season == openedSeason) maxEp = std::max(maxEp, anilistCount);
        for (int n = 1; n <= maxEp; ++n) {
            AnimeEpisode ep;
            ep.season = season;
            ep.number = n;
            ep.title = "Episode " + std::to_string(n);
            auto cine = eps.find(n);
            if (cine != eps.end() && !cine->second->name.empty()) ep.title = cine->second->name;
            if (season == openedSeason) {
                auto ait = anilistEps.find(n);
                if (ait != anilistEps.end()) {
                    if ((cine == eps.end() || cine->second->name.empty()) && !ait->second->title.empty()) {
                        ep.title = ait->second->title;
                    }
                    ep.watchUrl = ait->second->watchUrl;
                    ep.site = ait->second->site;
                }
            }
            bySeason[season].push_back(std::move(ep));
        }
    }
    if (seasonsMap.find(openedSeason) == seasonsMap.end() && anilistCount > 0) {
        // The opened AniList season is not on Cinemeta yet: show its episodes from AniList.
        for (int n = 1; n <= anilistCount; ++n) {
            AnimeEpisode ep;
            ep.season = openedSeason;
            ep.number = n;
            ep.title = "Episode " + std::to_string(n);
            auto ait = anilistEps.find(n);
            if (ait != anilistEps.end()) {
                if (!ait->second->title.empty()) ep.title = ait->second->title;
                ep.watchUrl = ait->second->watchUrl;
                ep.site = ait->second->site;
            }
            bySeason[openedSeason].push_back(std::move(ep));
        }
    }

    std::vector<AnimeEpisode> out;
    for (auto& kv : bySeason) {
        for (AnimeEpisode& ep : kv.second) {
            if (out.size() >= static_cast<size_t>(kMaxDetailEpisodes)) break;
            out.push_back(std::move(ep));
        }
        if (out.size() >= static_cast<size_t>(kMaxDetailEpisodes)) break;
    }
    if (openedSeasonOut) *openedSeasonOut = openedSeason;
    if (mergedOut) *mergedOut = true;
    return out;
}

const Episode* animeEpisodePlay(const std::vector<Episode>& cinemeta,
                                const AnimeEpisode& episode,
                                bool mergedFromCinemeta) {
    if (cinemeta.empty() || episode.number <= 0) return nullptr;
    const int season = episode.season > 0 ? episode.season : 1;
    // Exact match: rows of a merged list carry their Cinemeta season and episode numbers.
    for (const Episode& c : cinemeta) {
        if (c.season == season && c.episode == episode.number) return &c;
    }
    // A list built from Cinemeta seasons only plays rows that are in the catalogue: an
    // AniList episode with no Cinemeta entry must not play another season's episode.
    if (mergedFromCinemeta) return nullptr;
    // AniList-only list: season 1 first, then any season with that episode number, then
    // by position. Specials (season 0) are never picked for a regular AniList episode.
    for (const Episode& c : cinemeta) {
        if (c.season == 1 && c.episode == episode.number) return &c;
    }
    for (const Episode& c : cinemeta) {
        if (c.season > 1 && c.episode == episode.number) return &c;
    }
    int regular = 0;
    for (const Episode& c : cinemeta) {
        if (c.season <= 0) continue;
        ++regular;
        if (regular == episode.number) return &c;
    }
    return nullptr;
}

AddonManifest anilistAddonManifest() {
    AddonManifest m;
    m.id = "community.anilist";
    m.name = "AniList Anime";
    m.description = "Anime catalogue, episode lists and official watch links from the public AniList API.";
    m.version = "1.0.0";
    m.types = {"series", "movie"};
    m.resources = {"catalog", "meta"};
    return m;
}

bool isAnilistAddonId(const std::string& id) {
    return id == "community.anilist";
}

std::string anilistDisplayMeta(const AnimeItem& item) {
    std::vector<std::string> parts;
    if (item.year > 0) parts.push_back(std::to_string(item.year));
    if (item.episodes > 0) parts.push_back(std::to_string(item.episodes) + " eps");
    if (item.score > 0.0) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1f", item.score);
        parts.push_back(buf);
    }
    if (parts.empty()) return item.format;
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += " \xC2\xB7 ";
        out += parts[i];
    }
    return out;
}

std::vector<std::string> animeQueryVariants(const AnimeItem& item) {
    std::vector<std::string> full;
    auto addUnique = [](std::vector<std::string>& v, const std::string& raw) {
        const std::string t = strutil::trim(raw);
        if (t.empty()) return;
        if (std::find(v.begin(), v.end(), t) == v.end()) v.push_back(t);
    };

    if (item.title != "Untitled") addUnique(full, item.title);
    addUnique(full, item.romaji);

    std::vector<std::string> out;
    for (const auto& t : full) addUnique(out, t);
    for (const auto& t : full) {
        const size_t dash = t.find(" - ");
        const std::string beforeDash =
            dash == std::string::npos ? t : strutil::trim(t.substr(0, dash));
        addUnique(out, beforeDash);
        addUnique(out, std::regex_replace(beforeDash, seasonSuffixRegex(), ""));
        addUnique(out, std::regex_replace(t, seasonSuffixRegex(), ""));
    }
    if (out.size() > 5) out.resize(5);
    return out;
}

std::string normalizeAnimeTitle(const std::string& title) {
    std::string out;
    out.reserve(title.size());
    bool pendingSpace = false;
    for (unsigned char c : title) {
        if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            if (pendingSpace && !out.empty()) out.push_back(' ');
            pendingSpace = false;
            out.push_back(static_cast<char>(c));
        } else {
            pendingSpace = true;
        }
    }
    return out;
}

int animeMatchScore(const std::string& candidateTitle,
                    int candidateYear,
                    const std::vector<std::string>& queries,
                    int year) {
    const std::string candidate = normalizeAnimeTitle(candidateTitle);
    if (candidate.empty()) return 0;

    int best = 0;
    for (const auto& query : queries) {
        const std::string q = normalizeAnimeTitle(query);
        if (q.empty()) continue;
        int score = 0;
        if (candidate == q) {
            score = 100;
        } else if (startsWithWord(candidate, q) || startsWithWord(q, candidate)) {
            const size_t shorter = std::min(candidate.size(), q.size());
            const size_t longer = std::max(candidate.size(), q.size());
            score = 50 + static_cast<int>(40.0 * static_cast<double>(shorter) /
                                          static_cast<double>(longer));
        } else if ((candidate.size() >= 4 && q.find(candidate) != std::string::npos) ||
                   (q.size() >= 4 && candidate.find(q) != std::string::npos)) {
            score = 55;
        }
        if (score > best) best = score;
    }
    if (best > 0 && year > 0 && candidateYear > 0 && std::abs(year - candidateYear) <= 1) {
        best += 15;
    }
    return best;
}

bool resolveAnime(HttpClient& http, const AnimeItem& item, MediaItem& out) {
    const std::vector<std::string> queries = animeQueryVariants(item);
    if (queries.empty()) return false;

    const bool wantTv = !item.isMovie;
    const std::string type = wantTv ? "series" : "movie";

    bool found = false;
    int bestScore = 0;
    MediaItem best;
    int requests = 0;

    for (const auto& q : queries) {
        if (requests >= 5) break;
        const std::vector<MediaItem> metas = fetchCatalog(http, type, "top", q);
        ++requests;
        for (const auto& m : metas) {
            if (m.id.empty() || m.poster.empty()) continue;
            const int score =
                animeMatchScore(m.name, leadingYear(m.releaseInfo), queries, item.year);
            if (score >= kMinMatchScore && (!found || score > bestScore)) {
                bestScore = score;
                best = m;
                found = true;
            }
        }
        if (bestScore >= 100) break;  // an exact hit needs no further searching
    }

    if (!found) return false;
    if (best.type.empty()) best.type = type;
    out = best;
    return true;
}
