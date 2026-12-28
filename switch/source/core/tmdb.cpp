// TMDB anime title fallback and "Change match" candidates. See tmdb.h.
#include "tmdb.h"

#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace {

const char* const kApiBase = "https://api.themoviedb.org/3";
const char* const kImageBase = "https://image.tmdb.org/t/p/w500";
const int kMinMatchScore = 55;  // same floor as resolveAnime()

// String field: strings as-is, numbers rendered as text. Null/missing gives "".
std::string jsonString(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object()) return "";
    auto it = obj.find(key);
    if (it == obj.end()) return "";
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<long long>());
    if (it->is_number_unsigned()) return std::to_string(it->get<unsigned long long>());
    return "";
}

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
    return false;
}

// Leading four-digit year ("2023-09-29" -> 2023); 0 when there is none.
int leadingYear(const std::string& text) {
    size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    int year = 0;
    for (int k = 0; k < 4; ++k) {
        if (i >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i]))) return 0;
        year = year * 10 + (text[i] - '0');
        ++i;
    }
    return year;
}

bool looksLikeImdbId(const std::string& id) {
    if (id.size() < 4 || id.compare(0, 2, "tt") != 0) return false;
    for (size_t i = 2; i < id.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(id[i]))) return false;
    }
    return true;
}

