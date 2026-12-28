// AniList anime catalogues, search, and title resolution for the Vidiio Switch port.
// AniList's public GraphQL API needs no key, but only answers POST requests.
//
// Playback uses the normal Stremio/Cinemeta pipeline: resolveAnime() maps an AniList title
// onto a Cinemeta (IMDb) entry, the same way the Android app maps it onto TMDB.
#pragma once

#include "addons.h"
#include "http.h"
#include "models.h"
#include <string>
#include <vector>

// One anime title from AniList, trimmed to what the Switch UI shows.
struct AnimeItem {
    int id = 0;                 // AniList id
    int idMal = 0;              // MyAnimeList id, 0 when unknown
    std::string title;          // English title, else romaji, else native, else "Untitled"
    std::string romaji;         // romaji title (may be empty)
    std::string poster;         // coverImage.extraLarge, else large
    std::string banner;         // bannerImage (may be empty)
    std::string description;    // plain text, HTML stripped, whitespace collapsed
    int year = 0;               // seasonYear, else startDate.year, 0 when unknown
    int episodes = 0;           // 0 when unknown
    int duration = 0;           // minutes per episode, 0 when unknown
    double score = 0.0;         // 0-10, one decimal; 0 when unrated
    std::string format;         // "TV", "MOVIE", "ONA", ...
    std::string status;         // "RELEASING", "FINISHED", ...
    std::string genres;         // comma separated
    bool isMovie = false;       // format == "MOVIE"
    int nextEpisode = 0;        // nextAiringEpisode.episode, 0 when none
    long long nextAiringAt = 0; // nextAiringEpisode.airingAt, unix seconds
    std::string namiId;         // Nami Catalogs item ("kitsu:7442"): the AniList id is resolved on open
    std::string imdbId;         // exact IMDb id from the Nami meta ("tt2560140"), else empty
};

enum class AnimeSection {
    Trending,
    Popular,
    TopRated,
    ThisSeason,
    NextSeason,
    Airing,
    Count  // number of sections; not a real section
};

// "Trending", "Popular", "Top Rated", "This Season", "Next Season", "Airing Now".
const char* animeSectionLabel(AnimeSection section);

// AniList broadcast season ("WINTER", "SPRING", "SUMMER", "FALL") for a unix time and its year.
// nowUnix < 0 uses the current clock.
std::string animeSeasonAt(long long nowUnix, int& year);
// The season after animeSeasonAt(), rolling the year from FALL to WINTER.
std::string animeNextSeasonAt(long long nowUnix, int& year);

// Parse a GraphQL response ({"data":{"Page":{"media":[...]}}}). Adult titles, entries without an
// id, and formats that are not a watchable show or film are dropped. Invalid JSON or a non-empty
// "errors" array gives an empty list. Never throws.
std::vector<AnimeItem> parseAnimeResponse(const std::string& json);

// Fetch one discovery list. page is clamped to >= 1, perPage to 1..50.
std::vector<AnimeItem> fetchAnimeList(HttpClient& http,
                                      AnimeSection section,
                                      int page = 1,
                                      int perPage = 20,
                                      long long nowUnix = -1);

// Most popular titles in one genre (e.g. "Action").
std::vector<AnimeItem> fetchAnimeGenre(HttpClient& http,
                                       const std::string& genre,
                                       int page = 1,
                                       int perPage = 20);

// Title search. A blank query returns an empty list without a request.
std::vector<AnimeItem> searchAnime(HttpClient& http,
                                   const std::string& query,
                                   int perPage = 20);

// --- Anime detail: episode list and official watch links ---

// One official streaming service page for an anime (AniList externalLinks type STREAMING,
// else the first streamingEpisodes link for that service).
struct AnimeWatchLink {
    std::string site;  // e.g. "Crunchyroll"
    std::string url;   // official page on that service
};

// One episode row: season and number, title and the official episode page when AniList has one.
struct AnimeEpisode {
    int number = 0;
    int season = 1;        // season number (1 for a single AniList entry)
    std::string title;     // Cinemeta episode name, else streamingEpisodes title, else "Episode N"
    std::string watchUrl;  // official episode page (may be empty)
    std::string site;      // service for watchUrl (may be empty)
};

