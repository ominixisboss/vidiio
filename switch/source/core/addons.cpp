// Stremio addon protocol: manifests, stream lists, and the stream -> StreamSource mapping.
// Port of the Android AddonManager + StremioStreamMapper rules, without Android or OkHttp.
#include "addons.h"
#include "log.h"
#include "strutil.h"
#include "json.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <regex>
#include <thread>

namespace {

using nlohmann::json;

const char* const kDefaultUserAgent = "VLC/3.0.18 LibVLC/3.0.18";

// Public trackers appended to bare-infoHash magnets. A mix of UDP (BEP 15) and HTTP
// trackers, so a magnet finds peers when only one kind of tracker answers.
const char* const kPublicTrackers[] = {
    "udp://tracker.opentrackr.org:1337/announce",
    "udp://open.stealth.si:80/announce",
    "udp://tracker.torrent.eu.org:451/announce",
    "udp://open.demonii.com:1337/announce",
    "udp://open.tracker.cl:1337/announce",
    "udp://tracker.qu.ax:6969/announce",
    "udp://tracker.dler.org:6969/announce",
    "udp://explodie.org:6969/announce",
    "http://tracker.opentrackr.org:1337/announce",
    "http://tracker.dler.org:6969/announce",
    "http://tracker2.dler.org:80/announce",
    "http://tracker.qu.ax:6969/announce",
};

// String field of a JSON object, or "" when absent / not a string.
std::string strField(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

// Path part of a URL (before '?' or '#'), lowercased.
std::string urlPathLower(const std::string& url) {
    std::string path = url;
    size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos) path = path.substr(0, cut);
    return strutil::toLower(path);
}

// The "you must sign in" clip some token-gated addons (PenguPlay) return instead of the film.
bool isSignInPlaceholder(const std::string& url, const std::string& title) {
    if (!url.empty() && strutil::endsWith(urlPathLower(url), "/signin.mp4")) return true;
    const std::string label = strutil::toLower(title);
    return label.find("must sign in") != std::string::npos ||
           label.find("sign in at ") != std::string::npos;
}

// Header map from a JSON object; strings kept as-is, other primitives stringified.
std::vector<Header> headersFromObject(const json& obj) {
    std::vector<Header> out;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (it.value().is_string()) {
            out.push_back({it.key(), it.value().get<std::string>()});
        } else if (it.value().is_number() || it.value().is_boolean()) {
            out.push_back({it.key(), it.value().dump()});
        }
    }
    return out;
}

// behaviorHints.proxyHeaders.request, else headers / httpHeaders / requestHeaders.
std::vector<Header> extractHeaders(const json* bh) {
    if (!bh) return {};
    auto proxy = bh->find("proxyHeaders");
    if (proxy != bh->end() && proxy->is_object()) {
        auto req = proxy->find("request");
        if (req != proxy->end() && req->is_object()) return headersFromObject(*req);
    }
    static const char* const kAltKeys[] = {"headers", "httpHeaders", "requestHeaders"};
    for (const char* key : kAltKeys) {
        auto it = bh->find(key);
        if (it != bh->end() && it->is_object()) return headersFromObject(*it);
    }
    return {};
}

bool hasHeaderIgnoreCase(const std::vector<Header>& headers, const std::string& name) {
    const std::string needle = strutil::toLower(name);
    for (const Header& h : headers) {
        if (strutil::toLower(h.name) == needle) return true;
    }
    return false;
}

std::string buildMagnet(const std::string& infoHash, const std::string& displayName,
                        const std::vector<std::string>& extraTrackers = {}) {
    std::string magnet = "magnet:?xt=urn:btih:" + strutil::trim(infoHash);
    if (!strutil::trim(displayName).empty()) {
        magnet += "&dn=" + strutil::urlEncode(displayName);
    }
    // Addon trackers first (One Pace lists its own trackers), then the public ones.
    std::vector<std::string> trackers;
    for (const std::string& t : extraTrackers) {
        if (!t.empty() && std::find(trackers.begin(), trackers.end(), t) == trackers.end()) trackers.push_back(t);
    }
    for (const char* tracker : kPublicTrackers) {
        const std::string t = tracker;
        if (std::find(trackers.begin(), trackers.end(), t) == trackers.end()) trackers.push_back(t);
    }
    for (const std::string& t : trackers) {
        magnet += "&tr=" + strutil::urlEncode(t);
    }
    return magnet;
}

