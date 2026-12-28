// Host unit tests for the AniList anime module (switch/source/core/anilist.cpp).
// Built with MSVC via run_anilist_test.cmd. No SDL, no libnx, no libcurl.
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

#include "core/anime_matches.h"
#include "core/anilist.h"
#include "core/cinemeta.h"
#include "core/json.hpp"
#include "core/log.h"
#include "core/progress.h"
#include "core/strutil.h"
#include "core/subtitles.h"
#include "core/tmdb.h"
#include "mock_http.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                        \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const std::string a_ = (actual);                                         \
        const std::string e_ = (expected);                                       \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got:      [%s]\n    expected: [%s]\n", \
                        __FILE__, __LINE__, #actual, a_.c_str(), e_.c_str());    \
        }                                                                        \
    } while (0)

#define CHECK_EQ_INT(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const long long a_ = (long long)(actual);                                \
        const long long e_ = (long long)(expected);                              \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got: %lld, expected: %lld\n",       \
                        __FILE__, __LINE__, #actual, a_, e_);                    \
        }                                                                        \
    } while (0)

static const char* const kEndpoint = "https://graphql.anilist.co";
static const char* const kCinemetaBase = "https://v3-cinemeta.strem.io";
static const char* const kTmdbBase = "https://api.themoviedb.org/3";

static HttpResponse okResponse(const std::string& body) {
    HttpResponse r;
    r.code = 200;
    r.contentType = "application/json";
    r.body = body;
    return r;
}

static nlohmann::json parseJson(const std::string& text) {
    return nlohmann::json::parse(text, nullptr, false);
}

static std::string searchUrl(const std::string& type, const std::string& query) {
    return std::string(kCinemetaBase) + "/catalog/" + type + "/top/search=" +
           strutil::urlEncode(query) + ".json";
}

// Local noon on a date, so the unix value lands in the same month in every time zone.
static long long localNoon(int year, int month0, int day) {
    struct tm t {};
    t.tm_year = year - 1900;
    t.tm_mon = month0;
    t.tm_mday = day;
    t.tm_hour = 12;
    t.tm_min = 0;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    return static_cast<long long>(std::mktime(&t));
}

static const char* const kSamplePage = R"JSON({
  "data": {"Page": {"media": [
    {"id": 1, "idMal": 21, "isAdult": false, "format": "TV",
     "title": {"romaji": "One Piece", "english": "One Piece", "native": "ワンピース"},
     "coverImage": {"extraLarge": "https://img/xl.jpg", "large": "https://img/l.jpg"},
     "bannerImage": "https://img/banner.jpg",
     "description": "<p>Monkey <b>D. Luffy</b><br>searches &amp; finds &quot;treasure&quot;.</p>",
     "status": "RELEASING", "episodes": 1100, "duration": 24, "seasonYear": 1999,
     "averageScore": 88, "genres": ["Action", "Adventure"],
     "nextAiringEpisode": {"episode": 1140, "airingAt": 1766000000}},
    {"id": 2, "idMal": null, "isAdult": false, "format": "MOVIE",
     "title": {"romaji": "Koe no Katachi", "english": null},
     "coverImage": {"extraLarge": null, "large": "https://img/l2.jpg"},
     "description": null,
     "status": "FINISHED", "episodes": null, "duration": 130,
     "startDate": {"year": 2016}, "seasonYear": null,
     "averageScore": 0, "genres": []},
    {"id": 3, "isAdult": true, "format": "TV", "title": {"romaji": "Adult"}},
    {"id": 4, "isAdult": false, "format": "MANGA", "title": {"romaji": "Manga"}},
    {"id": 0, "isAdult": false, "format": "TV", "title": {"romaji": "No id"}},
    {"id": 5, "isAdult": false, "format": null,
     "title": {"romaji": null, "english": "  ", "native": "ノラガミ"}},
    "not an object"
  ]}}
})JSON";

static const char* const kOneMedia = R"JSON({
  "data": {"Page": {"media": [
    {"id": 10, "isAdult": false, "format": "TV",
     "title": {"romaji": "Sample", "english": "Sample Show"},
     "coverImage": {"extraLarge": "https://img/s.jpg"},
     "episodes": 12, "seasonYear": 2024, "averageScore": 80}
  ]}}
})JSON";

static void testParse() {
    // Invalid input and error responses.
    CHECK(parseAnimeResponse("").empty());
    CHECK(parseAnimeResponse("not json").empty());
    CHECK(parseAnimeResponse("[]").empty());
    CHECK(parseAnimeResponse(R"({"errors":[{"message":"boom"}]})").empty());
    CHECK(parseAnimeResponse(R"({"errors":[],"data":null})").empty());
    CHECK(parseAnimeResponse(R"({"data":{"Page":{"media":null}}})").empty());
    CHECK(parseAnimeResponse(R"({"data":{"Page":{}}})").empty());

    std::vector<AnimeItem> items = parseAnimeResponse(kSamplePage);
    CHECK_EQ_INT(items.size(), 3);  // adult, MANGA, id 0 and the string are dropped
    if (items.size() != 3) return;

    const AnimeItem& a = items[0];
    CHECK_EQ_INT(a.id, 1);
    CHECK_EQ_INT(a.idMal, 21);
    CHECK_EQ_STR(a.title, "One Piece");
    CHECK_EQ_STR(a.romaji, "One Piece");
    CHECK_EQ_STR(a.poster, "https://img/xl.jpg");
    CHECK_EQ_STR(a.banner, "https://img/banner.jpg");
    CHECK_EQ_STR(a.description, "Monkey D. Luffy searches & finds \"treasure\".");
    CHECK_EQ_STR(a.format, "TV");
    CHECK_EQ_STR(a.status, "RELEASING");
    CHECK_EQ_INT(a.episodes, 1100);
    CHECK_EQ_INT(a.duration, 24);
    CHECK_EQ_INT(a.year, 1999);
    CHECK(std::fabs(a.score - 8.8) < 0.001);
    CHECK_EQ_STR(a.genres, "Action, Adventure");
    CHECK(!a.isMovie);
    CHECK_EQ_INT(a.nextEpisode, 1140);
    CHECK_EQ_INT(a.nextAiringAt, 1766000000LL);

    const AnimeItem& b = items[1];
    CHECK_EQ_INT(b.id, 2);
    CHECK_EQ_INT(b.idMal, 0);
    CHECK_EQ_STR(b.title, "Koe no Katachi");  // English is null -> romaji
    CHECK_EQ_STR(b.poster, "https://img/l2.jpg");  // extraLarge null -> large
    CHECK(b.description.empty());
    CHECK(b.isMovie);
    CHECK_EQ_INT(b.episodes, 0);
    CHECK_EQ_INT(b.duration, 130);
    CHECK_EQ_INT(b.year, 2016);  // seasonYear null -> startDate.year
    CHECK(b.score == 0.0);
    CHECK(b.genres.empty());
    CHECK_EQ_INT(b.nextEpisode, 0);
    CHECK_EQ_INT(b.nextAiringAt, 0LL);

    const AnimeItem& c = items[2];
    CHECK_EQ_INT(c.id, 5);
    CHECK_EQ_STR(c.title, "ノラガミ");  // blank English, null romaji -> native
    CHECK(c.format.empty());            // null format is allowed
    CHECK(c.poster.empty());
    CHECK_EQ_INT(c.year, 0);
}

static void testSeasons() {
    int year = 0;
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 0, 15), year), "WINTER");
    CHECK_EQ_INT(year, 2025);
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 2, 30), year), "WINTER");
    CHECK_EQ_INT(year, 2025);
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 3, 1), year), "SPRING");
    CHECK_EQ_INT(year, 2025);
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 5, 30), year), "SPRING");
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 6, 1), year), "SUMMER");
    CHECK_EQ_INT(year, 2025);
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 8, 30), year), "SUMMER");
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 9, 1), year), "FALL");
    CHECK_EQ_INT(year, 2025);
    CHECK_EQ_STR(animeSeasonAt(localNoon(2025, 11, 31), year), "FALL");
    CHECK_EQ_INT(year, 2025);

    CHECK_EQ_STR(animeNextSeasonAt(localNoon(2025, 0, 15), year), "SPRING");
    CHECK_EQ_INT(year, 2025);
    CHECK_EQ_STR(animeNextSeasonAt(localNoon(2025, 3, 15), year), "SUMMER");
    CHECK_EQ_STR(animeNextSeasonAt(localNoon(2025, 6, 15), year), "FALL");
    CHECK_EQ_STR(animeNextSeasonAt(localNoon(2025, 9, 15), year), "WINTER");
    CHECK_EQ_INT(year, 2026);

    CHECK_EQ_STR(animeSectionLabel(AnimeSection::Trending), "Trending");
    CHECK_EQ_STR(animeSectionLabel(AnimeSection::Popular), "Popular");
    CHECK_EQ_STR(animeSectionLabel(AnimeSection::TopRated), "Top Rated");
    CHECK_EQ_STR(animeSectionLabel(AnimeSection::ThisSeason), "This Season");
    CHECK_EQ_STR(animeSectionLabel(AnimeSection::NextSeason), "Next Season");
    CHECK_EQ_STR(animeSectionLabel(AnimeSection::Airing), "Airing Now");
    CHECK_EQ_STR(animeSectionLabel(AnimeSection::Count), "");
}

