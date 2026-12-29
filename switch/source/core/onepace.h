// One Pace (the fan edit of One Piece) through the two bundled One Pace Stremio addons:
// Source One (Outdated, fedew04; its manifest points to onepace.e6ip.com) and Source Two
// (P2P, e6ip, the current One Pace addon).
//
// A catalogue gives the titles, the add-on meta gives the arcs (seasons) and episodes with the
// add-on's own video id, and streams are requested with that video id ("RO_1"), while the
// progress key stays "<meta id>:<season>:<episode>" ("pp_onepace:1:1").
#pragma once

#include "http.h"
#include "models.h"
#include <string>
#include <utility>
#include <vector>

// True for One Pace meta ids ("pp_onepace", "pp_onepacee", "pp_muhnpace", "pp_onipace", ...).
bool isOnePaceId(const std::string& id);

// True for the manifest URL of either bundled One Pace addon.
bool isOnePaceAddonUrl(const std::string& manifestUrl);

// Canonical manifest URLs of the two bundled One Pace add-ons: Source One (Outdated,
// fedew04) first, Source Two (P2P, e6ip) second.
const std::vector<std::string>& onePaceManifestUrls();

// Ensure both One Pace manifest URLs are in the list: a stale One Pace URL (any URL
// isOnePaceAddonUrl() matches) is replaced by the canonical URL and extra copies are
// dropped; missing ones are added at the end. Other URLs keep their order.
void ensureOnePaceManifestUrls(std::vector<std::string>& manifestUrls);

// Base URL of the One Pace addon that serves a meta id: source one for "pp_onepace",
// source two for the other One Pace edits. Empty for ids that are not One Pace ids or when
// that source is not in the active add-on list.
std::string onePaceBaseUrlFor(const std::string& id);

// Set the add-on manifest URLs that the two One Pace sources are found in (the active
// add-on list). An empty list puts the built-in URLs back.
void setOnePaceAddonUrls(const std::vector<std::string>& manifestUrls);

// One bundled One Pace addon: its label, base URL and the catalogue to read.
struct OnePaceSource {
    std::string label;        // "One Pace Source One (Outdated)"
    std::string shortLabel;   // "Source One (Outdated)"
    std::string baseUrl;      // ends with '/'
    std::string catalogType;  // "series" (source one) or "anime" (source two)
    std::string catalogId;    // "seriesCatalog"
};

// Source One first, then Source Two. A source whose URL is not in the active add-on list has
// an empty base URL and is skipped.
std::vector<OnePaceSource> onePaceSources();

// "OUTDATED - CHECK DESCRIPTION - One Pace" -> "One Pace". Other titles come back trimmed.
std::string cleanAddonTitle(const std::string& raw);

// One title of the One Pace section, ready to show as a card.
struct OnePaceTitle {
    MediaItem item;         // id = add-on meta id, type "series", name = "<title> - <short label>"
    std::string addonName;  // full add-on label that serves it
    std::string baseUrl;    // base URL of that add-on
};

// Parse one catalogue response ({"metas":[...]}) of a One Pace addon.
std::vector<OnePaceTitle> parseOnePaceCatalog(const std::string& json, const OnePaceSource& source);

// Fetch both bundled One Pace catalogues; titles of the source that answers are kept.
std::vector<OnePaceTitle> fetchOnePaceTitles(HttpClient& http);

// Catalogue titles whose name or add-on label contains the query (no case). An empty
// query returns every title.
std::vector<OnePaceTitle> searchOnePaceTitles(const std::vector<OnePaceTitle>& titles, const std::string& query);

// The One Pace meta of one title: arcs (season names) and episodes.
struct OnePaceMeta {
    bool valid = false;
    std::string id;
    std::string name;       // cleaned title ("One Pace")
    std::string poster;
    std::string description;
    std::vector<Episode> episodes;  // sorted by season, episode; id = add-on video id ("RO_1")
    std::vector<std::pair<int, std::string>> seasonNames;  // season number -> arc name
};

// Parse {"meta":{...}} from a One Pace addon (the "seasons" list names every arc).
bool parseOnePaceMeta(const std::string& json, OnePaceMeta& out);

// Fetch meta/series/<id>.json from one addon base URL. Invalid meta when it fails.
OnePaceMeta fetchOnePaceMeta(HttpClient& http, const std::string& baseUrl, const std::string& id);

// Add-on video id for one episode ("RO_1"), or "" when the meta has no such episode.
std::string onePaceVideoId(const OnePaceMeta& meta, int season, int episode);