// Trackers from a stream's `sources` array (Stremio: "tracker:http://..."); DHT nodes are skipped.
std::vector<std::string> trackersFromSources(const json& obj) {
    std::vector<std::string> out;
    auto it = obj.find("sources");
    if (it == obj.end() || !it->is_array()) return out;
    for (const json& s : *it) {
        if (!s.is_string()) continue;
        const std::string entry = strutil::trim(s.get<std::string>());
        if (strutil::toLower(entry).compare(0, 8, "tracker:") != 0) continue;
        const std::string tracker = strutil::trim(entry.substr(8));
        if (!tracker.empty() && std::find(out.begin(), out.end(), tracker) == out.end()) out.push_back(tracker);
    }
    return out;
}

// Bytes from a size label like "1.6 GB" or "700 MB"; 0 when it cannot be read.
long long sizeTextBytes(const std::string& text) {
    double value = 0.0;
    double scale = 1.0;
    bool anyDigit = false;
    bool afterDot = false;
    size_t i = 0;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c >= '0' && c <= '9') {
            anyDigit = true;
            if (afterDot) {
                scale /= 10.0;
                value += (c - '0') * scale;
            } else {
                value = value * 10.0 + (c - '0');
            }
        } else if (c == '.' && !afterDot) {
            afterDot = true;
        } else if (anyDigit) {
            break;
        }
    }
    if (!anyDigit) return 0;
    while (i < text.size() && text[i] == ' ') ++i;
    if (i >= text.size()) return 0;
    const char unit = (text[i] >= 'A' && text[i] <= 'Z') ? static_cast<char>(text[i] - 'A' + 'a') : text[i];
    if (unit == 'g') return static_cast<long long>(value * 1024.0 * 1024.0 * 1024.0);
    if (unit == 'm') return static_cast<long long>(value * 1024.0 * 1024.0);
    if (unit == 't') return static_cast<long long>(value * 1024.0 * 1024.0 * 1024.0 * 1024.0);
    return 0;
}

const std::regex& qualityRegex() {
    static const std::regex re(
        "(^|[^A-Za-z0-9])(2160p|4k|1080p|720p|480p|360p|CAM|HDCAM|WEB-?DL|WEBRip|BluRay|BRRip|HDRip)([^A-Za-z0-9]|$)",
        std::regex::icase);
    return re;
}

const std::regex& sizeRegex() {
    static const std::regex re("(^|[^A-Za-z0-9])([0-9]+(\\.[0-9]+)?\\s?[GM]B)([^A-Za-z0-9]|$)",
                               std::regex::icase);
    return re;
}

const std::regex& seedersRegex() {
    // The two person icons are UTF-8 bytes \xF0\x9F\x91\xA4 (bust in silhouette) and
    // \xF0\x9F\x91\xA5 (busts in silhouette); hex escapes avoid source-encoding issues.
    static const std::regex re("(\xF0\x9F\x91\xA4|Seeders?:?|\xF0\x9F\x91\xA5)\\s*([0-9]+)",
                               std::regex::icase);
    return re;
}

std::string findQuality(const std::string& text) {
    if (text.empty()) return "";
    std::smatch m;
    if (std::regex_search(text, m, qualityRegex()) && m.size() > 2) {
        return strutil::toUpper(m[2].str());
    }
    return "";
}

std::string findSize(const std::string& label) {
    if (label.empty()) return "";
    std::smatch m;
    if (std::regex_search(label, m, sizeRegex()) && m.size() > 2) {
        return strutil::trim(m[2].str());
    }
    return "";
}