static void testFetchList() {
    MockHttpClient http;
    http.onPost(kEndpoint, okResponse(kOneMedia));
    nlohmann::json body;
    nlohmann::json vars;

    // --- Trending ---
    std::vector<AnimeItem> items = fetchAnimeList(http, AnimeSection::Trending, 2, 10);
    CHECK_EQ_INT(items.size(), 1);
    CHECK_EQ_STR(items[0].title, "Sample Show");
    body = parseJson(http.lastPostBody(kEndpoint));
    CHECK(body.is_object());
    vars = body["variables"];
    CHECK(vars["sort"].is_array());
    CHECK_EQ_INT(vars["sort"].size(), 1);
    CHECK_EQ_STR(vars["sort"][0].get<std::string>(), "TRENDING_DESC");
    CHECK_EQ_INT(vars["page"], 2);
    CHECK_EQ_INT(vars["perPage"], 10);
    CHECK(vars.find("season") == vars.end());
    CHECK(vars.find("seasonYear") == vars.end());
    CHECK(vars.find("status") == vars.end());
    CHECK(vars.find("genre") == vars.end());
    CHECK(vars.find("minPopularity") == vars.end());
    const std::string queryText = body["query"].get<std::string>();
    CHECK(queryText.find("type: ANIME") != std::string::npos);
    CHECK(queryText.find("isAdult: false") != std::string::npos);
    CHECK(queryText.find("format_in: [TV, TV_SHORT, MOVIE, ONA]") != std::string::npos);
    CHECK(queryText.find("__MEDIA_FIELDS__") == std::string::npos);
    CHECK(queryText.find("coverImage { extraLarge large color }") != std::string::npos);

    // --- Popular ---
    fetchAnimeList(http, AnimeSection::Popular);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_STR(vars["sort"][0].get<std::string>(), "POPULARITY_DESC");
    CHECK_EQ_INT(vars["page"], 1);
    CHECK_EQ_INT(vars["perPage"], 20);
    CHECK(vars.find("status") == vars.end());
    CHECK(vars.find("season") == vars.end());

    // --- Top Rated ---
    fetchAnimeList(http, AnimeSection::TopRated);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_STR(vars["sort"][0].get<std::string>(), "SCORE_DESC");
    CHECK_EQ_INT(vars["minPopularity"], 60000);

    // --- This Season across all four seasons ---
    struct SeasonCase {
        int month;
        const char* season;
    };
    const SeasonCase seasonCases[] = {
        {0, "WINTER"}, {3, "SPRING"}, {6, "SUMMER"}, {9, "FALL"}, {11, "FALL"}};
    for (const SeasonCase& sc : seasonCases) {
        fetchAnimeList(http, AnimeSection::ThisSeason, 1, 24, localNoon(2025, sc.month, 15));
        vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
        CHECK_EQ_STR(vars["season"].get<std::string>(), sc.season);
        CHECK_EQ_INT(vars["seasonYear"], 2025);
        CHECK_EQ_STR(vars["sort"][0].get<std::string>(), "POPULARITY_DESC");
        CHECK_EQ_INT(vars["perPage"], 24);
    }

    // --- Next Season rolls the year from FALL to WINTER ---
    fetchAnimeList(http, AnimeSection::NextSeason, 1, 20, localNoon(2025, 10, 15));
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_STR(vars["season"].get<std::string>(), "WINTER");
    CHECK_EQ_INT(vars["seasonYear"], 2026);
    fetchAnimeList(http, AnimeSection::NextSeason, 1, 20, localNoon(2025, 4, 15));
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_STR(vars["season"].get<std::string>(), "SUMMER");
    CHECK_EQ_INT(vars["seasonYear"], 2025);

    // --- Airing Now: RELEASING plus the next-episode filter ---
    http.onPost(kEndpoint, okResponse(R"JSON({"data":{"Page":{"media":[
      {"id": 11, "isAdult": false, "format": "TV", "title": {"romaji": "Airing"},
       "nextAiringEpisode": {"episode": 5, "airingAt": 1766000100}},
      {"id": 12, "isAdult": false, "format": "TV", "title": {"romaji": "Finished"}}
    ]}}})JSON"));
    items = fetchAnimeList(http, AnimeSection::Airing);
    CHECK_EQ_INT(items.size(), 1);
    if (!items.empty()) CHECK_EQ_INT(items[0].id, 11);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_STR(vars["status"].get<std::string>(), "RELEASING");
    CHECK_EQ_STR(vars["sort"][0].get<std::string>(), "POPULARITY_DESC");

    // --- Loose (non RELEASING) without nextAiringEpisode is dropped ---
    http.onPost(kEndpoint, okResponse(R"JSON({"data":{"Page":{"media":[
      {"id": 13, "isAdult": false, "format": "TV", "title": {"romaji": "Old"}}
    ]}}})JSON"));
    CHECK(fetchAnimeList(http, AnimeSection::Airing).empty());

    // --- Clamping ---
    http.onPost(kEndpoint, okResponse(kOneMedia));
    fetchAnimeList(http, AnimeSection::Popular, 0, 0);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_INT(vars["page"], 1);
    CHECK_EQ_INT(vars["perPage"], 1);
    fetchAnimeList(http, AnimeSection::Popular, -7, 999);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_INT(vars["page"], 1);
    CHECK_EQ_INT(vars["perPage"], 50);

    // --- HTTP error and GraphQL errors give empty lists ---
    HttpResponse fail;
    fail.code = 500;
    http.onPost(kEndpoint, fail);
    CHECK(fetchAnimeList(http, AnimeSection::Trending).empty());
    http.onPost(kEndpoint, okResponse(R"({"errors":[{"message":"rate limited"}],"data":null})"));
    CHECK(fetchAnimeList(http, AnimeSection::Trending).empty());

    // --- Count is not a real section: no request ---
    http.onPost(kEndpoint, okResponse(kOneMedia));
    fetchAnimeList(http, AnimeSection::Popular);
    const std::string before = http.lastPostBody(kEndpoint);
    CHECK(fetchAnimeList(http, AnimeSection::Count).empty());
    CHECK_EQ_STR(http.lastPostBody(kEndpoint), before);
}

static void testGenreAndSearch() {
    MockHttpClient http;
    http.onPost(kEndpoint, okResponse(kOneMedia));

    // Empty input makes no request at all (lastPostBody is still empty here).
    CHECK(fetchAnimeGenre(http, "   ").empty());
    CHECK(searchAnime(http, "").empty());
    CHECK(searchAnime(http, "   ").empty());
    CHECK_EQ_STR(http.lastPostBody(kEndpoint), "");

    // --- Genre ---
    std::vector<AnimeItem> items = fetchAnimeGenre(http, "  Action  ");
    CHECK_EQ_INT(items.size(), 1);
    nlohmann::json body = parseJson(http.lastPostBody(kEndpoint));
    nlohmann::json vars = body["variables"];
    CHECK_EQ_STR(vars["genre"].get<std::string>(), "Action");
    CHECK_EQ_STR(vars["sort"][0].get<std::string>(), "POPULARITY_DESC");
    CHECK_EQ_INT(vars["minPopularity"], 15000);
    CHECK_EQ_INT(vars["page"], 1);
    CHECK_EQ_INT(vars["perPage"], 20);
    CHECK(vars.find("season") == vars.end());

    fetchAnimeGenre(http, "Comedy", 3, 12);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_STR(vars["genre"].get<std::string>(), "Comedy");
    CHECK_EQ_INT(vars["page"], 3);
    CHECK_EQ_INT(vars["perPage"], 12);

    // --- Search ---
    items = searchAnime(http, "  frieren  ");
    CHECK_EQ_INT(items.size(), 1);
    body = parseJson(http.lastPostBody(kEndpoint));
    vars = body["variables"];
    CHECK_EQ_STR(vars["search"].get<std::string>(), "frieren");
    CHECK_EQ_INT(vars["page"], 1);
    CHECK_EQ_INT(vars["perPage"], 20);
    CHECK(vars.find("sort") == vars.end());  // SEARCH_MATCH is in the query text
    const std::string queryText = body["query"].get<std::string>();
    CHECK(queryText.find("search: $search") != std::string::npos);
    CHECK(queryText.find("sort: [SEARCH_MATCH]") != std::string::npos);
    CHECK(queryText.find("format_in: [TV, TV_SHORT, MOVIE, ONA, SPECIAL]") != std::string::npos);

    searchAnime(http, "one piece", 500);
    vars = parseJson(http.lastPostBody(kEndpoint))["variables"];
    CHECK_EQ_INT(vars["perPage"], 50);

    // Search error -> empty.
    HttpResponse fail;
    fail.code = 429;
    http.onPost(kEndpoint, fail);
    CHECK(searchAnime(http, "bleach").empty());
    CHECK(fetchAnimeGenre(http, "Action").empty());
}

