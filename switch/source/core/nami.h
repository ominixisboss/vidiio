// Nami Catalogs: the built-in anime catalogue add-on. It serves catalogues (Kitsu-based
// lists with AniList posters) and a meta resource that links every title to AniList,
// MyAnimeList and IMDb.
//
// The add-on has no stream resource: a catalogue item ("kitsu:7442") is opened through its
// Nami meta, which gives the AniList id for the details page and the exact IMDb id
// ("tt2560140") that the stream add-ons answer for. Requests go to the bundled add-on:
//   catalog/{series|movie|anime}/{id}.json      meta/{series|movie}/{kitsu:ID}.json
#pragma once

#include "addons.h"
#include "http.h"
#include <string>
#include <vector>

// Base URL of the bundled Nami Catalogs add-on (ends with '/'); it carries the add-on
// configuration the app is built with.
std::string namiBaseUrl();
// Full manifest URL of the bundled Nami Catalogs add-on.
std::string namiManifestUrl();

// Manifest of the built-in "Nami Catalogs" add-on: resources "catalog" and "meta", types
// series / movie / anime. The app holds it in memory, so the add-on is listed and works
// without a manifest request at boot.
AddonManifest namiAddonManifest();
// True when id is the Nami Catalogs add-on id ("community.nami.catalogs").
bool isNamiAddonId(const std::string& id);

// One catalogue shown in the Anime screen: tab label, Stremio type and catalogue id.
struct NamiCatalog {
    std::string label;  // chip label, e.g. "Kitsu Trending"
    std::string type;   // "series", "movie" or "anime"
    std::string id;     // "kitsu-trending", "anime-popular", ...
};

// The catalogues selected in the bundled add-on configuration, in tab order.
const std::vector<NamiCatalog>& namiCatalogs();

// One title of a Nami catalogue ({"metas":[...]}).
struct NamiItem {
    std::string id;           // add-on meta id ("kitsu:7442")
    bool isMovie = false;     // type == "movie"
    std::string name;
    std::string poster;
    std::string background;
    std::string description;  // plain text, HTML stripped, whitespace collapsed
    int year = 0;             // first year of releaseInfo ("2013", "2020-2021")
    double rating = 0.0;      // imdbRating, 0 when unrated
    std::string genres;       // comma separated
};

// One external page of a Nami meta entry.
struct NamiLink {
    std::string name;
    std::string url;
};

// One episode video of a Nami meta entry.
struct NamiVideo {
    std::string id;  // add-on video id ("kitsu:7442:1")
    std::string title;
    int season = 1;
    int episode = 0;
};

// The Nami meta entry of one title: links to the external pages and the episode list.
struct NamiMeta {
    bool valid = false;
    std::string id;
    bool isMovie = false;
    std::string name;
    std::string poster;
    std::string background;
    std::string description;
    int year = 0;
    double rating = 0.0;
    std::vector<NamiLink> links;
    std::vector<NamiVideo> videos;
    int anilistId = 0;   // from an anilist.co/anime/<id> link, else 0
    int malId = 0;       // from a myanimelist.net/anime/<id> link, else 0
    std::string imdbId;  // "tt2560140" from an imdb.com/title/<id> link, else ""
};

// Parse an AniList anime id from a link URL ("https://anilist.co/anime/16498" -> 16498).
int namiAnilistIdFromUrl(const std::string& url);
// Parse a MyAnimeList anime id from a link URL (".../anime/16498" -> 16498).
int namiMalIdFromUrl(const std::string& url);
// Parse an IMDb title id from a link URL ("https://www.imdb.com/title/tt2560140/" -> "tt2560140").
std::string namiImdbIdFromUrl(const std::string& url);

// Parse a catalogue response ({"metas":[...]}). Entries without an id or name are dropped.
// Invalid JSON gives an empty list. Never throws.
std::vector<NamiItem> parseNamiCatalog(const std::string& json);

// Parse a meta response ({"meta":{...}}). valid is false for invalid JSON or a missing id.
// Never throws.
bool parseNamiMeta(const std::string& json, NamiMeta& out);

// Fetch one Nami catalogue from the bundled add-on. Empty on a request or parse failure.
std::vector<NamiItem> fetchNamiCatalog(HttpClient& http, const NamiCatalog& catalog, long timeoutMs = 45000);
// Fetch the Nami meta of one title ("kitsu:7442") from the bundled add-on. invalid on failure.
NamiMeta fetchNamiMeta(HttpClient& http, const std::string& id, bool isMovie, long timeoutMs = 30000);