int findSeeders(const std::string& label) {
    if (label.empty()) return -1;
    std::smatch m;
    if (std::regex_search(label, m, seedersRegex()) && m.size() > 2) {
        // Manual parse: no std::stoi, so this still builds with -fno-exceptions.
        int value = 0;
        bool any = false;
        for (char c : m[2].str()) {
            if (c < '0' || c > '9') break;
            any = true;
            if (value < 100000000) value = value * 10 + (c - '0');
        }
        if (any) return value;
    }
    return -1;
}

// Map one Stremio stream object. Returns false when it is not offerable on the Switch.
bool mapStream(const json& obj, const std::string& addonName, StreamSource& out) {
    if (!obj.is_object()) return false;

    const std::string url = strField(obj, "url");
    const std::string externalUrl = strField(obj, "externalUrl");
    const std::string infoHash = strField(obj, "infoHash");
    const std::string title = strField(obj, "title");
    // Newer Stremio name for `title`; Moviezz sends only `description`.
    const std::string description = strField(obj, "description");
    const std::string detail = !title.empty() ? title : description;
    const std::string name = strField(obj, "name");

    if (isSignInPlaceholder(url, detail)) return false;

    const json* bh = nullptr;
    auto bhIt = obj.find("behaviorHints");
    if (bhIt != obj.end() && bhIt->is_object()) bh = &(*bhIt);

    std::vector<Header> headers = extractHeaders(bh);
    if (!hasHeaderIgnoreCase(headers, "User-Agent")) {
        headers.push_back({"User-Agent", kDefaultUserAgent});
    }

    std::string filename;
    long long sizeBytes = -1;
    if (bh) {
        filename = strutil::trim(strField(*bh, "filename"));
        auto vs = bh->find("videoSize");
        if (vs != bh->end() && vs->is_number()) {
            if (vs->is_number_integer()) {
                sizeBytes = vs->get<long long>();
            } else if (vs->is_number_unsigned()) {
                sizeBytes = static_cast<long long>(vs->get<unsigned long long>());
            } else {
                sizeBytes = static_cast<long long>(vs->get<double>());
            }
        }
    }

    // Stremio fileIdx: the file inside a multi-file torrent the addon selected
    // (an episode of a season pack, for example). Kept for torrent sources only.
    int fileIndex = -1;
    auto fi = obj.find("fileIdx");
    if (fi != obj.end() && fi->is_number_integer()) {
        const long long v = fi->get<long long>();
        if (v >= 0 && v < 1000000) fileIndex = static_cast<int>(v);
    }

    const std::string label = strutil::trim(!detail.empty() ? detail : name);

    std::string streamUrl;
    bool isTorrent = false;
    if (!url.empty()) {
        streamUrl = url;
    } else if (!externalUrl.empty()) {
        // A web player page: nothing to open on the Switch. Dropped.
        return false;
    } else if (!infoHash.empty()) {
        const std::string dn = !filename.empty() ? filename : label.substr(0, label.find('\n'));
        streamUrl = buildMagnet(infoHash, dn, trackersFromSources(obj));
        isTorrent = true;
    } else {
        return false;
    }

    const std::string streamTitle = detail;
    const std::string streamName = !name.empty() ? name : "";

    std::string displayName;
    if (!streamName.empty() && streamName != "Stremio" &&
        strutil::toLower(streamName).find("direct stream") == std::string::npos) {
        displayName += streamName;
        displayName += " \xC2\xB7 ";  // " · "
    }
    if (!streamTitle.empty()) {
        displayName += streamTitle;
    } else if (!streamName.empty()) {
        displayName += streamName;
    } else if (!filename.empty()) {
        displayName += filename;
    } else {
        displayName += "Stremio";
    }
    displayName = strutil::replaceAll(displayName, "\n", " ");
    displayName = strutil::trim(displayName);
    if (displayName.empty()) displayName = "Stremio";

    std::string quality = findQuality(label);
    if (quality.empty() && !streamTitle.empty()) quality = findQuality(streamTitle);

    std::string size;
    if (sizeBytes > 0) {
        size = strutil::humanSize(sizeBytes);
    } else {
        size = findSize(label);
    }

    out = StreamSource();
    out.serverName = displayName;
    out.url = streamUrl;
    out.sourceName = addonName;
    out.quality = quality;
    out.size = size;
    out.isM3u8 = strutil::endsWith(urlPathLower(streamUrl), ".m3u8");
    out.isTorrent = isTorrent;
    out.seeders = findSeeders(label);
    // A torrent with 0 seeders cannot stream: leave it out of the list instead of showing
    // a dead link. Unknown seeders (-1) stay: One Pace sends no seeder count.
    if (isTorrent && out.seeders == 0) {
        applog::info("addons", "dropped torrent with no seeders: " + displayName);
        return false;
    }
    out.fileIndex = isTorrent ? fileIndex : -1;
    out.headers = std::move(headers);

    // Direct links over 4 GB fail in the Switch player, so leave them out of the list.
    // (HLS playlists are kept: mpv reads them in small segments.) Torrents are kept and
    // their files are filtered once the metadata gives each file's size.
    long long knownBytes = sizeBytes;
    if (knownBytes <= 0) knownBytes = sizeTextBytes(size);
    if (!isTorrent && !out.isM3u8 && knownBytes > kMaxPlayableStreamBytes) {
        applog::info("addons", "dropped stream over 4 GB: " + displayName + " (" + size + ")");
        return false;
    }
    return true;
}

}  // namespace