// Full AniList entry for the anime detail page.
struct AnimeDetail {
    bool valid = false;                      // false when the request or parse failed
    AnimeItem item;
    std::string siteUrl;                     // AniList page
    std::vector<AnimeEpisode> episodes;      // 1..N; empty when the episode count is unknown
    std::vector<AnimeWatchLink> watchLinks;  // official streaming services, no duplicates
};

// Expand an AniList detail with the matched Cinemeta (IMDb) episode list, which holds every
// season of the show. Each Cinemeta season (season >= 1) becomes one season group; the
// opened AniList entry fills missing titles and its official episode links on the season
// its title suffix, year and episode count point at (else season 1), and its episode count
// extends that season when AniList lists more episodes. With no usable Cinemeta seasons
// the AniList episodes are kept: numbered with the season in the title ("... Season 2"
// -> season 2), else season 1, so stream and subtitle add-on keys use that season.
// `openedSeasonOut` (optional) receives the season number of the opened AniList entry.
// `mergedOut` (optional) receives true when the rows carry Cinemeta season and episode
// numbers, false for an AniList-only list.
std::vector<AnimeEpisode> buildAnimeEpisodeList(const AnimeDetail& detail,
                                                const std::vector<Episode>& cinemeta,
                                                int* openedSeasonOut = nullptr,
                                                bool* mergedOut = nullptr);

// The Cinemeta (IMDb) episode to play for one anime episode row. An exact season and
// episode match always wins: a merged list row plays that episode, so the stream and
// subtitle add-ons get its "tt...:season:episode" key. A list merged from Cinemeta
// seasons only plays exact matches: an AniList episode with no Cinemeta entry (not aired
// there yet, or Cinemeta lags) returns nullptr instead of another season's stream and
// subtitles. Only an AniList-only list (mergedFromCinemeta false) falls back to a
// season-1 number match, then any season with that episode number, then by position.
// Returns a pointer into `cinemeta`, or nullptr. Never throws.
const Episode* animeEpisodePlay(const std::vector<Episode>& cinemeta,
                                const AnimeEpisode& episode,
                                bool mergedFromCinemeta);

// Parse {"data":{"Media":{...}}}. Adult titles, missing ids, unwatchable formats and
// GraphQL errors return false. Never throws.
bool parseAnimeDetailResponse(const std::string& json, AnimeDetail& out);

// Fetch the full AniList entry (one Media GraphQL request). Invalid id gives valid=false.
AnimeDetail fetchAnimeDetail(HttpClient& http, int anilistId);

// --- Built-in in-app catalogue add-on (no URL or key: the app serves the AniList data) ---

// Manifest of the "AniList Anime" add-on: resources "catalog" and "meta", types series/movie.
AddonManifest anilistAddonManifest();
// True when id is the AniList add-on id ("community.anilist").
bool isAnilistAddonId(const std::string& id);

// "2024 · 12 eps · 8.4" style subtitle; falls back to the format ("TV") when nothing is known.
std::string anilistDisplayMeta(const AnimeItem& item);

// --- Resolution onto Cinemeta (IMDb) ids, mirroring Android AnimeRepository ---

// Titles to search Cinemeta for, most specific first (max 5): English/romaji, the part before
// " - ", and versions without a trailing season/part/cour suffix.
std::vector<std::string> animeQueryVariants(const AnimeItem& item);
// Lowercase, runs of non a-z0-9 collapsed to one space, trimmed.
std::string normalizeAnimeTitle(const std::string& title);
// 0 = no match, 100 exact, 50..89 prefix, 55 substring; +15 when the years are within 1.
int animeMatchScore(const std::string& candidateTitle,
                    int candidateYear,
                    const std::vector<std::string>& queries,
                    int year);
// Find the Cinemeta entry for an AniList title (series for shows, movie for films).
// Returns false when no candidate reaches the minimum score. Never throws.
bool resolveAnime(HttpClient& http, const AnimeItem& item, MediaItem& out);