static void testDisplayMeta() {
    AnimeItem a;
    a.year = 2024;
    a.episodes = 12;
    a.score = 8.4;
    CHECK_EQ_STR(anilistDisplayMeta(a), "2024 \xC2\xB7 12 eps \xC2\xB7 8.4");

    AnimeItem b;
    b.format = "MOVIE";
    CHECK_EQ_STR(anilistDisplayMeta(b), "MOVIE");

    AnimeItem c;
    c.year = 2020;
    c.format = "TV";
    CHECK_EQ_STR(anilistDisplayMeta(c), "2020");

    AnimeItem d;
    d.episodes = 1;
    d.score = 9.0;
    CHECK_EQ_STR(anilistDisplayMeta(d), "1 eps \xC2\xB7 9.0");
}

static void testMatchingHelpers() {
    CHECK_EQ_STR(normalizeAnimeTitle("  Bleach: Thousand-Year Blood War!  "),
                 "bleach thousand year blood war");
    CHECK_EQ_STR(normalizeAnimeTitle("Re:ZERO -Starting Life-"), "re zero starting life");
    CHECK_EQ_STR(normalizeAnimeTitle("!!!"), "");

    // Title variants.
    AnimeItem bleach;
    bleach.title = "Bleach: Thousand-Year Blood War";
    bleach.romaji = "BLEACH: Sennen Kessen-hen";
    bleach.year = 2022;
    // No dash or season suffix: only the two full titles, like the Android queryVariants().
    std::vector<std::string> v = animeQueryVariants(bleach);
    CHECK_EQ_INT(v.size(), 2);
    if (v.size() == 2) {
        CHECK_EQ_STR(v[0], "Bleach: Thousand-Year Blood War");
        CHECK_EQ_STR(v[1], "BLEACH: Sennen Kessen-hen");
    }
    CHECK(v.size() <= 5);

    AnimeItem aot;
    aot.title = "Attack on Titan Season 2";
    aot.romaji = "Shingeki no Kyojin Season 2";
    v = animeQueryVariants(aot);
    bool hasAot = false, hasSnk = false;
    for (const auto& s : v) {
        if (s == "Attack on Titan") hasAot = true;
        if (s == "Shingeki no Kyojin") hasSnk = true;
    }
    CHECK(hasAot);
    CHECK(hasSnk);
    CHECK_EQ_INT(v.size(), 4);

    AnimeItem arc;
    arc.title = "Some Show - The Calamity";
    v = animeQueryVariants(arc);
    CHECK_EQ_INT(v.size(), 2);
    if (v.size() == 2) {
        CHECK_EQ_STR(v[0], "Some Show - The Calamity");
        CHECK_EQ_STR(v[1], "Some Show");
    }

    AnimeItem untitled;
    untitled.title = "Untitled";
    CHECK(animeQueryVariants(untitled).empty());

    // Partial / part suffixes.
    AnimeItem part;
    part.title = "Show Name Part 2";
    v = animeQueryVariants(part);
    CHECK_EQ_INT(v.size(), 2);
    if (v.size() == 2) CHECK_EQ_STR(v[1], "Show Name");

    // Scores.
    CHECK_EQ_INT(animeMatchScore("Bleach: Thousand-Year Blood War", 0,
                                 {"Bleach: Thousand-Year Blood War"}, 2022),
                 100);
    CHECK_EQ_INT(animeMatchScore("BLEACH", 0, {"bleach"}, 0), 100);
    CHECK_EQ_INT(animeMatchScore("Bleach", 0, {"Bleach: Thousand-Year Blood War"}, 0), 58);
    CHECK_EQ_INT(animeMatchScore("Bleach", 2004, {"Bleach: Thousand-Year Blood War"}, 2022), 58);
    CHECK_EQ_INT(animeMatchScore("Bleach", 2021, {"Bleach: Thousand-Year Blood War"}, 2022), 73);
    CHECK_EQ_INT(animeMatchScore("Jujutsu Kaisen", 0, {"The Jujutsu Kaisen Movie"}, 0), 55);
    CHECK_EQ_INT(animeMatchScore("Naruto", 2002, {"Bleach"}, 2002), 0);
    CHECK_EQ_INT(animeMatchScore("", 2020, {"Bleach"}, 2020), 0);
    CHECK_EQ_INT(animeMatchScore("Bleach", 2020, {"Bleach"}, 0), 100);  // missing item year
    CHECK_EQ_INT(animeMatchScore("Bleach", 0, {"Bleach"}, 2020), 100);  // missing candidate year
    CHECK_EQ_INT(animeMatchScore("Bleach", 2019, {"Bleach"}, 2020), 115);
    CHECK_EQ_INT(animeMatchScore("Bleach", 2018, {"Bleach"}, 2020), 100);
}

static void testResolve() {
    // --- Exact match, single request ---
    {
        MockHttpClient http;
        http.onGet(kCinemetaBase, okResponse(R"({"metas":[]})"));
        http.onGet(searchUrl("series", "Frieren: Beyond Journey's End"),
                   okResponse(R"({"metas":[{"id":"tt22248376","type":"series",
                       "name":"Frieren: Beyond Journey's End","poster":"https://p/f.jpg",
                       "releaseInfo":"2023–","imdbRating":"9.0","description":"Elf mage."}]})"));

        AnimeItem item;
        item.title = "Frieren: Beyond Journey's End";
        item.romaji = "Sousou no Frieren";
        item.year = 2023;
        item.format = "TV";
        MediaItem out;
        CHECK(resolveAnime(http, item, out));
        CHECK_EQ_STR(out.id, "tt22248376");
        CHECK_EQ_STR(out.type, "series");
        CHECK_EQ_STR(out.name, "Frieren: Beyond Journey's End");
        CHECK_EQ_STR(out.poster, "https://p/f.jpg");
        CHECK_EQ_STR(out.releaseInfo, "2023–");
        CHECK_EQ_STR(out.imdbRating, "9.0");
        CHECK_EQ_STR(out.description, "Elf mage.");
        CHECK_EQ_INT(http.getCount(searchUrl("series", "Frieren: Beyond Journey's End")), 1);
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kCinemetaBase) + "/catalog/series/top"), 1);
    }

    // --- Exact match beats a longer prefix match returned by the same search ---
    {
        MockHttpClient http;
        http.onGet(searchUrl("series", "Bleach: Thousand-Year Blood War"),
                   okResponse(R"({"metas":[
                       {"id":"tt0409591","type":"series","name":"Bleach",
                        "poster":"https://p/b.jpg","releaseInfo":"2004–2012"},
                       {"id":"tt14986444","type":"series","name":"Bleach: Thousand-Year Blood War",
                        "poster":"https://p/tybw.jpg","releaseInfo":"2022–"}]})"));

        AnimeItem item;
        item.title = "Bleach: Thousand-Year Blood War";
        item.romaji = "BLEACH: Sennen Kessen-hen";
        item.year = 2022;
        MediaItem out;
        CHECK(resolveAnime(http, item, out));
        CHECK_EQ_STR(out.id, "tt14986444");
        CHECK_EQ_STR(out.type, "series");
        CHECK_EQ_INT(http.getCount(searchUrl("series", "Bleach: Thousand-Year Blood War")), 1);
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kCinemetaBase) + "/catalog/series/top"), 1);
    }

    // --- Falls through the variants (dash and season-suffix stripping) ---
    {
        MockHttpClient http;
        http.onGet(std::string(kCinemetaBase) + "/catalog/series/top/search=",
                   okResponse(R"({"metas":[]})"));
        http.onGet(searchUrl("series", "Some Show"),
                   okResponse(R"({"metas":[{"id":"tt777","type":"series","name":"Some Show",
                       "poster":"https://p/s.jpg","releaseInfo":"2021–"}]})"));

        AnimeItem item;
        item.title = "Some Show - The Calamity Season 2";
        item.romaji = "Some Show Romaji Season 2";
        item.year = 2020;
        std::vector<std::string> v = animeQueryVariants(item);
        CHECK_EQ_INT(v.size(), 5);
        MediaItem out;
        CHECK(resolveAnime(http, item, out));
        CHECK_EQ_STR(out.id, "tt777");
        CHECK_EQ_STR(out.type, "series");
        CHECK_EQ_INT(http.getCount(searchUrl("series", "Some Show")), 1);
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kCinemetaBase) + "/catalog/series/top"), 3);
    }

    // --- Prefix-only candidate is accepted when it is the only hit ---
    {
        MockHttpClient http;
        http.onGet(searchUrl("series", "Bleach: Thousand-Year Blood War"),
                   okResponse(R"({"metas":[{"id":"tt0409591","type":"series","name":"Bleach",
                       "poster":"https://p/b.jpg","releaseInfo":"2004"}]})"));

        AnimeItem item;
        item.title = "Bleach: Thousand-Year Blood War";
        item.romaji = "BLEACH: Sennen Kessen-hen";
        item.year = 2022;
        MediaItem out;
        CHECK(resolveAnime(http, item, out));
        CHECK_EQ_STR(out.id, "tt0409591");
    }

    // --- Year bonus breaks a tie between two equal title scores ---
    {
        MockHttpClient http;
        http.onGet(searchUrl("series", "Full Metal Panic"),
                   okResponse(R"({"metas":[
                       {"id":"tt1999","type":"series","name":"Full Metal Panic",
                        "poster":"https://p/old.jpg","releaseInfo":"1999"},
                       {"id":"tt2002","type":"series","name":"Full Metal Panic!",
                        "poster":"https://p/new.jpg","releaseInfo":"2002"}]})"));

        AnimeItem item;
        item.title = "Full Metal Panic";
        item.year = 2002;
        MediaItem out;
        CHECK(resolveAnime(http, item, out));
        CHECK_EQ_STR(out.id, "tt2002");
    }

    // --- Movie uses the movie catalogue, never series ---
    {
        MockHttpClient http;
        http.onGet(std::string(kCinemetaBase) + "/catalog/series/top/search=",
                   okResponse(R"({"metas":[]})"));
        http.onGet(searchUrl("movie", "A Silent Voice"),
                   okResponse(R"({"metas":[{"id":"tt5323662","type":"movie",
                       "name":"A Silent Voice","poster":"https://p/a.jpg","releaseInfo":"2016"}]})"));

        AnimeItem item;
        item.title = "A Silent Voice";
        item.format = "MOVIE";
        item.isMovie = true;
        item.year = 2016;
        MediaItem out;
        CHECK(resolveAnime(http, item, out));
        CHECK_EQ_STR(out.id, "tt5323662");
        CHECK_EQ_STR(out.type, "movie");
        CHECK_EQ_INT(http.getCount(searchUrl("movie", "A Silent Voice")), 1);
        CHECK_EQ_INT(http.getCount(searchUrl("series", "A Silent Voice")), 0);
    }

    // --- No match / posterless / missing year are rejected ---
    {
        MockHttpClient http;
        http.onGet(kCinemetaBase, okResponse(R"({"metas":"garbage"})"));
        AnimeItem item;
        item.title = "Completely Unknown Show";
        MediaItem out;
        CHECK(!resolveAnime(http, item, out));
        CHECK_EQ_INT(http.totalRequestsMatching(kCinemetaBase), 1);
    }
    {
        MockHttpClient http;
        http.onGet(searchUrl("series", "Exact Show"),
                   okResponse(R"({"metas":[{"id":"tt1","type":"series","name":"Exact Show",
                       "poster":"","releaseInfo":"2021"}]})"));
        AnimeItem item;
        item.title = "Exact Show";
        item.year = 2021;
        MediaItem out;
        CHECK(!resolveAnime(http, item, out));
    }
    {
        MockHttpClient http;
        http.onGet(std::string(kCinemetaBase) + "/catalog/series/top/search=",
                   okResponse(R"({"metas":[{"id":"tt2","type":"series","name":"Something Else",
                       "poster":"https://p/x.jpg","releaseInfo":"2020"}]})"));
        AnimeItem item;
        item.title = "Completely Different";
        MediaItem out;
        CHECK(!resolveAnime(http, item, out));
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kCinemetaBase) + "/catalog/series/top"), 1);
    }
    {
        // No usable titles at all: no request.
        MockHttpClient http;
        AnimeItem item;
        item.title = "Untitled";
        MediaItem out;
        CHECK(!resolveAnime(http, item, out));
        CHECK_EQ_INT(http.totalRequestsMatching(kCinemetaBase), 0);
    }

    // --- The variant list is capped at 5, so no more than 5 Cinemeta requests happen ---
    {
        MockHttpClient http;
        http.onGet(kCinemetaBase, okResponse(R"({"metas":[]})"));
        AnimeItem item;
        item.title = "Alpha - Beta Season 2";
        item.romaji = "Gamma Season 2";
        std::vector<std::string> v = animeQueryVariants(item);
        CHECK_EQ_INT(v.size(), 5);
        MediaItem out;
        CHECK(!resolveAnime(http, item, out));
        CHECK_EQ_INT(http.totalRequestsMatching(kCinemetaBase), 5);
    }
}