bool AddonManifest::hasResource(const std::string& resource) const {
    return std::find(resources.begin(), resources.end(), resource) != resources.end();
}

bool AddonManifest::hasType(const std::string& type) const {
    return std::find(types.begin(), types.end(), type) != types.end();
}

const std::vector<std::string>& builtinAddonUrls() {
    // Both NROs use this list: Vidiio Anime streams anime through the same direct-stream and
    // torrent add-ons as Vidiio (they answer for anime titles too) plus the two One Pace ones.
    static const std::vector<std::string> urls = {
        // Direct-stream addon first: its HTTP links play on the Switch without a torrent client.
        "https://hdhub.thevolecitor.qzz.io/eyJ0b3Jib3giOiJ1bnNldCIsInF1YWxpdGllcyI6IjIxNjBwLDEwODBwLDcyMHAiLCJzb3J0IjoiZGVzYyJ9/manifest.json",
        // Same bundled addons as the Android app.
        // PlavioHD: many direct 4K/HD providers in one list, with proxy headers.
        "https://hd.plavio.site/u/5zP1MPHJmrtERopyN56FZg/manifest.json",
        // PenguPlay: token-gated addon (slow fan-out, long timeout in fetchStreams).
        "https://pengu.uk/%7B%22auth_token%22%3A%22XYZ6u1oopJHXdXPCnOzmFtRPK5Vl1SvTfhbLJTzDa-w%22%7D/manifest.json",
        "https://torrentio.strem.fun/manifest.json",
        "https://knightcrawler.elfhosted.com/manifest.json",
        "https://cyberflix.elfhosted.com/manifest.json",
        "https://comet.elfhosted.com/manifest.json",
        "https://mediafusion.elfhosted.com/manifest.json",
        // One Pace: source one's manifest marks it OUTDATED and points to onepace.e6ip.com;
        // source two is the current One Pace P2P addon (One Pace, Muhn Pace and other edits).
        "https://fedew04.github.io/OnePaceStremio/manifest.json",
        "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json",
        "https://addon.notorrent2.workers.dev/manifest.json",
        "https://opensubtitles-v3.strem.io/manifest.json",
        "https://opensubtitlesv3-pro.dexter21767.com/eyJsYW5ncyI6WyJlbmdsaXNoIl0sInNvdXJjZSI6ImFsbCIsImFpVHJhbnNsYXRlZCI6dHJ1ZSwiYXV0b0FkanVzdG1lbnQiOnRydWV9/manifest.json",
        "https://subsource.strem.top/c2tfMGE1MWViZmRmNjA0MzVmZWEwNDdlYWQzYTQ3ZmFmYTZjNGRjY2E3NWE3OTMyZTQ0NDVlMWJlZTIwMGQ2NTcyYy9lbmdsaXNoL2hpSW5jbHVkZS90eXBlOjAv/manifest.json",
        // FreeClaw: all-in-one addon with 33 P2P stream feeds, catalogs and subtitles.
        "https://freeclaw.duckbuck812.workers.dev/c/eyJ0IjoiM3M1YTBzM2Y1YyJ9/manifest.json",
        // Moviezz: movies, anime and live TV from many providers, with a few catalog rows.
        "https://moviezz.pxxl.pro/u/b798e3d0c4e1041950e826f0818899d4/manifest.json",
    };
    return urls;
}

