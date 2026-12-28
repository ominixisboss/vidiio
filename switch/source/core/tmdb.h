// TMDB v3 fallback for anime title resolution and the "Change match" picker (see tmdb.cpp).
#pragma once

#include "anilist.h"
#include "http.h"
#include "models.h"
#include <cstddef>
#include <string>
#include <vector>

// TMDB v3 API key compiled in at build time (VIDIIO_TMDB_API_KEY), empty when not set.
std::string tmdbApiKey();

// Find the IMDb id of an AniList title through TMDB search. Uses animeQueryVariants() and
// animeMatchScore() (at most 5 searches; an exact hit stops the search). Fills `out` with
// the IMDb id, type ("series" or "movie"), title, year in releaseInfo, poster (TMDB image
// URL) and overview, and returns true when TMDB gives a valid "tt..." id. A blank apiKey, an
// HTTP error or no good match returns false. Never throws. Used only when Cinemeta search
// finds no match: the Cinemeta episode list and the stream add-ons still use the IMDb id.
bool resolveAnimeViaTmdb(HttpClient& http,
                         const std::string& apiKey,
                         const AnimeItem& item,
                         MediaItem& out);

// One TMDB search result for the "Change match" picker. It has no IMDb id yet; that comes
// from the details request when the user picks it (tmdbCandidateToMedia()).
struct TmdbCandidate {
    int id = 0;              // TMDB id
    std::string type;        // "series" or "movie"
    std::string name;
    int year = 0;            // first air date / release year, 0 when unknown
    std::string posterPath;  // TMDB image path (e.g. "/abc.jpg"), may be empty
    std::string overview;
    int score = 0;           // animeMatchScore() against the AniList title (higher = closer)
};

// Search TMDB for an AniList title (first query variant only) once as a show and once as a
// film, merge the hits and return at most `max` of them, best match score first. A blank
// apiKey or HTTP/parse errors give an empty list. Never throws.
std::vector<TmdbCandidate> searchAnimeTmdbCandidates(HttpClient& http,
                                                     const std::string& apiKey,
                                                     const AnimeItem& item,
                                                     size_t max = 6);

// Resolve one chosen TMDB candidate into the MediaItem the stream add-ons use (IMDb id
// "tt...", type "series" or "movie", title, year in releaseInfo, poster URL, overview).
// Returns false when the candidate has no IMDb id or the request fails. Never throws.
bool tmdbCandidateToMedia(HttpClient& http,
                          const std::string& apiKey,
                          int tmdbId,
                          const std::string& type,
                          MediaItem& out);