static const char* const kDetailJson = R"JSON({
  "data": {"Media": {
    "id": 21, "idMal": 21, "isAdult": false, "format": "TV",
    "title": {"romaji": "One Piece", "english": "One Piece"},
    "coverImage": {"extraLarge": "https://img/op.jpg"},
    "description": "<p>Pirates.</p>", "status": "RELEASING", "episodes": 4,
    "seasonYear": 1999, "averageScore": 88, "siteUrl": "https://anilist.co/anime/21",
    "externalLinks": [
      {"id": 1, "site": "Crunchyroll", "url": "https://www.crunchyroll.com/one-piece", "type": "STREAMING"},
      {"id": 2, "site": "Netflix", "url": "https://www.netflix.com/title/1", "type": "STREAMING"},
      {"id": 3, "site": "Crunchyroll", "url": "https://www.crunchyroll.com/one-piece-2", "type": "STREAMING"},
      {"id": 4, "site": "MyAnimeList", "url": "https://myanimelist.net/anime/21", "type": "INFORMATION"},
      {"id": 5, "site": "Bad", "url": "ftp://example/x", "type": "STREAMING"}
    ],
    "streamingEpisodes": [
      {"title": "Episode 1 - I'm Luffy!", "url": "https://www.crunchyroll.com/one-piece/ep-1", "site": "Crunchyroll"},
      {"title": "Special - Beach Day", "url": "https://www.hidive.com/one-piece/2", "site": "HIDIVE"},
      {"title": "Episode 3 - Finale", "url": "https://www.hidive.com/one-piece/3", "site": "HIDIVE"}
    ]
  }}
})JSON";

static void testParseDetail() {
    AnimeDetail d;
    CHECK(!parseAnimeDetailResponse("", d));
    CHECK(!parseAnimeDetailResponse("not json", d));
    CHECK(!parseAnimeDetailResponse(R"({"errors":[{"message":"boom"}]})", d));
    CHECK(!parseAnimeDetailResponse(R"({"data":{"Media":null}})", d));
    CHECK(!parseAnimeDetailResponse(
        R"({"data":{"Media":{"id":9,"isAdult":true,"format":"TV","title":{"romaji":"X"}}}})", d));
    CHECK(!parseAnimeDetailResponse(
        R"({"data":{"Media":{"id":9,"isAdult":false,"format":"MANGA","title":{"romaji":"X"}}}})", d));

    CHECK(parseAnimeDetailResponse(kDetailJson, d));
    CHECK(d.valid);
    if (!d.valid) return;
    CHECK_EQ_INT(d.item.id, 21);
    CHECK_EQ_STR(d.item.title, "One Piece");
    CHECK_EQ_STR(d.siteUrl, "https://anilist.co/anime/21");
    CHECK_EQ_INT(d.episodes.size(), 4);
    CHECK_EQ_INT(d.watchLinks.size(), 3);  // Crunchyroll once, Netflix, HIDIVE (from streamingEpisodes)
    if (d.watchLinks.size() == 3) {
        CHECK_EQ_STR(d.watchLinks[0].site, "Crunchyroll");
        CHECK_EQ_STR(d.watchLinks[0].url, "https://www.crunchyroll.com/one-piece");
        CHECK_EQ_STR(d.watchLinks[1].site, "Netflix");
        CHECK_EQ_STR(d.watchLinks[1].url, "https://www.netflix.com/title/1");
        CHECK_EQ_STR(d.watchLinks[2].site, "HIDIVE");
        CHECK_EQ_STR(d.watchLinks[2].url, "https://www.hidive.com/one-piece/2");
    }
    if (d.episodes.size() == 4) {
        CHECK_EQ_INT(d.episodes[0].number, 1);
        CHECK_EQ_STR(d.episodes[0].title, "Episode 1 - I'm Luffy!");
        CHECK_EQ_STR(d.episodes[0].watchUrl, "https://www.crunchyroll.com/one-piece/ep-1");
        CHECK_EQ_STR(d.episodes[0].site, "Crunchyroll");
        CHECK_EQ_INT(d.episodes[1].number, 2);  // no number in the title -> array order
        CHECK_EQ_STR(d.episodes[1].title, "Special - Beach Day");
        CHECK_EQ_STR(d.episodes[1].site, "HIDIVE");
        CHECK_EQ_STR(d.episodes[2].title, "Episode 3 - Finale");
        CHECK_EQ_STR(d.episodes[3].title, "Episode 4");  // gap filled from the episode count
        CHECK(d.episodes[3].watchUrl.empty());
    }

    // No episode count and no streaming episodes: valid entry with an empty list.
    AnimeDetail plain;
    CHECK(parseAnimeDetailResponse(
        R"({"data":{"Media":{"id":5,"isAdult":false,"format":"MOVIE","title":{"english":"Film"},"episodes":null}}})",
        plain));
    CHECK(plain.valid);
    CHECK(plain.episodes.empty());
    CHECK(plain.watchLinks.empty());
    CHECK(plain.item.isMovie);

    // A huge episode count is capped so the Switch does not build a giant list.
    AnimeDetail capped;
    CHECK(parseAnimeDetailResponse(
        R"({"data":{"Media":{"id":6,"isAdult":false,"format":"TV","title":{"romaji":"Long"},"episodes":99999}}})",
        capped));
    CHECK_EQ_INT(capped.episodes.size(), 2000);
    CHECK_EQ_INT(capped.episodes.back().number, 2000);

    // Airing show with no episode count yet: list the episodes that have aired (the ones
    // before the next airing episode).
    AnimeDetail airing;
    CHECK(parseAnimeDetailResponse(
        R"({"data":{"Media":{"id":7,"isAdult":false,"format":"TV","title":{"romaji":"Airing"},"episodes":null,"nextAiringEpisode":{"episode":5,"airingAt":1900000000}}}})",
        airing));
    CHECK(airing.valid);
    CHECK_EQ_INT(airing.episodes.size(), 4);
    if (airing.episodes.size() == 4) {
        CHECK_EQ_INT(airing.episodes[0].season, 1);
        CHECK_EQ_INT(airing.episodes[0].number, 1);
        CHECK_EQ_INT(airing.episodes.back().number, 4);
    }
}