namespace {
constexpr size_t kMaxAddonListUrls = 64;
}

bool parseAddonList(const std::string& body, std::vector<std::string>& out) {
    out.clear();
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded()) return false;
    auto keep = [&out](const json& v) {
        if (out.size() >= kMaxAddonListUrls) return;
        std::string raw;
        if (v.is_string()) {
            raw = v.get<std::string>();
        } else if (v.is_object()) {
            raw = strField(v, "url");
        }
        const std::string url = strutil::trim(raw);
        const std::string lower = strutil::toLower(url);
        if (lower.compare(0, 7, "http://") != 0 && lower.compare(0, 8, "https://") != 0) return;
        if (std::find(out.begin(), out.end(), url) != out.end()) return;
        out.push_back(url);
    };
    if (root.is_array()) {
        for (const json& v : root) keep(v);
    } else if (root.is_object()) {
        auto it = root.find("addons");
        if (it != root.end() && it->is_array()) {
            for (const json& v : *it) keep(v);
        }
    }
    return !out.empty();
}

std::vector<std::string> loadAddonListFile(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return {};
    std::string body;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        body.append(buf, n);
        if (body.size() > 256 * 1024) break;  // an add-on list is only a few KB
    }
    std::fclose(f);
    std::vector<std::string> urls;
    if (!parseAddonList(body, urls)) return {};
    return urls;
}

bool saveAddonListFile(const std::string& path, const std::string& body) {
    std::vector<std::string> urls;
    if (!parseAddonList(body, urls)) return false;
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(body.data(), 1, body.size(), f);
    const int closed = std::fclose(f);
    return written == body.size() && closed == 0;
}

std::string cleanAddonDescription(const std::string& raw) {
    const std::string text = strutil::trim(raw);
    if (text.empty()) return std::string();
    const std::string lower = strutil::toLower(text);
    const bool notice = lower.find("outdated") != std::string::npos ||
                        lower.find("get the new addon") != std::string::npos ||
                        lower.find("onepace.e6ip.com") != std::string::npos;
    if (!notice) return text;
    // Keep the lines that are not part of the outdated notice; when the notice was the
    // whole description, show the clean One Pace blurb instead.
    std::string out;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = text.find('\n', start);
        const size_t count = end == std::string::npos ? std::string::npos : end - start;
        const std::string line = strutil::trim(text.substr(start, count));
        const std::string lineLower = strutil::toLower(line);
        const bool drop = lineLower.find("outdated") != std::string::npos ||
                          lineLower.find("get the new addon") != std::string::npos ||
                          lineLower.find("onepace.e6ip.com") != std::string::npos;
        if (!line.empty() && !drop) {
            if (!out.empty()) out += "\n";
            out += line;
        }
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return out.empty() ? std::string("One Piece without the filler, cut to follow the manga.") : out;
}