// One search request ("results" array; empty array on an HTTP or parse error).
nlohmann::json searchTmdb(HttpClient& http,
                          const std::string& key,
                          bool tv,
                          const std::string& query,
                          const char* what) {
    const std::string url = std::string(kApiBase) + (tv ? "/search/tv" : "/search/movie") +
                            "?api_key=" + strutil::urlEncode(key) + "&query=" + strutil::urlEncode(query);
    const HttpResponse r = http.get(url, {}, 8000, 2 * 1024 * 1024);
    if (r.code < 200 || r.code > 299) {
        applog::warn("tmdb", std::string(what) + " failed: " + describeHttp(r));
        return nlohmann::json::array();
    }
    const nlohmann::json root = nlohmann::json::parse(r.body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return nlohmann::json::array();
    auto results = root.find("results");
    if (results == root.end() || !results->is_array()) return nlohmann::json::array();
    return *results;
}

// Details request for one TMDB id: fills the MediaItem with the IMDb id, type, title, year,
// poster URL and overview. external_ids carries the IMDb id the Cinemeta episode list and
// the add-ons use. False on an HTTP/parse error or when TMDB has no "tt..." id.
bool fetchTmdbMedia(HttpClient& http,
                    const std::string& key,
                    const std::string& type,
                    int tmdbId,
                    MediaItem& out) {
    const bool wantTv = (type != "movie");
    const std::string detailUrl = std::string(kApiBase) + (wantTv ? "/tv/" : "/movie/") +
                                  std::to_string(tmdbId) + "?api_key=" + strutil::urlEncode(key) +
                                  "&append_to_response=external_ids";
    const HttpResponse r = http.get(detailUrl, {}, 8000, 2 * 1024 * 1024);
    if (r.code < 200 || r.code > 299) {
        applog::warn("tmdb", "details " + std::to_string(tmdbId) + " failed: " + describeHttp(r));
        return false;
    }
    const nlohmann::json root = nlohmann::json::parse(r.body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;
    std::string imdb = strutil::trim(jsonString(root, "imdb_id"));
    auto ext = root.find("external_ids");
    if (ext != root.end() && ext->is_object()) {
        const std::string extImdb = strutil::trim(jsonString(*ext, "imdb_id"));
        if (!extImdb.empty()) imdb = extImdb;
    }
    if (!looksLikeImdbId(imdb)) {
        applog::info("tmdb", "TMDB " + std::to_string(tmdbId) + " has no IMDb id");
        return false;
    }
    MediaItem m;
    m.id = imdb;
    m.type = wantTv ? "series" : "movie";
    m.name = strutil::trim(jsonString(root, wantTv ? "name" : "title"));
    const std::string posterPath = strutil::trim(jsonString(root, "poster_path"));
    if (!posterPath.empty()) m.poster = std::string(kImageBase) + posterPath;
    const int year = leadingYear(jsonString(root, wantTv ? "first_air_date" : "release_date"));
    if (year > 0) m.releaseInfo = std::to_string(year);
    m.description = jsonString(root, "overview");
    out = std::move(m);
    return true;
}

}  // namespace

std::string tmdbApiKey() {
#ifdef VIDIIO_TMDB_API_KEY
    return std::string(VIDIIO_TMDB_API_KEY);
#else
    return std::string();
#endif
}

bool resolveAnimeViaTmdb(HttpClient& http,
                         const std::string& apiKey,
                         const AnimeItem& item,
                         MediaItem& out) {
    const std::string key = strutil::trim(apiKey);
    if (key.empty()) return false;
    const std::vector<std::string> queries = animeQueryVariants(item);
    if (queries.empty()) return false;

    const bool wantTv = !item.isMovie;
    int bestId = 0;
    int bestScore = 0;
    std::string bestTitle;
    int requests = 0;
    for (const std::string& q : queries) {
        if (requests >= 5) break;
        const nlohmann::json results = searchTmdb(http, key, wantTv, q, "search");
        ++requests;
        for (const auto& m : results) {
            if (!m.is_object()) continue;
            int id = 0;
            if (!jsonInt(m, "id", id) || id <= 0) continue;
            const std::string name = strutil::trim(jsonString(m, wantTv ? "name" : "title"));
            if (name.empty()) continue;
            const int year = leadingYear(jsonString(m, wantTv ? "first_air_date" : "release_date"));
            const int score = animeMatchScore(name, year, queries, item.year);
            if (score >= kMinMatchScore && score > bestScore) {
                bestScore = score;
                bestId = id;
                bestTitle = name;
            }
        }
        if (bestScore >= 100) break;  // an exact hit needs no further searching
    }
    if (bestId <= 0) return false;

    MediaItem m;
    if (!fetchTmdbMedia(http, key, wantTv ? "series" : "movie", bestId, m)) return false;
    if (m.name.empty()) m.name = bestTitle;
    out = std::move(m);
    applog::info("tmdb", "match \"" + out.name + "\" -> " + out.id + " (TMDB " + std::to_string(bestId) +
                             ", score " + std::to_string(bestScore) + ")");
    return true;
}

std::vector<TmdbCandidate> searchAnimeTmdbCandidates(HttpClient& http,
                                                     const std::string& apiKey,
                                                     const AnimeItem& item,
                                                     size_t max) {
    std::vector<TmdbCandidate> out;
    const std::string key = strutil::trim(apiKey);
    if (key.empty() || max == 0) return out;
    const std::vector<std::string> queries = animeQueryVariants(item);
    if (queries.empty()) return out;
    const std::string query = queries.front();

    // Shows first, then films, so an exact tie keeps the show first.
    for (int t = 0; t < 2; ++t) {
        const bool tv = (t == 0);
        const nlohmann::json results = searchTmdb(http, key, tv, query, "candidate search");
        for (const auto& m : results) {
            if (!m.is_object()) continue;
            int id = 0;
            if (!jsonInt(m, "id", id) || id <= 0) continue;
            const std::string name = strutil::trim(jsonString(m, tv ? "name" : "title"));
            if (name.empty()) continue;
            TmdbCandidate c;
            c.id = id;
            c.type = tv ? "series" : "movie";
            c.name = name;
            c.year = leadingYear(jsonString(m, tv ? "first_air_date" : "release_date"));
            c.posterPath = strutil::trim(jsonString(m, "poster_path"));
            c.overview = strutil::trim(jsonString(m, "overview"));
            c.score = animeMatchScore(name, c.year, queries, item.year);
            out.push_back(std::move(c));
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const TmdbCandidate& a, const TmdbCandidate& b) {
        return a.score > b.score;
    });
    if (out.size() > max) out.resize(max);
    applog::info("tmdb", "candidates for \"" + query + "\": " + std::to_string(out.size()) + " results");
    return out;
}

bool tmdbCandidateToMedia(HttpClient& http,
                          const std::string& apiKey,
                          int tmdbId,
                          const std::string& type,
                          MediaItem& out) {
    const std::string key = strutil::trim(apiKey);
    if (key.empty() || tmdbId <= 0) return false;
    const std::string kind = (type == "movie") ? "movie" : "series";
    if (!fetchTmdbMedia(http, key, kind, tmdbId, out)) return false;
    applog::info("tmdb", "chosen match \"" + out.name + "\" -> " + out.id + " (TMDB " +
                             std::to_string(tmdbId) + ")");
    return true;
}
