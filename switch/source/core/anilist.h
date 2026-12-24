// AniList anime catalogues, search, and title resolution for the Vidiio Switch port.
// AniList's public GraphQL API needs no key, but only answers POST requests.
//
// Playback uses the normal Stremio/Cinemeta pipeline: resolveAnime() maps an AniList title
// onto a Cinemeta (IMDb) entry, the same way the Android app maps it onto TMDB.
#pragma once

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