bool parseManifest(const std::string& body, const std::string& manifestUrl, AddonManifest& out) {
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;

    const std::string id = strField(root, "id");
    const std::string name = strField(root, "name");
    if (id.empty() || name.empty()) return false;

    AddonManifest m;
    m.id = id;
    m.name = name;
    // Bundled One Pace addons get clear labels so the two sources are told apart.
    const std::string lowerUrl = strutil::toLower(manifestUrl);
    const bool onePaceSourceOne = strutil::contains(lowerUrl, "onepacestremio");
    const bool onePaceSourceTwo = strutil::contains(lowerUrl, "onepace.e6ip.com");
    if (onePaceSourceOne) {
        m.name = "One Pace Source One";
    } else if (onePaceSourceTwo) {
        m.name = "One Pace Source Two (P2P)";
    }
    m.description = strField(root, "description");
    if (onePaceSourceOne || onePaceSourceTwo) m.description = cleanAddonDescription(m.description);
    m.version = strField(root, "version");
    m.manifestUrl = manifestUrl;
    const size_t slash = manifestUrl.rfind('/');
    m.baseUrl = (slash == std::string::npos) ? manifestUrl + "/" : manifestUrl.substr(0, slash + 1);

    auto typesIt = root.find("types");
    if (typesIt != root.end() && typesIt->is_array()) {
        for (const json& t : *typesIt) {
            if (t.is_string()) m.types.push_back(t.get<std::string>());
        }
    }

    auto resIt = root.find("resources");
    if (resIt != root.end() && resIt->is_array()) {
        for (const json& r : *resIt) {
            if (r.is_string()) {
                m.resources.push_back(r.get<std::string>());
            } else if (r.is_object()) {
                const std::string rn = strField(r, "name");
                if (!rn.empty()) m.resources.push_back(rn);
            }
        }
    }

    auto logoIt = root.find("logo");
    if (logoIt != root.end() && logoIt->is_string()) {
        const std::string logo = logoIt->get<std::string>();
        if (!logo.empty()) m.logos.push_back(logo);
    }
    auto logosIt = root.find("logos");
    if (logosIt != root.end() && logosIt->is_array()) {
        for (const json& l : *logosIt) {
            if (l.is_string()) {
                const std::string s = l.get<std::string>();
                if (!s.empty()) m.logos.push_back(s);
            } else if (l.is_object()) {
                const std::string u = strField(l, "url");
                if (!u.empty()) m.logos.push_back(u);
            }
        }
    }

    out = std::move(m);
    return true;
}

std::vector<AddonManifest> loadAddonManifests(HttpClient& http,
                                              const std::vector<std::string>& urls,
                                              long timeoutMs) {
    const int total = static_cast<int>(urls.size());
    std::vector<AddonManifest> results(static_cast<size_t>(total));
    std::vector<char> ok(static_cast<size_t>(total), 0);
    if (total == 0) return {};

    std::atomic<int> next{0};
    auto worker = [&]() {
        for (;;) {
            const int i = next.fetch_add(1);
            if (i >= total) break;
            const std::string& url = urls[static_cast<size_t>(i)];
            const HttpResponse r = http.get(url, {}, timeoutMs);
            if (r.code < 200 || r.code >= 300 || r.body.empty()) {
                const std::string why = (r.code >= 200 && r.code < 300) ? std::string("empty body")
                                                                       : describeHttp(r);
                applog::warn("addons", "manifest failed: " + why + " " + url);
                continue;
            }
            AddonManifest m;
            if (parseManifest(r.body, url, m)) {
                applog::info("addons", "manifest ok: " + m.name + " [" + m.id + "] " + url);
                results[static_cast<size_t>(i)] = std::move(m);
                ok[static_cast<size_t>(i)] = 1;
            } else {
                applog::warn("addons", "manifest failed: invalid JSON or missing id/name " + url);
            }
        }
    };

    // One thread per manifest: boot waits for the slowest manifest, not for batches of 6.
    const int workers = total;
    std::vector<std::thread> threads;
    threads.reserve(static_cast<size_t>(workers));
    for (int i = 0; i < workers; ++i) threads.emplace_back(worker);
    for (std::thread& t : threads) t.join();

    std::vector<AddonManifest> out;
    for (size_t i = 0; i < results.size(); ++i) {
        if (ok[i]) out.push_back(std::move(results[i]));
    }
    return out;
}