static void testFetchDetail() {
    MockHttpClient http;
    http.onPost(kEndpoint, okResponse(kDetailJson));

    // Invalid id: no request and an invalid result.
    AnimeDetail none = fetchAnimeDetail(http, 0);
    CHECK(!none.valid);
    CHECK_EQ_STR(http.lastPostBody(kEndpoint), "");

    AnimeDetail d = fetchAnimeDetail(http, 21);
    CHECK(d.valid);
    CHECK_EQ_INT(d.episodes.size(), 4);
    const nlohmann::json body = parseJson(http.lastPostBody(kEndpoint));
    const nlohmann::json vars = body["variables"];
    CHECK_EQ_INT(vars["id"], 21);
    const std::string queryText = body["query"].get<std::string>();
    CHECK(queryText.find("Media(id: $id, type: ANIME)") != std::string::npos);
    CHECK(queryText.find("streamingEpisodes") != std::string::npos);
    CHECK(queryText.find("externalLinks") != std::string::npos);
    CHECK(queryText.find("siteUrl") != std::string::npos);
    CHECK(queryText.find("__MEDIA_FIELDS__") == std::string::npos);

    HttpResponse fail;
    fail.code = 500;
    http.onPost(kEndpoint, fail);
    CHECK(!fetchAnimeDetail(http, 21).valid);
    http.onPost(kEndpoint, okResponse(R"({"errors":[{"message":"Not Found"}]})"));
    CHECK(!fetchAnimeDetail(http, 21).valid);
}

static Episode cinemetaEpisode(int season, int episode, const std::string& name,
                               const std::string& released) {
    Episode e;
    e.season = season;
    e.episode = episode;
    e.name = name;
    e.released = released;
    return e;
}

static void testBuildEpisodeList() {
    // Jujutsu Kaisen style: one AniList entry (Season 1, 24 eps, 2020) and a Cinemeta entry
    // with specials plus Seasons 1 (24) and 2 (23). The list gets every season, skips the
    // specials, keeps the Cinemeta names and the AniList official link on Season 1.
    AnimeDetail d;
    d.valid = true;
    d.item.id = 113415;
    d.item.title = "JUJUTSU KAISEN";
    d.item.format = "TV";
    d.item.episodes = 24;
    d.item.year = 2020;
    for (int n = 1; n <= 24; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "Episode " + std::to_string(n) + " - AniList";
        if (n == 1) {
            ep.watchUrl = "https://www.crunchyroll.com/jjk/ep-1";
            ep.site = "Crunchyroll";
        }
        d.episodes.push_back(ep);
    }
    std::vector<Episode> cine;
    cine.push_back(cinemetaEpisode(0, 1, "Special", "2020-01-01T00:00:00.000Z"));
    for (int n = 1; n <= 24; ++n) {
        cine.push_back(cinemetaEpisode(1, n, "S1 title " + std::to_string(n), "2020-10-03T00:00:00.000Z"));
    }
    for (int n = 1; n <= 23; ++n) {
        cine.push_back(cinemetaEpisode(2, n, "S2 title " + std::to_string(n), "2023-07-05T00:00:00.000Z"));
    }
    // IMDb placeholder season: one unnamed "Episode 1" with no air date, skipped.
    cine.push_back(cinemetaEpisode(4, 1, "Episode 1", ""));
    int opened = 0;
    std::vector<AnimeEpisode> full = buildAnimeEpisodeList(d, cine, &opened);
    CHECK_EQ_INT(opened, 1);
    CHECK_EQ_INT(full.size(), 47);
    if (full.size() == 47) {
        CHECK_EQ_INT(full[0].season, 1);
        CHECK_EQ_INT(full[0].number, 1);
        CHECK_EQ_STR(full[0].title, "S1 title 1");  // Cinemeta name wins over the AniList title
        CHECK_EQ_STR(full[0].watchUrl, "https://www.crunchyroll.com/jjk/ep-1");
        CHECK_EQ_STR(full[0].site, "Crunchyroll");
        CHECK_EQ_INT(full[23].season, 1);
        CHECK_EQ_INT(full[23].number, 24);
        CHECK_EQ_INT(full[24].season, 2);
        CHECK_EQ_INT(full[24].number, 1);
        CHECK_EQ_STR(full[24].title, "S2 title 1");
        CHECK(full[24].watchUrl.empty());
        CHECK_EQ_INT(full[46].season, 2);
        CHECK_EQ_INT(full[46].number, 23);
    }

    // Opened "Season 2" entry: the season suffix picks Cinemeta season 2 (no season is
    // guessed as season 1), and its AniList titles and links fill gaps left by Cinemeta.
    AnimeDetail s2;
    s2.valid = true;
    s2.item.id = 145064;
    s2.item.title = "JUJUTSU KAISEN Season 2";
    s2.item.format = "TV";
    s2.item.episodes = 3;
    s2.item.year = 2023;
    for (int n = 1; n <= 3; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "AniList S2E" + std::to_string(n);
        ep.watchUrl = "https://example/ep-" + std::to_string(n);
        s2.episodes.push_back(ep);
    }
    std::vector<Episode> cine2;
    for (int n = 1; n <= 3; ++n) {
        cine2.push_back(cinemetaEpisode(1, n, "", "2020-12-05T00:00:00.000Z"));
    }
    for (int n = 1; n <= 3; ++n) {
        cine2.push_back(cinemetaEpisode(2, n, "Hidden " + std::to_string(n), "2023-07-05T00:00:00.000Z"));
    }
    opened = 0;
    full = buildAnimeEpisodeList(s2, cine2, &opened);
    CHECK_EQ_INT(opened, 2);
    CHECK_EQ_INT(full.size(), 6);
    if (full.size() == 6) {
        CHECK_EQ_INT(full[0].season, 1);
        CHECK_EQ_STR(full[0].title, "Episode 1");  // not the opened season: no AniList row
        CHECK_EQ_INT(full[3].season, 2);
        CHECK_EQ_STR(full[3].title, "Hidden 1");
        CHECK_EQ_STR(full[3].watchUrl, "https://example/ep-1");
    }

    // No season suffix ("Mugen Train Arc" style): the year picks the season even when two
    // seasons have the same episode count, and AniList fills an empty Cinemeta name.
    AnimeDetail arc;
    arc.valid = true;
    arc.item.id = 129874;
    arc.item.title = "Demon Slayer: Kimetsu no Yaiba Mugen Train Arc";
    arc.item.format = "TV";
    arc.item.episodes = 2;
    arc.item.year = 2021;
    for (int n = 1; n <= 2; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "AniList Arc E" + std::to_string(n);
        arc.episodes.push_back(ep);
    }
    std::vector<Episode> cine3;
    for (int n = 1; n <= 2; ++n) {
        cine3.push_back(cinemetaEpisode(1, n, "", "2019-04-06T00:00:00.000Z"));
    }
    for (int n = 1; n <= 2; ++n) {
        cine3.push_back(cinemetaEpisode(2, n, "", "2021-10-10T00:00:00.000Z"));
    }
    opened = 0;
    full = buildAnimeEpisodeList(arc, cine3, &opened);
    CHECK_EQ_INT(opened, 2);
    CHECK_EQ_INT(full.size(), 4);
    if (full.size() == 4) {
        CHECK_EQ_STR(full[2].title, "AniList Arc E1");
        CHECK_EQ_INT(full[2].season, 2);
    }

    // A new AniList season that Cinemeta does not list yet is added as its own season.
    AnimeDetail newer;
    newer.valid = true;
    newer.item.id = 172463;
    newer.item.title = "JUJUTSU KAISEN Season 3";
    newer.item.format = "TV";
    newer.item.episodes = 2;
    newer.item.year = 2026;
    for (int n = 1; n <= 2; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "S3 AniList " + std::to_string(n);
        newer.episodes.push_back(ep);
    }
    std::vector<Episode> cine4;
    for (int n = 1; n <= 2; ++n) {
        cine4.push_back(cinemetaEpisode(1, n, "Old S1 " + std::to_string(n), "2020-10-03T00:00:00.000Z"));
        cine4.push_back(cinemetaEpisode(2, n, "Old S2 " + std::to_string(n), "2023-07-05T00:00:00.000Z"));
    }
    opened = 0;
    full = buildAnimeEpisodeList(newer, cine4, &opened);
    CHECK_EQ_INT(opened, 3);
    CHECK_EQ_INT(full.size(), 6);
    if (full.size() == 6) {
        CHECK_EQ_INT(full[4].season, 3);
        CHECK_EQ_INT(full[4].number, 1);
        CHECK_EQ_STR(full[4].title, "S3 AniList 1");
    }

    // An episode count from AniList beyond Cinemeta extends the opened season.
    AnimeDetail longer = d;
    longer.item.episodes = 26;
    longer.episodes.clear();
    for (int n = 1; n <= 26; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "Extra " + std::to_string(n);
        longer.episodes.push_back(ep);
    }
    opened = 0;
    full = buildAnimeEpisodeList(longer, cine, &opened);
    CHECK_EQ_INT(opened, 1);
    CHECK_EQ_INT(full.size(), 49);  // 26 + 23
    if (full.size() == 49) {
        CHECK_EQ_INT(full[24].season, 1);
        CHECK_EQ_INT(full[24].number, 25);
        CHECK_EQ_STR(full[24].title, "Extra 25");
        CHECK_EQ_INT(full[26].season, 2);
    }

    // A real one-episode season (with a name and air date) is kept.
    std::vector<Episode> oneShot = cine;
    oneShot.pop_back();  // drop the placeholder
    oneShot.push_back(cinemetaEpisode(4, 1, "Bonus", "2025-01-01T00:00:00.000Z"));
    opened = 0;
    full = buildAnimeEpisodeList(d, oneShot, &opened);
    CHECK_EQ_INT(full.size(), 48);  // 24 + 23 + 1
    if (full.size() == 48) {
        CHECK_EQ_INT(full[47].season, 4);
        CHECK_EQ_STR(full[47].title, "Bonus");
    }

    // No Cinemeta episodes: the AniList list is kept as season 1.
    std::vector<Episode> none;
    opened = 0;
    full = buildAnimeEpisodeList(d, none, &opened);
    CHECK_EQ_INT(opened, 1);
    CHECK_EQ_INT(full.size(), 24);
    if (!full.empty()) CHECK_EQ_INT(full[0].season, 1);
}

