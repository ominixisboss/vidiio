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

// Parse one manifest.json body. Returns false when id/name are missing or JSON is invalid.
bool parseManifest(const std::string& json, const std::string& manifestUrl, AddonManifest& out);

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
