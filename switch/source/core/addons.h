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

// Built-in addon manifest URLs: the Android app's bundled addons plus the HDHub direct-stream
// addon. Both NROs bundle the same add-ons: Vidiio Anime streams anime through the same
// stream add-ons (PlavioHD, PenguPlay, Torrentio, ...) plus the two One Pace add-ons; it
// differs from Vidiio in its catalogues and layout, not in its sources.
const std::vector<std::string>& builtinAddonUrls();

// Parse an add-on list: {"addons": ["https://.../manifest.json", ...]} (entries can also be
// objects with a "url" string), or a plain JSON array of URLs. Keeps up to 64 http(s) URLs
// without blanks or duplicates. Returns false when no URL is valid.
bool parseAddonList(const std::string& json, std::vector<std::string>& out);

// Read the cached add-on list from the SD card. Empty when the file is missing or invalid.
std::vector<std::string> loadAddonListFile(const std::string& path);

// Write an online add-on list to the SD card cache. False when the list is invalid or the
// file cannot be written.
bool saveAddonListFile(const std::string& path, const std::string& body);

// Parse one manifest.json body. Returns false when id/name are missing or JSON is invalid.
bool parseManifest(const std::string& json, const std::string& manifestUrl, AddonManifest& out);

// Drop "OUTDATED" banners and "Get the new addon here: ..." lines from an add-on
// description. When nothing else is left, a clean One Pace description is used; empty
// input stays empty. Any other text is kept as it is.
std::string cleanAddonDescription(const std::string& raw);

// Fetch manifests for urls concurrently (one thread per URL); addons that fail are left out.
std::vector<AddonManifest> loadAddonManifests(HttpClient& http,
                                              const std::vector<std::string>& urls,
                                              long timeoutMs = 20000);

// Map one addon's /stream/{type}/{id}.json body into sources.
// Sign-in placeholder clips and web-only embeds are dropped. Torrents are kept but flagged.
std::vector<StreamSource> parseStreamsResponse(const std::string& json, const std::string& addonName);

// Called on a worker thread as soon as one addon answers: its links (may be empty), the
// addons that answered so far and the number of stream addons asked.
using StreamAddonCallback =
    std::function<void(const std::vector<StreamSource>& streams, int done, int total)>;

// Query every addon that has the "stream" resource, all at once (one worker per addon).
// Each addon has its own deadline: 25 s, or 60 s for pengu.uk. progress(done, total) and
// onAddon(streams, done, total) run as each addon answers.
std::vector<StreamSource> fetchStreams(HttpClient& http,
                                       const std::vector<AddonManifest>& addons,
                                       const std::string& type,
                                       const std::string& id,
                                       const std::function<void(int done, int total)>& progress = nullptr,
                                       const StreamAddonCallback& onAddon = nullptr);