static AddonManifest subtitleAddon(const std::string& id, const std::string& name, const std::string& baseUrl) {
    AddonManifest m;
    m.id = id;
    m.name = name;
    m.manifestUrl = baseUrl + "manifest.json";
    m.baseUrl = baseUrl;
    m.types = {"movie", "series"};
    m.resources = {"subtitles"};
    return m;
}

static void testAnimeEpisodePlaySubtitles() {
    // Jujutsu Kaisen style show matched to tt12343534: Cinemeta specials plus seasons 1 (24),
    // 2 (23) and 3 (12).
    std::vector<Episode> cine;
    cine.push_back(cinemetaEpisode(0, 1, "Special", "2021-01-01T00:00:00.000Z"));
    for (int n = 1; n <= 24; ++n) {
        cine.push_back(cinemetaEpisode(1, n, "S1 title " + std::to_string(n), "2020-10-03T00:00:00.000Z"));
    }
    for (int n = 1; n <= 23; ++n) {
        cine.push_back(cinemetaEpisode(2, n, "Hidden " + std::to_string(n), "2023-07-05T00:00:00.000Z"));
    }
    for (int n = 1; n <= 12; ++n) {
        cine.push_back(cinemetaEpisode(3, n, "S3 title " + std::to_string(n), "2026-01-01T00:00:00.000Z"));
    }

    // Opened AniList entry "Jujutsu Kaisen Season 2" (23 episodes).
    AnimeDetail s2;
    s2.valid = true;
    s2.item.id = 145064;
    s2.item.title = "JUJUTSU KAISEN Season 2";
    s2.item.format = "TV";
    s2.item.episodes = 23;
    s2.item.year = 2023;
    for (int n = 1; n <= 23; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "AniList S2E" + std::to_string(n);
        s2.episodes.push_back(ep);
    }
    int opened = 0;
    bool merged = false;
    std::vector<AnimeEpisode> full = buildAnimeEpisodeList(s2, cine, &opened, &merged);
    CHECK(merged);
    CHECK_EQ_INT(opened, 2);
    CHECK_EQ_INT(full.size(), 24 + 23 + 12);
    // The season 2 episode 5 row plays Cinemeta tt12343534 season 2 episode 5.
    const AnimeEpisode* row = nullptr;
    for (const AnimeEpisode& ep : full) {
        if (ep.season == 2 && ep.number == 5) row = &ep;
    }
    CHECK(row != nullptr);
    if (row) {
        const Episode* hit = animeEpisodePlay(cine, *row, merged);
        CHECK(hit != nullptr);
        if (hit) {
            CHECK_EQ_INT(hit->season, 2);
            CHECK_EQ_INT(hit->episode, 5);
            CHECK_EQ_STR(hit->name, "Hidden 5");
            const std::string key = ProgressStore::episodeKey("tt12343534", hit->season, hit->episode);
            CHECK_EQ_STR(key, "tt12343534:2:5");

            // The subtitle add-ons are asked for subtitles/series/tt12343534%3A2%3A5.json
            // (same key as the streams), and an English track sorts first for auto-select.
            MockHttpClient http;
            const std::string osBase = "https://opensubtitles-v3.strem.io/";
            const std::string subBase = "https://subsource.example/";
            http.onGet(osBase + "subtitles/series/tt12343534%3A2%3A5.json", okResponse(R"JSON({
                "subtitles": [
                  {"url": "https://subs.example/es.srt", "lang": "spa", "id": "spanish-track"},
                  {"url": "https://subs.example/en.srt", "lang": "eng", "id": "Jujutsu Kaisen S02E05"}
                ]})JSON"));
            http.onGet(subBase + "subtitles/series/tt12343534%3A2%3A5.json", okResponse(R"JSON({
                "subtitles": [{"url": "https://subs.example/subs_en.srt", "lang": "en", "id": "subsource-english"}]})JSON"));
            std::vector<AddonManifest> addons = {
                subtitleAddon("org.stremio.opensubtitlesv3", "OpenSubtitles v3", osBase),
                subtitleAddon("community.subsource", "SubSource", subBase),
            };
            int failed = -1;
            const std::vector<SubtitleTrack> tracks =
                fetchSubtitles(http, addons, "series", key, nullptr, &failed);
            CHECK_EQ_INT(failed, 0);
            CHECK_EQ_INT(tracks.size(), 3);
            if (tracks.size() == 3) {
                CHECK_EQ_STR(subtitleLanguageName(tracks[0].lang), "English");
                CHECK_EQ_STR(tracks[0].addonName, "OpenSubtitles v3");
                CHECK_EQ_STR(tracks[0].label, "Jujutsu Kaisen S02E05");
                CHECK_EQ_STR(subtitleLanguageName(tracks[1].lang), "English");
                CHECK_EQ_STR(tracks[1].addonName, "SubSource");
                CHECK_EQ_STR(subtitleLanguageName(tracks[2].lang), "Spanish");
            }
            CHECK_EQ_INT(http.getCount(osBase + "subtitles/series/tt12343534%3A2%3A5.json"), 1);
            CHECK_EQ_INT(http.getCount(subBase + "subtitles/series/tt12343534%3A2%3A5.json"), 1);
        }
    }

    // AniList entry with more episodes than its Cinemeta season: the extra rows are not in
    // the catalogue and must not play another season's episode (or a special).
    AnimeDetail s1 = s2;
    s1.item.title = "JUJUTSU KAISEN";
    s1.item.year = 2020;
    s1.item.episodes = 26;  // Cinemeta season 1 stops at 24
    s1.episodes.clear();
    for (int n = 1; n <= 26; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "AniList S1E" + std::to_string(n);
        s1.episodes.push_back(ep);
    }
    merged = false;
    full = buildAnimeEpisodeList(s1, cine, &opened, &merged);
    CHECK(merged);
    CHECK_EQ_INT(opened, 1);
    CHECK_EQ_INT(full.size(), 26 + 23 + 12);
    if (full.size() >= 26) {
        CHECK_EQ_INT(full[24].season, 1);
        CHECK_EQ_INT(full[24].number, 25);
        CHECK(animeEpisodePlay(cine, full[24], merged) == nullptr);
        const Episode* first = animeEpisodePlay(cine, full[0], merged);
        CHECK(first != nullptr);
        if (first) {
            CHECK_EQ_INT(first->season, 1);
            CHECK_EQ_INT(first->episode, 1);
        }
    }

    // A new AniList season that Cinemeta does not list yet: its rows give nullptr (no
    // stream and no subtitles) instead of another season's episode.
    AnimeDetail s4 = s2;
    s4.item.id = 172463;
    s4.item.title = "JUJUTSU KAISEN Season 4";
    s4.item.episodes = 2;
    s4.episodes.clear();
    for (int n = 1; n <= 2; ++n) {
        AnimeEpisode ep;
        ep.number = n;
        ep.season = 1;
        ep.title = "S4 AniList " + std::to_string(n);
        s4.episodes.push_back(ep);
    }
    merged = false;
    full = buildAnimeEpisodeList(s4, cine, &opened, &merged);
    CHECK(merged);
    CHECK_EQ_INT(opened, 4);
    CHECK_EQ_INT(full.size(), 24 + 23 + 12 + 2);
    if (full.size() == 61) {
        CHECK_EQ_INT(full[59].season, 4);
        CHECK_EQ_INT(full[59].number, 1);
        CHECK(animeEpisodePlay(cine, full[59], merged) == nullptr);
    }

    // AniList-only list (no Cinemeta episodes): the title's season number is used for the
    // episode key, so a "Season 2" entry asks the subtitle add-ons for tt...:2:N.
    std::vector<Episode> none;
    AnimeDetail s2Only = s2;
    merged = true;
    full = buildAnimeEpisodeList(s2Only, none, &opened, &merged);
    CHECK(!merged);
    CHECK_EQ_INT(opened, 2);
    CHECK_EQ_INT(full.size(), 23);
    if (!full.empty()) {
        CHECK_EQ_INT(full[0].season, 2);
        CHECK_EQ_INT(full[0].number, 1);
    }
    AnimeDetail plain = s2;
    plain.item.title = "Frieren: Beyond Journey's End";
    merged = true;
    full = buildAnimeEpisodeList(plain, none, &opened, &merged);
    CHECK(!merged);
    CHECK_EQ_INT(opened, 1);
    if (!full.empty()) CHECK_EQ_INT(full[0].season, 1);

    // AniList-only fallback: season 1 first, then any real season by episode number, then
    // by position; specials (season 0) are never picked.
    std::vector<Episode> specialsOnly;
    specialsOnly.push_back(cinemetaEpisode(0, 1, "Special 1", "2021-01-01T00:00:00.000Z"));
    specialsOnly.push_back(cinemetaEpisode(0, 2, "Special 2", "2021-01-02T00:00:00.000Z"));
    AnimeEpisode row1;
    row1.season = 1;
    row1.number = 1;
    CHECK(animeEpisodePlay(specialsOnly, row1, false) == nullptr);
    CHECK(animeEpisodePlay(specialsOnly, row1, true) == nullptr);
    std::vector<Episode> onlyS2;
    onlyS2.push_back(cinemetaEpisode(2, 1, "S2E1", "2023-07-05T00:00:00.000Z"));
    onlyS2.push_back(cinemetaEpisode(2, 2, "S2E2", "2023-07-06T00:00:00.000Z"));
    const Episode* fb = animeEpisodePlay(onlyS2, row1, false);
    CHECK(fb != nullptr);
    if (fb) {
        CHECK_EQ_INT(fb->season, 2);
        CHECK_EQ_INT(fb->episode, 1);
    }
    CHECK(animeEpisodePlay(onlyS2, row1, true) == nullptr);  // merged lists stay exact
    std::vector<Episode> pos;
    pos.push_back(cinemetaEpisode(0, 1, "Special", "2021-01-01T00:00:00.000Z"));
    pos.push_back(cinemetaEpisode(2, 7, "A", "2023-07-05T00:00:00.000Z"));
    pos.push_back(cinemetaEpisode(2, 8, "B", "2023-07-06T00:00:00.000Z"));
    AnimeEpisode row2;
    row2.season = 1;
    row2.number = 2;
    const Episode* byPos = animeEpisodePlay(pos, row2, false);
    CHECK(byPos != nullptr);
    if (byPos) CHECK_EQ_INT(byPos->episode, 8);  // second regular episode (specials skipped)
}