std::vector<StreamSource> parseStreamsResponse(const std::string& body, const std::string& addonName) {
    std::vector<StreamSource> out;
    const json root = json::parse(body, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;
    auto streamsIt = root.find("streams");
    if (streamsIt == root.end() || !streamsIt->is_array()) return out;

    for (const json& s : *streamsIt) {
        StreamSource src;
        if (mapStream(s, addonName, src)) out.push_back(std::move(src));
    }
    return out;
}

std::vector<StreamSource> fetchStreams(HttpClient& http,
                                       const std::vector<AddonManifest>& addons,
                                       const std::string& type,
                                       const std::string& id,
                                       const std::function<void(int, int)>& progress,
                                       const StreamAddonCallback& onAddon) {
    std::vector<size_t> jobs;
    jobs.reserve(addons.size());
    for (size_t i = 0; i < addons.size(); ++i) {
        const AddonManifest& a = addons[i];
        if (!a.hasResource("stream")) continue;
        if (!a.types.empty() && !a.hasType(type)) continue;
        jobs.push_back(i);
    }

    const int total = static_cast<int>(jobs.size());
    if (total == 0) return {};

    std::vector<std::vector<StreamSource>> results(static_cast<size_t>(total));
    std::atomic<int> next{0};
    std::atomic<int> done{0};

    auto worker = [&]() {
        for (;;) {
            const int k = next.fetch_add(1);
            if (k >= total) break;
            const AddonManifest& addon = addons[jobs[static_cast<size_t>(k)]];
            // PenguPlay fans out to ~27 providers and needs far longer than a scraper addon.
            const bool pengu = strutil::contains(strutil::toLower(addon.baseUrl), "pengu.uk");
            const long timeoutMs = pengu ? 60000 : 25000;
            const std::string url =
                addon.baseUrl + "stream/" + type + "/" + strutil::urlEncode(id) + ".json";
            const auto started = std::chrono::steady_clock::now();
            const HttpResponse r = http.get(url, {}, timeoutMs);
            const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::steady_clock::now() - started)
                                            .count();
            const std::string took = " in " + std::to_string(elapsedMs) + " ms";
            std::vector<StreamSource> parsed;
            if (r.code >= 200 && r.code < 300 && !r.body.empty()) {
                parsed = parseStreamsResponse(r.body, addon.name);
                applog::info("addons", "streams from " + addon.name + ": " +
                                 std::to_string(parsed.size()) + took);
            } else {
                const std::string why = (r.code >= 200 && r.code < 300) ? std::string("empty body")
                                                                       : describeHttp(r);
                applog::warn("addons", "streams from " + addon.name + " failed: " + why + took +
                                 " " + url);
            }
            const int finished = done.fetch_add(1) + 1;
            // Hand this addon's links over at once: the other addons are still working.
            if (onAddon) onAddon(parsed, finished, total);
            results[static_cast<size_t>(k)] = std::move(parsed);
            if (progress) progress(finished, total);
        }
    };

    // One thread per addon: every stream addon is asked at the same time.
    const int workers = total;
    std::vector<std::thread> threads;
    threads.reserve(static_cast<size_t>(workers));
    for (int i = 0; i < workers; ++i) threads.emplace_back(worker);
    for (std::thread& t : threads) t.join();

    std::vector<StreamSource> out;
    for (std::vector<StreamSource>& v : results) {
        out.insert(out.end(), std::make_move_iterator(v.begin()), std::make_move_iterator(v.end()));
    }
    return out;
}
