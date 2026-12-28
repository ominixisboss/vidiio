// TMDB v3 fallback for anime title resolution (see tmdb.cpp). Used only when the Cinemeta
// search finds no match: TMDB search gives the IMDb id, which the normal Cinemeta episode
// list and the stream add-ons then use. Same query variants and match score as resolveAnime().
#pragma once

#include "anilist.h"
#include "http.h"
#include "models.h"
#include <string>

// TMDB v3 API key compiled in at build time (VIDIIO_TMDB_API_KEY), empty when not set.
std::string tmdbApiKey();

// Find the IMDb id of an AniList title through TMDB search. Uses animeQueryVariants() and
// animeMatchScore() (at most 5 searches; an exact hit stops the search). Fills `out` with
// the IMDb id, type ("series" or "movie"), title, year in releaseInfo, poster (TMDB image
// URL) and overview, and returns true when TMDB gives a valid "tt..." id. A blank apiKey, an
// HTTP error or no good match returns false. Never throws.
bool resolveAnimeViaTmdb(HttpClient& http,
                         const std::string& apiKey,
                         const AnimeItem& item,
                         MediaItem& out);