static void testTmdbFallback() {
    AnimeItem item;
    item.id = 154587;
    item.title = "Frieren: Beyond Journey's End";
    item.romaji = "Sousou no Frieren";
    item.format = "TV";
    item.isMovie = false;
    item.year = 2023;

    // Blank key: no request, no match.
    {
        MockHttpClient http;
        MediaItem out;
        CHECK(!resolveAnimeViaTmdb(http, "", item, out));
        CHECK(!resolveAnimeViaTmdb(http, "   ", item, out));
        CHECK_EQ_INT(http.totalRequestsMatching(kTmdbBase), 0);
    }

    // Search hit + details with an IMDb id: fills the MediaItem the stream pipeline uses.
    {
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/search/tv?api_key=test-key&query=", okResponse(R"JSON({
            "results": [
              {"id": 1, "name": "Unrelated Show", "first_air_date": "2001-01-01"},
              {"id": 209867, "name": "Frieren: Beyond Journey's End", "first_air_date": "2023-09-29", "poster_path": "/f.jpg"}
            ]})JSON"));
        http.onGet(std::string(kTmdbBase) + "/tv/209867?api_key=test-key", okResponse(R"JSON({
            "id": 209867, "name": "Frieren: Beyond Journey's End", "poster_path": "/f.jpg",
            "first_air_date": "2023-09-29", "overview": "An elf mage.",
            "external_ids": {"imdb_id": "tt22248376"}})JSON"));
        MediaItem out;
        CHECK(resolveAnimeViaTmdb(http, "test-key", item, out));
        CHECK_EQ_STR(out.id, "tt22248376");
        CHECK_EQ_STR(out.type, "series");
        CHECK_EQ_STR(out.name, "Frieren: Beyond Journey's End");
        CHECK_EQ_STR(out.releaseInfo, "2023");
        CHECK_EQ_STR(out.poster, "https://image.tmdb.org/t/p/w500/f.jpg");
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/search/tv"), 1);  // exact hit stops
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/tv/209867"), 1);
    }

    // Anime film: /search/movie and /movie/{id}, with the top-level imdb_id.
    {
        AnimeItem film;
        film.id = 131573;
        film.title = "JUJUTSU KAISEN 0";
        film.romaji = "Jujutsu Kaisen 0 Movie";
        film.format = "MOVIE";
        film.isMovie = true;
        film.year = 2021;
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/search/movie?api_key=test-key&query=", okResponse(R"JSON({
            "results": [{"id": 810693, "title": "Jujutsu Kaisen 0", "release_date": "2021-12-24"}]})JSON"));
        http.onGet(std::string(kTmdbBase) + "/movie/810693?api_key=test-key", okResponse(R"JSON({
            "id": 810693, "title": "Jujutsu Kaisen 0", "release_date": "2021-12-24",
            "imdb_id": "tt14331144"})JSON"));
        MediaItem out;
        CHECK(resolveAnimeViaTmdb(http, "test-key", film, out));
        CHECK_EQ_STR(out.id, "tt14331144");
        CHECK_EQ_STR(out.type, "movie");
        CHECK_EQ_STR(out.name, "Jujutsu Kaisen 0");
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/search/movie"), 1);
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/search/tv"), 0);
    }

    // No IMDb id on the TMDB entry: no match (the add-ons cannot use a TMDB-only id).
    {
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/search/tv?api_key=test-key&query=", okResponse(R"JSON({
            "results": [{"id": 5, "name": "Frieren: Beyond Journey's End", "first_air_date": "2023-09-29"}]})JSON"));
        http.onGet(std::string(kTmdbBase) + "/tv/5?api_key=test-key", okResponse(R"JSON({
            "id": 5, "name": "Frieren: Beyond Journey's End", "external_ids": {"imdb_id": null}})JSON"));
        MediaItem out;
        CHECK(!resolveAnimeViaTmdb(http, "test-key", item, out));
    }

    // No result: every query variant is tried, then no match.
    {
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/search/tv?api_key=test-key&query=", okResponse(R"({"results":[]})"));
        MediaItem out;
        CHECK(!resolveAnimeViaTmdb(http, "test-key", item, out));
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/search/tv"), 2);
    }

    // HTTP error: no match.
    {
        MockHttpClient http;
        HttpResponse fail;
        fail.code = 401;
        http.onGet(kTmdbBase, fail);
        MediaItem out;
        CHECK(!resolveAnimeViaTmdb(http, "test-key", item, out));
    }
}

