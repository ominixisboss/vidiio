// Cinemeta (Stremio's official catalogue addon): keyless catalogues, search and episodes.
// Endpoints:
//   https://v3-cinemeta.strem.io/catalog/{type}/{catalog}.json          (e.g. movie/top, series/top)
//   https://v3-cinemeta.strem.io/catalog/{type}/{catalog}/search={q}.json
//   https://v3-cinemeta.strem.io/meta/{type}/{id}.json                  (episodes in meta.videos)
#pragma once

#include "http.h"
#include "models.h"
#include <string>
#include <vector>

// Parse a catalog response: {"metas":[{...}]}. Items without id or name are skipped.
std::vector<MediaItem> parseCatalogResponse(const std::string& json);

// Fetch one catalogue. When searchQuery is not empty, use the catalogue's search endpoint.
std::vector<MediaItem> fetchCatalog(HttpClient& http,
                                    const std::string& type,
                                    const std::string& catalogId,
                                    const std::string& searchQuery = "");

// Fetch one catalogue filtered by genre (or year for the "year" catalogue), e.g.
// /catalog/movie/year/genre=2025.json or /catalog/movie/top/genre=Action.json.
std::vector<MediaItem> fetchCatalogGenre(HttpClient& http,
                                         const std::string& type,
                                         const std::string& catalogId,
                                         const std::string& genre);

// Parse meta.videos into episodes (season >= 0, episode > 0), sorted by season then episode.
std::vector<Episode> parseMetaVideos(const std::string& json);

// Fetch the episode list of a series (id is its IMDb id, e.g. "tt0944947").
std::vector<Episode> fetchEpisodes(HttpClient& http, const std::string& id);
