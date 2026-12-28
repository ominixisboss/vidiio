// Stremio addon protocol: manifests, stream lists, and the stream -> StreamSource mapping.
#pragma once

#include "http.h"
#include "models.h"
#include <functional>
#include <string>
#include <vector>

struct AddonManifest {
    std::string id;
    std::string name;
    std::string description;
    std::string version;
    std::string manifestUrl;  // full manifest URL as installed
    std::string baseUrl;      // manifestUrl up to and including the last '/'
    std::vector<std::string> types;
    std::vector<std::string> resources;  // resource names: "stream", "catalog", "meta", ...
    std::vector<std::string> logos;

    bool hasResource(const std::string& name) const;
    bool hasType(const std::string& type) const;
};

// Built-in addon manifest URLs: the Android app's bundled addons plus the HDHub direct-stream addon.
// Vidiio Anime returns the anime-only list instead (see animeBuiltinAddonUrls).
const std::vector<std::string>& builtinAddonUrls();

// Vidiio Anime: the built-in anime-only addon URLs: the two bundled One Pace add-ons (the
// only stream sources) and the subtitle add-ons. No movie / TV add-ons.
const std::vector<std::string>& animeBuiltinAddonUrls();

// Parse one manifest.json body. Returns false when id/name are missing or JSON is invalid.
bool parseManifest(const std::string& json, const std::string& manifestUrl, AddonManifest& out);

// Fetch manifests for urls concurrently; addons that fail are left out.
std::vector<AddonManifest> loadAddonManifests(HttpClient& http,
                                              const std::vector<std::string>& urls,
                                              long timeoutMs = 20000);

// Map one addon's /stream/{type}/{id}.json body into sources.
// Sign-in placeholder clips and web-only embeds are dropped. Torrents are kept but flagged.
std::vector<StreamSource> parseStreamsResponse(const std::string& json, const std::string& addonName);

// Query every addon that has the "stream" resource, concurrently (one worker per addon,
// capped at 6). Each addon has its own deadline: 25 s, or 60 s for pengu.uk.
std::vector<StreamSource> fetchStreams(HttpClient& http,
                                       const std::vector<AddonManifest>& addons,
                                       const std::string& type,
                                       const std::string& id,
                                       const std::function<void(int done, int total)>& progress = nullptr);