static void testTmdbCandidates() {
    AnimeItem item;
    item.id = 154587;
    item.title = "Frieren: Beyond Journey's End";
    item.romaji = "Sousou no Frieren";
    item.format = "TV";
    item.isMovie = false;
    item.year = 2023;

    const std::string tvUrl = std::string(kTmdbBase) + "/search/tv?api_key=test-key&query=";
    const std::string movieUrl = std::string(kTmdbBase) + "/search/movie?api_key=test-key&query=";

    // Blank key: no requests, empty list.
    {
        MockHttpClient http;
        CHECK(searchAnimeTmdbCandidates(http, "", item, 6).empty());
        CHECK(searchAnimeTmdbCandidates(http, "  ", item, 0).empty());
        CHECK_EQ_INT(http.totalRequestsMatching(kTmdbBase), 0);
    }

    // Show and film hits are merged, best score first, and capped at max.
    {
        MockHttpClient http;
        http.onGet(tvUrl, okResponse(R"JSON({"results": [
            {"id": 11, "name": "Unrelated Show", "first_air_date": "2001-01-01"},
            {"id": 209867, "name": "Frieren: Beyond Journey's End", "first_air_date": "2023-09-29", "poster_path": "/f.jpg", "overview": "An elf mage."},
            {"id": 12, "name": "Frieren: Beyond Journey", "first_air_date": "2023-09-29"},
            {"id": 13, "name": "Frieren", "first_air_date": "2020-01-01"},
            {"id": 14, "name": "Totally Different", "first_air_date": "2010-01-01"}
        ]})JSON"));
        http.onGet(movieUrl, okResponse(R"JSON({"results": [
            {"id": 900, "title": "Sousou no Frieren", "release_date": "2023-06-01"}
        ]})JSON"));
        const auto found = searchAnimeTmdbCandidates(http, "test-key", item, 3);
        CHECK_EQ_INT(found.size(), 3);
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/search/tv"), 1);  // one query
        CHECK_EQ_INT(http.totalRequestsMatching(std::string(kTmdbBase) + "/search/movie"), 1);
        // Exact matches come first; the show wins the tie over the film.
        CHECK_EQ_INT(found[0].id, 209867);
        CHECK_EQ_STR(found[0].type, "series");
        CHECK_EQ_INT(found[0].year, 2023);
        CHECK_EQ_STR(found[0].posterPath, "/f.jpg");
        CHECK_EQ_STR(found[0].overview, "An elf mage.");
        CHECK_EQ_INT(found[0].score, 115);
        CHECK_EQ_INT(found[1].id, 900);
        CHECK_EQ_STR(found[1].type, "movie");
        CHECK_EQ_INT(found[1].score, 115);
    }

    // The chosen candidate turns into the MediaItem with its IMDb id.
    {
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/tv/209867?api_key=test-key", okResponse(R"JSON({
            "id": 209867, "name": "Frieren: Beyond Journey's End", "poster_path": "/f.jpg",
            "first_air_date": "2023-09-29", "overview": "An elf mage.",
            "external_ids": {"imdb_id": "tt22248376"}})JSON"));
        MediaItem out;
        CHECK(tmdbCandidateToMedia(http, "test-key", 209867, "series", out));
        CHECK_EQ_STR(out.id, "tt22248376");
        CHECK_EQ_STR(out.type, "series");
        CHECK_EQ_STR(out.name, "Frieren: Beyond Journey's End");
        CHECK_EQ_STR(out.releaseInfo, "2023");
        CHECK_EQ_STR(out.poster, "https://image.tmdb.org/t/p/w500/f.jpg");
    }
    {
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/movie/900?api_key=test-key", okResponse(R"JSON({
            "id": 900, "title": "Sousou no Frieren", "release_date": "2023-06-01",
            "imdb_id": "tt9990001"})JSON"));
        MediaItem out;
        CHECK(tmdbCandidateToMedia(http, "test-key", 900, "movie", out));
        CHECK_EQ_STR(out.id, "tt9990001");
        CHECK_EQ_STR(out.type, "movie");
        CHECK_EQ_STR(out.releaseInfo, "2023");
    }

    // No IMDb id, a failing request and bad input give false.
    {
        MockHttpClient http;
        http.onGet(std::string(kTmdbBase) + "/tv/77?api_key=test-key", okResponse(R"JSON({
            "id": 77, "name": "No IMDb", "external_ids": {"imdb_id": ""}})JSON"));
        HttpResponse fail;
        fail.code = 500;
        http.onGet(std::string(kTmdbBase) + "/tv/78?api_key=test-key", fail);
        MediaItem out;
        CHECK(!tmdbCandidateToMedia(http, "test-key", 77, "series", out));
        CHECK(!tmdbCandidateToMedia(http, "test-key", 78, "series", out));
        CHECK(!tmdbCandidateToMedia(http, "test-key", 0, "series", out));
        CHECK(!tmdbCandidateToMedia(http, "", 77, "series", out));
    }
}

static void testAnimeMatchStore() {
    const std::string path = "anime_matches_test.json";
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());

    MediaItem m;
    m.id = "tt22248376";
    m.type = "series";
    m.name = "Frieren: Beyond Journey's End";
    m.poster = "https://image.tmdb.org/t/p/w500/f.jpg";
    m.releaseInfo = "2023";
    m.description = "An elf mage.";

    AnimeMatchStore store;
    CHECK_EQ_INT(store.size(), 0);
    CHECK(store.get(154587) == nullptr);
    CHECK(!store.set(0, m, 100));  // invalid AniList id
    CHECK(!store.set(154587, MediaItem(), 100));  // empty IMDb id
    {
        MediaItem bad = m;
        bad.id = "tmdb-123";
        CHECK(!store.set(154587, bad, 100));  // not a "tt..." id
    }
    CHECK_EQ_INT(store.size(), 0);
    CHECK(store.set(154587, m, 100));
    if (const AnimeMatchEntry* e = store.get(154587)) {
        CHECK_EQ_STR(e->imdbId, "tt22248376");
        CHECK_EQ_STR(e->type, "series");
        CHECK_EQ_STR(e->name, "Frieren: Beyond Journey's End");
        CHECK_EQ_STR(e->description, "An elf mage.");
        CHECK_EQ_INT(e->savedAt, 100);
    } else {
        CHECK(false);
    }

    // A new pick replaces the old match for the same AniList id.
    MediaItem film;
    film.id = "tt14331144";
    film.type = "movie";
    film.name = "Jujutsu Kaisen 0";
    CHECK(store.set(154587, film, 200));
    CHECK_EQ_INT(store.size(), 1);
    if (const AnimeMatchEntry* e = store.get(154587)) {
        CHECK_EQ_STR(e->imdbId, "tt14331144");
        CHECK_EQ_STR(e->type, "movie");
        CHECK_EQ_INT(e->savedAt, 200);
    }
    CHECK(store.set(999, m, 300));
    CHECK_EQ_INT(store.size(), 2);
    CHECK(!store.save("no_such_dir/matches.json"));

    // Save, reload, and read the same choices back.
    CHECK(store.save(path));
    AnimeMatchStore loaded;
    CHECK(loaded.load(path));
    CHECK_EQ_INT(loaded.size(), 2);
    if (const AnimeMatchEntry* e = loaded.get(154587)) {
        CHECK_EQ_STR(e->imdbId, "tt14331144");
        CHECK_EQ_STR(e->type, "movie");
        CHECK_EQ_STR(e->name, "Jujutsu Kaisen 0");
        CHECK_EQ_INT(e->savedAt, 200);
    } else {
        CHECK(false);
    }
    CHECK(loaded.get(12345) == nullptr);
    CHECK(loaded.remove(154587));
    CHECK(!loaded.remove(154587));
    CHECK_EQ_INT(loaded.size(), 1);
    CHECK(loaded.get(154587) == nullptr);

    // The store keeps the newest kMaxEntries matches.
    {
        AnimeMatchStore capped;
        for (size_t i = 0; i < AnimeMatchStore::kMaxEntries + 5; ++i) {
            capped.set(1000 + static_cast<int>(i), m, static_cast<long long>(i + 1));
        }
        CHECK_EQ_INT(capped.size(), AnimeMatchStore::kMaxEntries);
        CHECK(capped.get(1000) == nullptr);  // oldest dropped
        CHECK(capped.get(1004) == nullptr);
        CHECK(capped.get(1005) != nullptr);
    }

    // Bad JSON, a missing list and a missing file start empty.
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (f) {
            std::fputs("{not json", f);
            std::fclose(f);
        }
        AnimeMatchStore bad;
        CHECK(!bad.load(path));
        CHECK_EQ_INT(bad.size(), 0);
    }
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (f) {
            std::fputs("{\"version\":1}", f);
            std::fclose(f);
        }
        AnimeMatchStore nolist;
        CHECK(!nolist.load(path));
        CHECK_EQ_INT(nolist.size(), 0);
    }
    {
        AnimeMatchStore missing;
        CHECK(!missing.load("anime_matches_missing.json"));
        CHECK_EQ_INT(missing.size(), 0);
    }
    // Entries with a bad id or IMDb id are skipped on load.
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (f) {
            std::fputs("{\"version\":1,\"matches\":[{\"anilistId\":0,\"imdbId\":\"tt1\"},"
                       "{\"anilistId\":5,\"imdbId\":\"bad\"},"
                       "{\"anilistId\":6,\"imdbId\":\"tt0000006\",\"type\":\"movie\"}]}",
                       f);
            std::fclose(f);
        }
        AnimeMatchStore filtered;
        CHECK(filtered.load(path));
        CHECK_EQ_INT(filtered.size(), 1);
        const AnimeMatchEntry* e = filtered.get(6);
        CHECK(e != nullptr);
        if (e) {
            CHECK_EQ_STR(e->imdbId, "tt0000006");
            CHECK_EQ_STR(e->type, "movie");
        }
    }
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
}

static void testAddonManifest() {
    AddonManifest m = anilistAddonManifest();
    CHECK_EQ_STR(m.id, "community.anilist");
    CHECK_EQ_STR(m.name, "AniList Anime");
    CHECK(m.hasResource("catalog"));
    CHECK(m.hasResource("meta"));
    CHECK(!m.hasResource("stream"));  // catalogue add-on only
    CHECK(!m.hasResource("subtitles"));
    CHECK(m.hasType("series"));
    CHECK(m.hasType("movie"));
    CHECK(isAnilistAddonId(m.id));
    CHECK(isAnilistAddonId("community.anilist"));
    CHECK(!isAnilistAddonId("community.hdhub"));
    CHECK(!isAnilistAddonId(""));
}

int main() {
    testParse();
    testSeasons();
    testFetchList();
    testGenreAndSearch();
    testParseDetail();
    testFetchDetail();
    testBuildEpisodeList();
    testAnimeEpisodePlaySubtitles();
    testTmdbFallback();
    testTmdbCandidates();
    testAnimeMatchStore();
    testAddonManifest();
    testDisplayMeta();
    testMatchingHelpers();
    testResolve();

    std::printf("test_anilist: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
