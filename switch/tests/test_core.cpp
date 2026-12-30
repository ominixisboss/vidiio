// Host unit tests for the portable core of the Vidiio Switch port.
// Built with MSVC via run_host_tests.cmd. No SDL, no libnx, no libcurl.
#include <atomic>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

#include "core/addons.h"
#include "core/animeprefs.h"
#include "core/cinemeta.h"
#include "core/framestats.h"
#include "core/log.h"
#include "core/nami.h"
#include "core/onepace.h"
#include "core/strutil.h"
#include "core/verifier.h"
#include "mock_http.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                        \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const std::string a_ = (actual);                                         \
        const std::string e_ = (expected);                                       \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got:      [%s]\n    expected: [%s]\n", \
                        __FILE__, __LINE__, #actual, a_.c_str(), e_.c_str());    \
        }                                                                        \
    } while (0)

#define CHECK_EQ_INT(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const long long a_ = (long long)(actual);                                \
        const long long e_ = (long long)(expected);                              \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got: %lld, expected: %lld\n",       \
                        __FILE__, __LINE__, #actual, a_, e_);                    \
        }                                                                        \
    } while (0)

static HttpResponse jsonResponse(const std::string& body) {
    HttpResponse r;
    r.code = 200;
    r.contentType = "application/json";
    r.body = body;
    return r;
}

static HttpResponse probeOk(const std::string& contentType = "video/x-matroska") {
    HttpResponse r;
    r.code = 206;
    r.contentType = contentType;
    r.body = std::string("\x1a\x45\xdf\xa3", 4);  // EBML header (Matroska)
    return r;
}

static bool hasHeader(const std::vector<Header>& headers,
                      const std::string& name,
                      const std::string& valueContains) {
    const std::string want = strutil::toLower(name);
    for (const auto& h : headers) {
        if (strutil::toLower(h.name) == want && h.value.find(valueContains) != std::string::npos)
            return true;
    }
    return false;
}

static const StreamSource* findSource(const std::vector<StreamSource>& v, const std::string& name) {
    for (const auto& s : v)
        if (s.serverName == name) return &s;
    return nullptr;
}

// ---------------------------------------------------------------------------------------------
static void testManifest() {
    std::printf("[test] manifest parsing\n");
    const std::string url = "https://hdhub.example/eyJ0b3Jib3giOiJ1bnNldCJ9/manifest.json";
    const std::string body = R"({
        "id": "community.hdhub",
        "name": "HDHub",
        "description": "Direct links",
        "version": "1.0.0",
        "types": ["movie", "series"],
        "resources": ["stream", "catalog", {"name": "meta", "types": ["movie"]}]
    })";
    AddonManifest m;
    CHECK(parseManifest(body, url, m));
    CHECK_EQ_STR(m.id, "community.hdhub");
    CHECK_EQ_STR(m.name, "HDHub");
    CHECK_EQ_STR(m.manifestUrl, url);
    CHECK_EQ_STR(m.baseUrl, "https://hdhub.example/eyJ0b3Jib3giOiJ1bnNldCJ9/");
    CHECK(m.hasResource("stream"));
    CHECK(m.hasResource("catalog"));
    CHECK(m.hasResource("meta"));
    CHECK(!m.hasResource("subtitles"));
    CHECK(m.hasType("movie"));
    CHECK(m.hasType("series"));
    CHECK(!m.hasType("anime"));

    AddonManifest bad;
    CHECK(!parseManifest("{ not json", url, bad));
    CHECK(!parseManifest(R"({"id": "x"})", url, bad));
    CHECK(!parseManifest(R"({"name": "No Id"})", url, bad));
}

static void testBuiltinUrls() {
    std::printf("[test] builtin addon urls\n");
    const auto& urls = builtinAddonUrls();
    CHECK(!urls.empty());
    if (urls.empty()) return;
    CHECK(urls[0].find("hdhub.thevolecitor.qzz.io") != std::string::npos);
    CHECK(urls[0].find("manifest.json") != std::string::npos);
    CHECK_EQ_INT(urls.size(), 16);
    bool hasTorrentio = false;
    bool hasPlavio = false;
    bool hasPengu = false;
    bool hasKnightcrawler = false;
    bool hasCyberflix = false;
    bool hasComet = false;
    bool hasMediaFusion = false;
    bool hasNoTorrent = false;
    bool hasSubV3 = false;
    bool hasSubPro = false;
    bool hasSubSource = false;
    bool hasFreeClaw = false;
    bool hasMoviezz = false;
    bool hasOnePaceOne = false;
    bool hasOnePaceTwo = false;
    const std::string freeClawUrl = "https://freeclaw.duckbuck812.workers.dev/c/eyJ0IjoiM3M1YTBzM2Y1YyJ9/manifest.json";
    const std::string moviezzUrl = "https://moviezz.pxxl.pro/u/b798e3d0c4e1041950e826f0818899d4/manifest.json";
    const std::string onepaceOneUrl = "https://fedew04.github.io/OnePaceStremio/manifest.json";
    for (const auto& u : urls) {
        if (u.find("torrentio.strem.fun") != std::string::npos) hasTorrentio = true;
        if (u.find("hd.plavio.site") != std::string::npos && u.find("manifest.json") != std::string::npos) hasPlavio = true;
        if (u.find("pengu.uk") != std::string::npos && u.find("manifest.json") != std::string::npos) hasPengu = true;
        if (u.find("knightcrawler.elfhosted.com") != std::string::npos) hasKnightcrawler = true;
        if (u.find("cyberflix.elfhosted.com") != std::string::npos) hasCyberflix = true;
        if (u.find("comet.elfhosted.com") != std::string::npos) hasComet = true;
        if (u.find("mediafusion.elfhosted.com") != std::string::npos) hasMediaFusion = true;
        if (u.find("addon.notorrent2.workers.dev") != std::string::npos) hasNoTorrent = true;
        if (u.find("opensubtitles-v3.strem.io") != std::string::npos) hasSubV3 = true;
        if (u.find("opensubtitlesv3-pro.dexter21767.com") != std::string::npos) hasSubPro = true;
        if (u.find("subsource.strem.top") != std::string::npos) hasSubSource = true;
        if (u == freeClawUrl) hasFreeClaw = true;
        if (u == moviezzUrl) hasMoviezz = true;
        if (u == onepaceOneUrl) hasOnePaceOne = true;
        if (u.find("onepace.e6ip.com") != std::string::npos) hasOnePaceTwo = true;
    }
    CHECK(hasTorrentio);
    CHECK(hasPlavio);
    CHECK(hasPengu);
    CHECK(hasKnightcrawler);
    CHECK(hasCyberflix);
    CHECK(hasComet);
    CHECK(hasMediaFusion);
    CHECK(hasNoTorrent);
    CHECK(hasSubV3);
    CHECK(hasSubPro);
    CHECK(hasSubSource);
    CHECK(hasFreeClaw);
    CHECK(hasMoviezz);
    CHECK(hasOnePaceOne);
    CHECK(hasOnePaceTwo);

    // The two One Pace addons carry separate labels, whatever their manifest says.
    AddonManifest m;
    CHECK(parseManifest(R"({"id": "com.onepace.fedew", "name": "!!! OUTDATED !!! One Pace Addon", "description": "!!!!!! OUTDATED !!!!!! Get the new addon here: https://onepace.e6ip.com/"})", onepaceOneUrl, m));
    CHECK_EQ_STR(m.name, "One Pace Source One");
    CHECK_EQ_STR(m.description, "One Piece without the filler, cut to follow the manga.");
    CHECK(parseManifest(R"({"id": "org.onepace.rdbridge", "name": "One Pace Addon | P2P"})",
                        "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json", m));
    CHECK_EQ_STR(m.name, "One Pace Source Two (P2P)");
    CHECK(parseManifest(R"({"id": "other", "name": "Other Addon"})", "https://example.com/manifest.json", m));
    CHECK_EQ_STR(m.name, "Other Addon");
}

static void testAddonList() {
    std::printf("[test] addon list\n");
    std::vector<std::string> urls;
    CHECK(parseAddonList(R"({"addons": ["https://a.example/manifest.json", " https://b.example/manifest.json ", {"url": "https://c.example/manifest.json"}, "https://a.example/manifest.json", "ftp://bad.example/m.json", 7]})",
                         urls));
    CHECK_EQ_INT(urls.size(), 3);
    if (urls.size() == 3) {
        CHECK_EQ_STR(urls[0], "https://a.example/manifest.json");
        CHECK_EQ_STR(urls[1], "https://b.example/manifest.json");
        CHECK_EQ_STR(urls[2], "https://c.example/manifest.json");
    }
    CHECK(parseAddonList(R"(["http://plain.example/manifest.json"])", urls));
    CHECK_EQ_INT(urls.size(), 1);
    CHECK(!parseAddonList("not json", urls));
    CHECK(urls.empty());
    CHECK(!parseAddonList(R"({"addons": []})", urls));
    CHECK(!parseAddonList(R"json({"addons": ["ftp://x.example", "javascript:alert(1)"]})json", urls));
    std::string many = "{\"addons\":[";
    for (int i = 0; i < 80; ++i) {
        if (i) many += ",";
        many += "\"https://host" + std::to_string(i) + ".example/manifest.json\"";
    }
    many += "]}";
    CHECK(parseAddonList(many, urls));
    CHECK_EQ_INT(urls.size(), 64);

    // SD card cache: a valid list round-trips; an invalid list is never written.
    const std::string path = "build_host/test_addon_list.json";
    CHECK(saveAddonListFile(path, R"({"addons": ["https://one.example/manifest.json", "https://two.example/manifest.json"]})"));
    const std::vector<std::string> loaded = loadAddonListFile(path);
    CHECK_EQ_INT(loaded.size(), 2);
    if (loaded.size() == 2) CHECK_EQ_STR(loaded[1], "https://two.example/manifest.json");
    CHECK(!saveAddonListFile(path, "junk"));
    CHECK(loadAddonListFile("build_host/no_such_addon_list.json").empty());
    std::remove(path.c_str());
}

static void testStreamsResponse() {
    std::printf("[test] stream response mapping\n");
    const std::string body = R"({"streams": [
        {"name": "HDHub", "title": "Interstellar 2014 720p 1.6 GB", "url": "https://pixeldrain.dev/api/file/QpH2EFTz?download"},
        {"name": "Proxy", "title": "1080p", "url": "https://cdn.example/proxy.mkv",
         "behaviorHints": {"proxyHeaders": {"request": {"Referer": "https://example.org/", "User-Agent": "ProxyUA/1.0"}}, "videoSize": 1744830464}},
        {"title": "PenguPlay promo", "url": "https://pengu.uk/content/signin.mp4?token=1"},
        {"title": "You must sign in at pengu.uk to watch", "url": "https://pengu.uk/streams/1.mkv"},
        {"title": "PPV Feed", "externalUrl": "https://example.com/watch?url=https%3A%2F%2Fplayer.example%2Fstream"},
        {"name": "Torrentio", "title": "Interstellar 2014 1080p", "infoHash": "ABC123DEF", "fileIdx": 3,
         "sources": ["tracker:http://bt.example.com:80/announce", "dht:1.2.3.4:6881"]},
        {"name": "HLS", "title": "Live channel", "url": "https://cdn.example/live/master.m3u8?token=abc"},
        {"name": "Stremio", "title": "Some Movie 1080p", "url": "https://cdn.example/movie.mkv"},
        {"name": "Moviezz 4K VidLink", "description": "Ray Gunn (2026)\n4K\nSource: VidLink", "url": "https://cdn.example/moviezz.mkv"},
        {"name": "HDHub", "title": "Huge Movie 2025 1080p 5.2 GB", "url": "https://cdn.example/huge.mkv"},
        {"name": "HLS", "title": "Big live 5 GB", "url": "https://cdn.example/live/big.m3u8"}
    ]})";

    std::vector<StreamSource> out = parseStreamsResponse(body, "HDHub");
    // Two sign-in clips, the web-page-only entry and the 5.2 GB file are dropped.
    CHECK_EQ_INT(out.size(), 7);
    if (out.size() != 7) return;

    const StreamSource& direct = out[0];
    CHECK_EQ_INT(direct.fileIndex, -1);
    CHECK_EQ_STR(direct.sourceName, "HDHub");
    CHECK_EQ_STR(direct.url, "https://pixeldrain.dev/api/file/QpH2EFTz?download");
    CHECK(direct.serverName.find("HDHub") != std::string::npos);
    CHECK(direct.serverName.find("Interstellar") != std::string::npos);
    CHECK(!direct.isTorrent);
    CHECK(!direct.isM3u8);
    CHECK_EQ_STR(direct.quality, "720P");
    CHECK_EQ_STR(direct.size, "1.6 GB");
    CHECK(hasHeader(direct.headers, "User-Agent", "VLC"));

    const StreamSource& proxy = out[1];
    CHECK(hasHeader(proxy.headers, "Referer", "example.org"));
    CHECK(hasHeader(proxy.headers, "User-Agent", "ProxyUA"));
    CHECK_EQ_STR(proxy.size, "1.6 GB");

    const StreamSource& magnet = out[2];
    CHECK(magnet.isTorrent);
    CHECK(strutil::startsWith(magnet.url, "magnet:?xt=urn:btih:ABC123DEF"));
    CHECK(magnet.url.find("&tr=") != std::string::npos);
    // The addon's tracker from `sources` is kept; DHT nodes are not trackers.
    CHECK(magnet.url.find("bt.example.com") != std::string::npos);
    CHECK(magnet.url.find("1.2.3.4") == std::string::npos);
    CHECK_EQ_INT(magnet.fileIndex, 3);  // Stremio fileIdx picks the file inside the torrent
    CHECK_EQ_STR(magnet.quality, "1080P");
    CHECK(magnet.serverName.find("Torrentio") != std::string::npos);

    const StreamSource& hls = out[3];
    CHECK(hls.isM3u8);
    CHECK_EQ_STR(hls.url, "https://cdn.example/live/master.m3u8?token=abc");

    const StreamSource& fromTitle = out[4];
    CHECK_EQ_STR(fromTitle.quality, "1080P");

    // Moviezz sends only `description` for the stream text.
    const StreamSource& described = out[5];
    CHECK(described.serverName.find("Moviezz") != std::string::npos);
    CHECK(described.serverName.find("Ray Gunn") != std::string::npos);
    CHECK_EQ_STR(described.quality, "4K");

    // HLS is kept even when the label says over 4 GB: mpv reads it in small segments.
    const StreamSource& bigHls = out[6];
    CHECK(bigHls.isM3u8);
    CHECK_EQ_STR(bigHls.url, "https://cdn.example/live/big.m3u8");

    // A bad body yields nothing instead of throwing.
    CHECK(parseStreamsResponse("{ nope", "HDHub").empty());
    CHECK(parseStreamsResponse(R"({"streams": []})", "HDHub").empty());

    // Torrents: 0 seeders cannot stream and is dropped; a known count stays.
    auto torrents = parseStreamsResponse(
        R"({"streams":[{"name":"Torrentio","title":"Show 1080p Seeders: 0","infoHash":"DEAD0001"},{"name":"Torrentio","title":"Show 1080p Seeders: 25","infoHash":"LIVE0002"}]})",
        "Torrentio");
    CHECK_EQ_INT(torrents.size(), 1);
    if (torrents.size() == 1) {
        CHECK(torrents[0].isTorrent);
        CHECK_EQ_INT(torrents[0].seeders, 25);
    }

    // One Pace P2P stream: a torrent with no seeder count stays; the recruiting notice
    // (no url, no infoHash) is dropped and the release name leaves the audio tag unknown.
    auto pace = parseStreamsResponse(
        R"({"streams":[{"name":"P2P 1080p","title":"Romance Dawn 01\n397.70 MB\n[One Pace][E5F09F49]","infoHash":"cdab4a928dbbff643bbe5531f216eb36a60c85af","sources":["tracker:udp://tracker.opentrackr.org:1337/announce"]},{"name":"One Pace Addon","title":"One Pace is recruiting","infoHash":""}]})",
        "One Pace Source Two (P2P)");
    CHECK_EQ_INT(pace.size(), 1);
    if (pace.size() == 1) {
        CHECK(pace[0].isTorrent);
        CHECK_EQ_INT(pace[0].seeders, -1);
        CHECK(pace[0].url.find("cdab4a928dbbff643bbe5531f216eb36a60c85af") != std::string::npos);
        CHECK(releaseAudioTag(pace[0].serverName) == ReleaseAudio::Unknown);
    }
}

static void testCinemeta() {
    std::printf("[test] cinemeta catalogs, search and episodes\n");
    const std::string body = R"({"metas": [
        {"id": "tt0816692", "type": "movie", "name": "Interstellar", "poster": "https://img/p.jpg", "releaseInfo": "2014", "imdbRating": "8.7", "description": "Space."},
        {"id": "", "name": "No id"},
        {"name": "No id 2"},
        {"id": "tt4574334", "type": "series", "name": "Stranger Things", "releaseInfo": "2016-2025"}
    ]})";
    auto items = parseCatalogResponse(body);
    CHECK_EQ_INT(items.size(), 2);
    if (items.size() == 2) {
        CHECK_EQ_STR(items[0].id, "tt0816692");
        CHECK_EQ_STR(items[0].type, "movie");
        CHECK_EQ_STR(items[0].name, "Interstellar");
        CHECK_EQ_STR(items[0].releaseInfo, "2014");
        CHECK_EQ_STR(items[1].name, "Stranger Things");
    }
    CHECK(parseCatalogResponse("{ broken").empty());

    MockHttpClient http;
    const std::string topUrl = "https://v3-cinemeta.strem.io/catalog/movie/top.json";
    http.onGet(topUrl, jsonResponse(body));
    auto top = fetchCatalog(http, "movie", "top");
    CHECK_EQ_INT(top.size(), 2);
    CHECK_EQ_INT(http.getCount(topUrl), 1);

    const std::string searchUrl =
        "https://v3-cinemeta.strem.io/catalog/series/top/search=breaking%20bad.json";
    http.onGet(searchUrl, jsonResponse(R"({"metas":[{"id":"tt0903747","type":"series","name":"Breaking Bad"}]})"));
    auto found = fetchCatalog(http, "series", "top", "breaking bad");
    CHECK_EQ_INT(found.size(), 1);
    if (!found.empty()) CHECK_EQ_STR(found[0].name, "Breaking Bad");
    CHECK_EQ_INT(http.getCount(searchUrl), 1);

    const std::string meta = R"({"meta": {"id": "tt0944947", "videos": [
        {"id": "tt0944947:1:2", "season": 1, "episode": 2, "name": "The Kingsroad", "overview": "o", "released": "2011-04-24"},
        {"id": "tt0944947:1:1", "season": 1, "episode": 1, "name": "Winter Is Coming"},
        {"id": "tt0944947:1:1", "season": 1, "episode": 1, "name": "Winter Is Coming"},
        {"id": "tt0944947:0:0", "season": 0, "episode": 0, "name": "Special"},
        {"id": "tt0944947:2:1", "season": 2, "episode": 1, "name": "The North Remembers"}
    ]}})";
    auto eps = parseMetaVideos(meta);
    CHECK_EQ_INT(eps.size(), 3);
    if (eps.size() == 3) {
        CHECK_EQ_INT(eps[0].season, 1);
        CHECK_EQ_INT(eps[0].episode, 1);
        CHECK_EQ_STR(eps[0].name, "Winter Is Coming");
        CHECK_EQ_STR(eps[0].id, "tt0944947:1:1");
        CHECK_EQ_INT(eps[1].episode, 2);
        CHECK_EQ_STR(eps[1].id, "tt0944947:1:2");
        CHECK_EQ_INT(eps[2].season, 2);
    }

    const std::string seriesMetaUrl = "https://v3-cinemeta.strem.io/meta/series/tt0944947.json";
    http.onGet(seriesMetaUrl, jsonResponse(meta));
    auto eps2 = fetchEpisodes(http, "tt0944947");
    CHECK_EQ_INT(eps2.size(), 3);
    CHECK_EQ_INT(http.getCount(seriesMetaUrl), 1);
}

static void testOnePace() {
    std::printf("[test] one pace\n");
    // Clean labels and ids.
    CHECK_EQ_STR(cleanAddonTitle("OUTDATED - CHECK DESCRIPTION - One Pace"), "One Pace");
    CHECK_EQ_STR(cleanAddonTitle("outdated - one pace"), "one pace");
    CHECK_EQ_STR(cleanAddonTitle("  One Pace  "), "One Pace");
    CHECK_EQ_STR(cleanAddonTitle("OUTDATED -"), "OUTDATED -");
    CHECK_EQ_STR(cleanAddonDescription(""), "");
    CHECK_EQ_STR(cleanAddonDescription("Fan edit"), "Fan edit");
    CHECK_EQ_STR(cleanAddonDescription("!! OUTDATED !! Get the new addon here: https://onepace.e6ip.com/"),
                 "One Piece without the filler, cut to follow the manga.");
    CHECK_EQ_STR(cleanAddonDescription("Fan edit\n!!!!!! OUTDATED !!!!!! Get the new addon here: https://onepace.e6ip.com/"),
                 "Fan edit");
    CHECK(isOnePaceId("pp_onepace"));
    CHECK(isOnePaceId("pp_onepacee"));
    CHECK(!isOnePaceId("tt1234567"));
    CHECK(isOnePaceAddonUrl("https://fedew04.github.io/OnePaceStremio/manifest.json"));
    CHECK(isOnePaceAddonUrl("https://onepace.e6ip.com/abc/manifest.json"));
    CHECK(!isOnePaceAddonUrl("https://torrentio.strem.fun/manifest.json"));

    const std::vector<OnePaceSource> sources = onePaceSources();
    CHECK_EQ_INT(sources.size(), 2);
    if (sources.size() == 2) {
        CHECK_EQ_STR(sources[0].label, "One Pace Source One");
        CHECK_EQ_STR(sources[1].label, "One Pace Source Two (P2P)");
        CHECK_EQ_STR(sources[0].baseUrl, "https://fedew04.github.io/OnePaceStremio/");
        CHECK_EQ_STR(sources[1].baseUrl,
                     "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/");
        CHECK_EQ_STR(sources[0].catalogType, "series");
        CHECK_EQ_STR(sources[1].catalogType, "anime");
    }
    CHECK_EQ_STR(onePaceBaseUrlFor("pp_onepace"), "https://fedew04.github.io/OnePaceStremio/");
    CHECK(onePaceBaseUrlFor("pp_onepacee").find("onepace.e6ip.com") != std::string::npos);
    CHECK(onePaceBaseUrlFor("tt1234567").empty());

    // Catalogues: each title carries its source label in the name.
    const std::string catOne =
        R"({"metas":[{"type":"series","id":"pp_onepace","name":"One Pace","poster":"https://img/one.jpg"}]})";
    auto one = parseOnePaceCatalog(catOne, sources[0]);
    CHECK_EQ_INT(one.size(), 1);
    if (!one.empty()) {
        CHECK_EQ_STR(one[0].item.id, "pp_onepace");
        CHECK_EQ_STR(one[0].item.type, "series");
        CHECK_EQ_STR(one[0].item.name, "One Pace - Source One");
        CHECK_EQ_STR(one[0].item.poster, "https://img/one.jpg");
        CHECK_EQ_STR(one[0].addonName, "One Pace Source One");
        CHECK_EQ_STR(one[0].baseUrl, "https://fedew04.github.io/OnePaceStremio/");
    }
    const std::string catTwo = R"({"metas":[
        {"id":"pp_onepacee","type":"series","name":"One Pace","poster":"https://img/p.jpg","imdbRating":"9.0"},
        {"id":"pp_muhnpace","type":"series","name":"Muhn Pace","poster":"https://img/m.jpg"},
        {"id":"","name":"No id"},{"id":"pp_x"}
    ]})";
    auto two = parseOnePaceCatalog(catTwo, sources[1]);
    CHECK_EQ_INT(two.size(), 2);
    if (two.size() == 2) {
        CHECK_EQ_STR(two[0].item.name, "One Pace - Source Two (P2P)");
        CHECK_EQ_STR(two[0].item.imdbRating, "9.0");
        CHECK_EQ_STR(two[1].item.id, "pp_muhnpace");
        CHECK_EQ_STR(two[1].item.name, "Muhn Pace - Source Two (P2P)");
    }
    CHECK(parseOnePaceCatalog("{ nope", sources[0]).empty());

    // One Pace search (Vidiio Anime Search): title or add-on label, no case; empty keeps all.
    CHECK_EQ_INT(searchOnePaceTitles(two, "").size(), 2);
    auto searchMuhn = searchOnePaceTitles(two, "MUHN");
    CHECK_EQ_INT(searchMuhn.size(), 1);
    if (!searchMuhn.empty()) CHECK_EQ_STR(searchMuhn[0].item.id, "pp_muhnpace");
    CHECK_EQ_INT(searchOnePaceTitles(two, "one pace").size(), 2);
    CHECK_EQ_INT(searchOnePaceTitles(two, "source two").size(), 2);
    CHECK(searchOnePaceTitles(two, "zzz").empty());

    // Source One meta: no season names, arcs come from the video id prefixes.
    const std::string metaOne = R"({"meta":{"id":"pp_onepace","type":"series","name":"OUTDATED - CHECK DESCRIPTION - One Pace",
        "poster":"https://img/one.jpg","description":"Fan edit",
        "videos":[
            {"season":2,"episode":1,"id":"OR_1","title":"Enter: Nami"},
            {"season":1,"episode":2,"id":"RO_2","title":"They Call Him Straw Hat Luffy"},
            {"season":1,"episode":1,"id":"RO_1","title":"Romance Dawn, the Dawn of an Adventure"}
        ]}})";
    OnePaceMeta m1;
    CHECK(parseOnePaceMeta(metaOne, m1));
    CHECK_EQ_STR(m1.name, "One Pace");
    CHECK_EQ_STR(m1.poster, "https://img/one.jpg");
    CHECK_EQ_STR(m1.description, "Fan edit");
    CHECK_EQ_INT(m1.episodes.size(), 3);
    if (m1.episodes.size() == 3) {
        CHECK_EQ_INT(m1.episodes[0].season, 1);
        CHECK_EQ_INT(m1.episodes[0].episode, 1);
        CHECK_EQ_STR(m1.episodes[0].id, "RO_1");
        CHECK_EQ_STR(m1.episodes[0].name, "Romance Dawn, the Dawn of an Adventure");
        CHECK_EQ_STR(m1.episodes[2].id, "OR_1");
    }
    CHECK_EQ_INT(m1.seasonNames.size(), 2);
    if (m1.seasonNames.size() == 2) {
        CHECK_EQ_STR(m1.seasonNames[0].second, "Romance Dawn");
        CHECK_EQ_STR(m1.seasonNames[1].second, "Orange Town");
    }
    CHECK_EQ_STR(onePaceVideoId(m1, 2, 1), "OR_1");
    CHECK_EQ_STR(onePaceVideoId(m1, 1, 2), "RO_2");
    CHECK(onePaceVideoId(m1, 9, 9).empty());

    // Source Two meta: named seasons (Specials + arcs) win over the prefix table.
    const std::string metaTwo = R"({"meta":{"id":"pp_onepacee","name":"One Pace","description":"!! OUTDATED !! Get the new addon here: https://onepace.e6ip.com/","seasons":[
        {"season":0,"name":"Specials"},{"season":1,"name":"Romance Dawn"}],
        "videos":[
            {"id":"pp_special_fan_1","season":0,"episode":1,"title":"One Piece Fan Letter"},
            {"id":"RO_1","season":1,"episode":1,"title":"The Dawn of an Adventure"}
        ]}})";
    OnePaceMeta m2;
    CHECK(parseOnePaceMeta(metaTwo, m2));
    CHECK_EQ_STR(m2.description, "One Piece without the filler, cut to follow the manga.");
    CHECK_EQ_INT(m2.seasonNames.size(), 2);
    if (m2.seasonNames.size() == 2) {
        CHECK_EQ_STR(m2.seasonNames[0].second, "Specials");
        CHECK_EQ_STR(m2.seasonNames[1].second, "Romance Dawn");
    }
    CHECK_EQ_STR(onePaceVideoId(m2, 0, 1), "pp_special_fan_1");
    CHECK(!parseOnePaceMeta("{ nope", m2));
    CHECK(!parseOnePaceMeta(R"({"meta":{"name":"No id"}})", m2));

    // Network: both catalogues are read, the failing source is skipped.
    MockHttpClient http;
    http.onGet(sources[0].baseUrl + "catalog/series/seriesCatalog.json", jsonResponse(catOne));
    http.onGet(sources[1].baseUrl + "catalog/anime/seriesCatalog.json", jsonResponse(catTwo));
    auto all = fetchOnePaceTitles(http);
    CHECK_EQ_INT(all.size(), 3);
    const std::string metaUrl = sources[1].baseUrl + "meta/series/pp_onepacee.json";
    http.onGet(metaUrl, jsonResponse(metaTwo));
    OnePaceMeta fetched = fetchOnePaceMeta(http, sources[1].baseUrl, "pp_onepacee");
    CHECK(fetched.valid);
    CHECK_EQ_INT(http.getCount(metaUrl), 1);
    HttpResponse missing;
    missing.code = 404;
    http.onGet(sources[0].baseUrl + "meta/series/pp_onepace.json", missing);
    CHECK(!fetchOnePaceMeta(http, sources[0].baseUrl, "pp_onepace").valid);

    // A catalogue source that fails is skipped; the other titles stay.
    MockHttpClient half;
    half.onGet(sources[0].baseUrl + "catalog/series/seriesCatalog.json", missing);
    half.onGet(sources[1].baseUrl + "catalog/anime/seriesCatalog.json", jsonResponse(catTwo));
    CHECK_EQ_INT(fetchOnePaceTitles(half).size(), 2);

    // The two canonical One Pace manifest URLs: both are always kept in the add-on list,
    // stale One Pace URLs are replaced and extra copies are dropped.
    const std::vector<std::string>& paceManifestUrls = onePaceManifestUrls();
    CHECK_EQ_INT(paceManifestUrls.size(), 2);
    if (paceManifestUrls.size() == 2) {
        CHECK_EQ_STR(paceManifestUrls[0], "https://fedew04.github.io/OnePaceStremio/manifest.json");
        CHECK_EQ_STR(paceManifestUrls[1],
                     "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json");
    }
    std::vector<std::string> addonList = {"https://example.com/manifest.json"};
    ensureOnePaceManifestUrls(addonList);
    CHECK_EQ_INT(addonList.size(), 3);
    if (addonList.size() == 3) {
        CHECK_EQ_STR(addonList[0], "https://example.com/manifest.json");
        CHECK_EQ_STR(addonList[1], "https://fedew04.github.io/OnePaceStremio/manifest.json");
        CHECK_EQ_STR(addonList[2],
                     "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json");
    }
    std::vector<std::string> staleList = {
        "https://example.com/manifest.json",
        "https://old.example/OnePaceStremio/manifest.json",
        "https://onepace.e6ip.com/OLD/manifest.json",
        "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json"};
    ensureOnePaceManifestUrls(staleList);
    CHECK_EQ_INT(staleList.size(), 3);
    if (staleList.size() == 3) {
        CHECK_EQ_STR(staleList[0], "https://example.com/manifest.json");
        CHECK_EQ_STR(staleList[1], "https://fedew04.github.io/OnePaceStremio/manifest.json");
        CHECK_EQ_STR(staleList[2],
                     "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json");
    }
    ensureOnePaceManifestUrls(staleList);
    CHECK_EQ_INT(staleList.size(), 3);

    // The active add-on list decides where the One Pace sources are: an online update can
    // move them. A missing source falls back to its canonical URL; an empty list is built in.
    setOnePaceAddonUrls({"https://mirror.example/onepacestremio/manifest.json",
                         "https://other.example/manifest.json",
                         "https://mirror.example/onepace.e6ip.com/manifest.json"});
    const std::vector<OnePaceSource> moved = onePaceSources();
    CHECK_EQ_INT(moved.size(), 2);
    if (moved.size() == 2) {
        CHECK_EQ_STR(moved[0].baseUrl, "https://mirror.example/onepacestremio/");
        CHECK_EQ_STR(moved[1].baseUrl, "https://mirror.example/onepace.e6ip.com/");
    }
    setOnePaceAddonUrls({"https://only.example/onepace.e6ip.com/manifest.json"});
    CHECK_EQ_STR(onePaceSources()[0].baseUrl, "https://fedew04.github.io/OnePaceStremio/");
    CHECK_EQ_STR(onePaceBaseUrlFor("pp_onepace"), "https://fedew04.github.io/OnePaceStremio/");
    CHECK(onePaceBaseUrlFor("pp_onepacee").find("only.example") != std::string::npos);
    setOnePaceAddonUrls({});
    CHECK_EQ_STR(onePaceSources()[0].baseUrl, "https://fedew04.github.io/OnePaceStremio/");
    CHECK_EQ_STR(onePaceSources()[1].baseUrl,
                 "https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/");
}

static void testVerifierRules() {
    std::printf("[test] verifier rules\n");
    CHECK_EQ_INT((int)judgeResponse(200, "text/html", "<!DOCTYPE html><html>", false).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_STR(judgeResponse(200, "text/html", "<html>", false).note, "Not a video");
    CHECK_EQ_INT((int)judgeResponse(206, "video/x-matroska", "\x1a\x45\xdf\xa3", false).status,
                 (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(403, "video/x-matroska", "", false).status,
                 (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(judgeResponse(403, "video/x-matroska", "", false).note, "HTTP 403");
    CHECK_EQ_INT((int)judgeResponse(401, "", "", false).status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(judgeResponse(401, "", "", false).note, "HTTP 401");
    CHECK_EQ_INT((int)judgeResponse(429, "", "", false).status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(judgeResponse(429, "", "", false).note, "Busy");
    CHECK_EQ_INT((int)judgeResponse(404, "", "", false).status, (int)SourceStatus::DEAD);
    CHECK_EQ_STR(judgeResponse(404, "", "", false).note, "HTTP 404");
    // A server error is not proof of a dead link: keep it unverified and retry once.
    CHECK_EQ_INT((int)judgeResponse(502, "", "", false).status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(judgeResponse(502, "", "", false).note, "HTTP 502");
    CHECK_EQ_INT((int)judgeResponse(503, "text/html", "<html>busy</html>", false).status,
                 (int)SourceStatus::UNKNOWN);
    CHECK_EQ_INT((int)judgeResponse(200, "application/vnd.apple.mpegurl", "#EXTM3U\n#EXT-X-VERSION:3", true).status,
                 (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "application/vnd.apple.mpegurl", "<html>", true).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_STR(judgeResponse(200, "application/vnd.apple.mpegurl", "<html>", true).note, "Bad playlist");
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp2t", "<html>", true).status, (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "application/json", "{}", false).status, (int)SourceStatus::DEAD);

    // Magic bytes decide what a link is, not the URL suffix or Content-Type.
    const std::string mp4 = std::string("\x00\x00\x00\x18", 4) + "ftypisom" + std::string(16, '\0');
    CHECK_EQ_INT((int)judgeResponse(200, "text/html", mp4, false).status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "application/octet-stream",
                                    std::string("\x1a\x45\xdf\xa3\x9f\x42", 6), false)
                     .status,
                 (int)SourceStatus::WORKING);
    std::string avi = "RIFF";
    avi.append(4, '\0');
    avi += "AVI LIST";
    CHECK_EQ_INT((int)judgeResponse(200, "text/plain", avi, false).status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "", std::string("FLV\x01\x05\x00\x00", 7), false).status,
                 (int)SourceStatus::WORKING);
    std::string ts(377, '\0');
    ts[0] = 0x47;
    ts[188] = 0x47;
    ts[376] = 0x47;
    CHECK_EQ_INT((int)judgeResponse(200, "text/plain", ts, false).status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "", std::string("\x00\x00\x01\xba\x44\x00", 6), false).status,
                 (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "", std::string("OggS\x00\x02", 6), false).status,
                 (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "", std::string("\x30\x26\xb2\x75\x8e\x66\xcf\x11", 8), false).status,
                 (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)judgeResponse(200, "", std::string("ID3\x04\x00\x00", 6), false).status,
                 (int)SourceStatus::WORKING);

    // Archives, pictures and PDFs are dead even when the server calls them video.
    CHECK_EQ_STR(judgeResponse(200, "video/mp4", std::string("\x50\x4b\x03\x04\x14\x00", 6), false).note,
                 "Not a video");
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", std::string("\x50\x4b\x05\x06", 4), false).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", "Rar!\x1a\x07\x00", false).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", std::string("\x1f\x8b\x08\x00", 4), false).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", "%PDF-1.7", false).status, (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", std::string("\x89PNG\r\n", 6), false).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", std::string("\xff\xd8\xff\xe0", 4), false).status,
                 (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", "GIF89a", false).status, (int)SourceStatus::DEAD);
    std::string webp = "RIFF";
    webp.append(4, '\0');
    webp += "WEBPVP8 ";
    CHECK_EQ_INT((int)judgeResponse(200, "video/mp4", webp, false).status, (int)SourceStatus::DEAD);

    // A playlist body is HLS whatever the URL or Content-Type says.
    SourceHealth hlsBody = judgeResponse(200, "text/plain", "#EXTM3U\n#EXT-X-VERSION:3", false);
    CHECK_EQ_INT((int)hlsBody.status, (int)SourceStatus::WORKING);
    CHECK(hlsBody.isHls);
    SourceHealth bomHls = judgeResponse(200, "application/octet-stream", "\xef\xbb\xbf\n#EXTM3U\n", false);
    CHECK_EQ_INT((int)bomHls.status, (int)SourceStatus::WORKING);
    CHECK(bomHls.isHls);
    // A real MP4 behind an m3u8 URL is not called a bad playlist.
    SourceHealth mp4AtM3u8 = judgeResponse(200, "application/vnd.apple.mpegurl", mp4, true);
    CHECK_EQ_INT((int)mp4AtM3u8.status, (int)SourceStatus::WORKING);
    CHECK(!mp4AtM3u8.isHls);

    // DASH manifests: offered as UNKNOWN "DASH" (mpv cannot open them reliably), flagged.
    SourceHealth dashType = judgeResponse(200, "application/dash+xml", "<MPD>", false);
    CHECK_EQ_INT((int)dashType.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(dashType.note, "DASH");
    CHECK(dashType.isDash);
    SourceHealth dashBody = judgeResponse(200, "text/plain", "<?xml version=\"1.0\"?><MPD>", false);
    CHECK_EQ_INT((int)dashBody.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(dashBody.note, "DASH");
    CHECK(dashBody.isDash);

    CHECK(shouldRetry(SourceHealth::unknown("Slow")));
    CHECK(shouldRetry(SourceHealth::unknown("Busy")));
    CHECK(shouldRetry(SourceHealth::unknown("")));
    CHECK(shouldRetry(SourceHealth::unknown("HTTP 503")));
    CHECK(shouldRetry(SourceHealth::unknown("Unreachable")));
    CHECK(!shouldRetry(SourceHealth::unknown("HTTP 403")));
    CHECK(!shouldRetry(SourceHealth::unknown("HTTP 401")));
    CHECK(!shouldRetry(SourceHealth::unknown("Web player")));
    CHECK(!shouldRetry(SourceHealth::unknown("DASH")));
    CHECK(!shouldRetry(SourceHealth::dead("HTTP 404")));
    CHECK(!shouldRetry(SourceHealth::working(120, "120 ms")));
    CHECK(!shouldRetry(SourceHealth::checking()));

    CHECK(isTorrentUrl("magnet:?xt=urn:btih:abc"));
    CHECK(isTorrentUrl("https://example.com/file.torrent?x=1"));
    CHECK(!isTorrentUrl("https://example.com/movie.mkv"));

    CHECK_EQ_INT((int)judgeTorrent(-1).status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(judgeTorrent(-1).note, "Torrent");
    CHECK_EQ_INT((int)judgeTorrent(0).status, (int)SourceStatus::DEAD);
    CHECK_EQ_STR(judgeTorrent(0).note, "No seeders");
    CHECK_EQ_INT((int)judgeTorrent(12).status, (int)SourceStatus::WORKING);
    CHECK(judgeTorrent(12).note.find("12") != std::string::npos);
}

static void testSortSources() {
    std::printf("[test] source sorting\n");
    auto make = [](const std::string& name, const std::string& url, const std::string& quality,
                   bool torrent, SourceStatus st, long latency) {
        StreamSource s;
        s.serverName = name;
        s.url = url;
        s.quality = quality;
        s.isTorrent = torrent;
        s.health.status = st;
        s.health.latencyMs = latency;
        return s;
    };
    std::vector<StreamSource> v;
    v.push_back(make("A 1080p slow", "https://a.example/v.mkv", "1080P", false, SourceStatus::WORKING, 500));
    v.push_back(make("B 720p fast", "https://b.example/v.mkv", "720P", false, SourceStatus::WORKING, 100));
    v.push_back(make("C 1080p fast", "https://c.example/v.mkv", "1080P", false, SourceStatus::WORKING, 200));
    v.push_back(make("D torrent 1080p", "magnet:?xt=urn:btih:ddd", "1080P", true, SourceStatus::WORKING, -1));
    v.push_back(make("E unverified", "https://e.example/v.mkv", "", false, SourceStatus::UNKNOWN, -1));
    v.push_back(make("F dead", "https://f.example/v.mkv", "1080P", false, SourceStatus::DEAD, -1));
    v.push_back(make("G checking", "https://g.example/v.mkv", "1080P", false, SourceStatus::CHECKING, -1));

    sortSources(v);
    CHECK_EQ_INT(v.size(), 7);
    if (v.size() != 7) return;
    CHECK_EQ_STR(v[0].serverName, "C 1080p fast");      // WORKING direct 1080P, 200 ms
    CHECK_EQ_STR(v[1].serverName, "A 1080p slow");      // WORKING direct 1080P, 500 ms
    CHECK_EQ_STR(v[2].serverName, "B 720p fast");       // WORKING direct 720P
    CHECK_EQ_STR(v[3].serverName, "D torrent 1080p");   // torrent after direct links
    CHECK_EQ_STR(v[4].serverName, "G checking");        // CHECKING tier
    CHECK_EQ_STR(v[5].serverName, "E unverified");      // UNKNOWN tier
    CHECK_EQ_STR(v[6].serverName, "F dead");            // DEAD tier
}

static void testVerifySources() {
    std::printf("[test] verifySources (probes, retry, ordering)\n");
    MockHttpClient http;
    http.onProbe("https://good.example/a.mkv", probeOk());
    HttpResponse notFound;
    notFound.code = 404;
    http.onProbe("https://missing.example/b.mkv", notFound);
    HttpResponse forbiddenResp;
    forbiddenResp.code = 403;
    http.onProbe("https://locked.example/d.mkv", forbiddenResp);
    HttpResponse timeout;
    timeout.code = 0;
    timeout.timedOut = true;
    timeout.error = "Operation timed out";
    http.queueProbe("https://slow.example/c.mkv", timeout);
    http.queueProbe("https://slow.example/c.mkv", probeOk());

    auto makeDirect = [](const std::string& name, const std::string& url, const std::string& quality) {
        StreamSource s;
        s.serverName = name;
        s.url = url;
        s.sourceName = "Test";
        s.quality = quality;
        return s;
    };
    std::vector<StreamSource> sources;
    sources.push_back(makeDirect("Good 1080p", "https://good.example/a.mkv", "1080P"));
    sources.push_back(makeDirect("Missing 1080p", "https://missing.example/b.mkv", "1080P"));
    {
        StreamSource t;
        t.serverName = "Torrent 1080p";
        t.url = "magnet:?xt=urn:btih:abcdef0123456789";
        t.sourceName = "Torrentio";
        t.quality = "1080P";
        t.isTorrent = true;
        t.seeders = 50;
        sources.push_back(t);
    }
    sources.push_back(makeDirect("Slow 720p", "https://slow.example/c.mkv", "720P"));
    sources.push_back(makeDirect("Forbidden 1080p", "https://locked.example/d.mkv", "1080P"));

    int progressCalls = 0;
    int lastTotal = 0;
    verifySources(http, sources, [&](int, int total) {
        ++progressCalls;
        lastTotal = total;
    });

    CHECK_EQ_INT(sources.size(), 5);
    CHECK(progressCalls > 0);
    if (progressCalls > 0) CHECK_EQ_INT(lastTotal, 5);

    const StreamSource* good = findSource(sources, "Good 1080p");
    const StreamSource* missing = findSource(sources, "Missing 1080p");
    const StreamSource* torrent = findSource(sources, "Torrent 1080p");
    const StreamSource* slow = findSource(sources, "Slow 720p");
    const StreamSource* forbidden = findSource(sources, "Forbidden 1080p");
    CHECK(good && missing && torrent && slow && forbidden);
    if (good) {
        CHECK_EQ_INT((int)good->health.status, (int)SourceStatus::WORKING);
        CHECK(good->health.latencyMs >= 0);
    }
    if (missing) {
        CHECK_EQ_INT((int)missing->health.status, (int)SourceStatus::DEAD);
        CHECK_EQ_STR(missing->health.note, "HTTP 404");
    }
    if (torrent) {
        CHECK_EQ_INT((int)torrent->health.status, (int)SourceStatus::WORKING);
        CHECK(torrent->health.note.find("50") != std::string::npos);
    }
    if (slow) {
        CHECK_EQ_INT((int)slow->health.status, (int)SourceStatus::WORKING);
    }
    if (forbidden) {
        CHECK_EQ_INT((int)forbidden->health.status, (int)SourceStatus::UNKNOWN);
        CHECK_EQ_STR(forbidden->health.note, "HTTP 403");
    }

    // Sorted: working direct 1080P, working direct 720P, working torrent, unverified, dead.
    CHECK_EQ_STR(sources[0].serverName, "Good 1080p");
    CHECK_EQ_STR(sources[1].serverName, "Slow 720p");
    CHECK_EQ_STR(sources[2].serverName, "Torrent 1080p");
    CHECK_EQ_STR(sources[3].serverName, "Forbidden 1080p");
    CHECK_EQ_STR(sources[4].serverName, "Missing 1080p");

    // Retry behaviour: the slow link timed out once, was retried, then answered.
    CHECK_EQ_INT(http.probeCount("https://slow.example/c.mkv"), 2);
    CHECK_EQ_INT(http.probeCount("https://good.example/a.mkv"), 1);
    CHECK_EQ_INT(http.probeCount("https://missing.example/b.mkv"), 1);   // 404 is definite
    CHECK_EQ_INT(http.probeCount("https://locked.example/d.mkv"), 1);    // 403 is definite
    CHECK_EQ_INT(http.totalRequestsMatching("magnet:"), 0);              // torrents are not probed
}

static void testVerifyRangeRetryAndHls() {
    std::printf("[test] verify range retry, HLS flag, failover pick\n");
    MockHttpClient http;
    HttpResponse notSatisfiable;
    notSatisfiable.code = 416;
    http.queueProbe("https://range.example/e.mkv", notSatisfiable);
    http.onGet("https://range.example/e.mkv", probeOk());
    HttpResponse playlist;
    playlist.code = 200;
    playlist.contentType = "text/plain";
    playlist.body = "#EXTM3U\n#EXT-X-VERSION:3\n";
    http.onProbe("https://hls.example/play", playlist);

    std::vector<StreamSource> v;
    StreamSource a;
    a.serverName = "Range limited";
    a.url = "https://range.example/e.mkv";
    v.push_back(a);
    StreamSource b;
    b.serverName = "Playlist without suffix";
    b.url = "https://hls.example/play";
    v.push_back(b);

    verifySources(http, v);
    const StreamSource* range = findSource(v, "Range limited");
    const StreamSource* hls = findSource(v, "Playlist without suffix");
    CHECK(range && hls);
    if (range) {
        CHECK_EQ_INT((int)range->health.status, (int)SourceStatus::WORKING);
    }
    CHECK_EQ_INT(http.probeCount("https://range.example/e.mkv"), 1);
    CHECK(http.getCount("https://range.example/e.mkv") >= 1);
    if (hls) {
        CHECK_EQ_INT((int)hls->health.status, (int)SourceStatus::WORKING);
        CHECK(hls->isM3u8);
        CHECK(hls->health.isHls);
    }

    // Hosts that refuse a Range request with 403/405: a plain GET can still work. A plain
    // GET that also says 403 keeps the link unverified (no second probe).
    MockHttpClient rangeHttp;
    HttpResponse range403;
    range403.code = 403;
    rangeHttp.queueProbe("https://range403.example/a.mkv", range403);
    rangeHttp.onGet("https://range403.example/a.mkv", probeOk());
    HttpResponse range405;
    range405.code = 405;
    rangeHttp.queueProbe("https://range405.example/b.mkv", range405);
    rangeHttp.onGet("https://range405.example/b.mkv", probeOk());
    rangeHttp.onProbe("https://still403.example/c.mkv", range403);
    rangeHttp.onGet("https://still403.example/c.mkv", range403);
    std::vector<StreamSource> ranged;
    StreamSource r1;
    r1.serverName = "Range 403";
    r1.url = "https://range403.example/a.mkv";
    ranged.push_back(r1);
    StreamSource r2;
    r2.serverName = "Range 405";
    r2.url = "https://range405.example/b.mkv";
    ranged.push_back(r2);
    StreamSource r3;
    r3.serverName = "Still 403";
    r3.url = "https://still403.example/c.mkv";
    ranged.push_back(r3);
    verifySources(rangeHttp, ranged);
    const StreamSource* fixed403 = findSource(ranged, "Range 403");
    const StreamSource* fixed405 = findSource(ranged, "Range 405");
    const StreamSource* still403 = findSource(ranged, "Still 403");
    CHECK(fixed403 && fixed405 && still403);
    if (fixed403) CHECK_EQ_INT((int)fixed403->health.status, (int)SourceStatus::WORKING);
    if (fixed405) CHECK_EQ_INT((int)fixed405->health.status, (int)SourceStatus::WORKING);
    if (still403) {
        CHECK_EQ_INT((int)still403->health.status, (int)SourceStatus::UNKNOWN);
        CHECK_EQ_STR(still403->health.note, "HTTP 403");
    }
    CHECK_EQ_INT(rangeHttp.probeCount("https://range403.example/a.mkv"), 1);
    CHECK(rangeHttp.getCount("https://range403.example/a.mkv") >= 1);
    CHECK_EQ_INT(rangeHttp.probeCount("https://still403.example/c.mkv"), 1);

    // 5xx and network errors are retried; a link that answers on the retry is Working.
    MockHttpClient retryHttp;
    HttpResponse busy503;
    busy503.code = 503;
    retryHttp.queueProbe("https://busy.example/a.mkv", busy503);
    retryHttp.queueProbe("https://busy.example/a.mkv", probeOk());
    HttpResponse reset;
    reset.code = 0;
    reset.error = "Connection reset by peer";
    retryHttp.queueProbe("https://reset.example/b.mkv", reset);
    retryHttp.queueProbe("https://reset.example/b.mkv", probeOk());
    HttpResponse dnsFail;
    dnsFail.code = 0;
    dnsFail.error = "Could not resolve host";
    retryHttp.onProbe("https://down.example/c.mkv", dnsFail);
    std::vector<StreamSource> flaky;
    StreamSource f1;
    f1.serverName = "Busy then fine";
    f1.url = "https://busy.example/a.mkv";
    flaky.push_back(f1);
    StreamSource f2;
    f2.serverName = "Reset then fine";
    f2.url = "https://reset.example/b.mkv";
    flaky.push_back(f2);
    StreamSource f3;
    f3.serverName = "Down";
    f3.url = "https://down.example/c.mkv";
    flaky.push_back(f3);
    verifySources(retryHttp, flaky);
    const StreamSource* busyFine = findSource(flaky, "Busy then fine");
    const StreamSource* resetFine = findSource(flaky, "Reset then fine");
    const StreamSource* down = findSource(flaky, "Down");
    CHECK(busyFine && resetFine && down);
    if (busyFine) CHECK_EQ_INT((int)busyFine->health.status, (int)SourceStatus::WORKING);
    if (resetFine) CHECK_EQ_INT((int)resetFine->health.status, (int)SourceStatus::WORKING);
    if (down) {
        CHECK_EQ_INT((int)down->health.status, (int)SourceStatus::UNKNOWN);
        CHECK_EQ_STR(down->health.note, "Unreachable");
    }
    CHECK_EQ_INT(retryHttp.probeCount("https://busy.example/a.mkv"), 2);
    CHECK_EQ_INT(retryHttp.probeCount("https://reset.example/b.mkv"), 2);
    CHECK_EQ_INT(retryHttp.probeCount("https://down.example/c.mkv"), 2);

    // nextWorkingDirectIndex: working direct links only, skipping tried URLs, torrents,
    // dead links and web pages.
    std::vector<StreamSource> pick;
    StreamSource dead;
    dead.serverName = "Dead";
    dead.url = "https://d.example/v.mkv";
    dead.health = SourceHealth::dead("HTTP 404");
    pick.push_back(dead);
    StreamSource torrent;
    torrent.serverName = "Torrent";
    torrent.url = "magnet:?xt=urn:btih:abcdef";
    torrent.isTorrent = true;
    torrent.health = SourceHealth::working(-1, "5 seeders");
    pick.push_back(torrent);
    StreamSource page;
    page.serverName = "Page";
    page.url = "https://p.example/v.mkv";
    page.health = SourceHealth::dead("Not a video");
    pick.push_back(page);
    StreamSource one;
    one.serverName = "One";
    one.url = "https://one.example/v.mkv";
    one.health = SourceHealth::working(100, "100 ms");
    pick.push_back(one);
    StreamSource two;
    two.serverName = "Two";
    two.url = "https://two.example/v.mkv";
    two.health = SourceHealth::working(200, "200 ms");
    pick.push_back(two);
    CHECK_EQ_INT(nextWorkingDirectIndex(pick, {}), 3);
    CHECK_EQ_INT(nextWorkingDirectIndex(pick, {"https://one.example/v.mkv"}), 4);
    CHECK_EQ_INT(nextWorkingDirectIndex(pick, {"https://one.example/v.mkv", "https://two.example/v.mkv"}), -1);
}

static void testFetchStreams() {
    std::printf("[test] addon manifests and stream fan-out\n");
    MockHttpClient manifestsHttp;
    manifestsHttp.onGet("https://hdhub.example/eyJcfg/manifest.json",
                        jsonResponse(R"({"id":"community.hdhub","name":"HDHub","types":["movie","series"],"resources":["stream"]})"));
    HttpResponse brokenManifest;
    brokenManifest.code = 0;
    brokenManifest.error = "timeout";
    manifestsHttp.onGet("https://broken.example/manifest.json", brokenManifest);
    auto manifests = loadAddonManifests(
        manifestsHttp, {"https://hdhub.example/eyJcfg/manifest.json", "https://broken.example/manifest.json"});
    CHECK_EQ_INT(manifests.size(), 1);
    if (!manifests.empty()) {
        CHECK_EQ_STR(manifests[0].name, "HDHub");
        CHECK_EQ_STR(manifests[0].baseUrl, "https://hdhub.example/eyJcfg/");
        CHECK(manifests[0].hasResource("stream"));
    }

    MockHttpClient http;
    AddonManifest good;
    good.id = "community.hdhub";
    good.name = "HDHub";
    good.manifestUrl = "https://hdhub.example/eyJcfg/manifest.json";
    good.baseUrl = "https://hdhub.example/eyJcfg/";
    good.types = {"movie", "series"};
    good.resources = {"stream"};

    AddonManifest bad;
    bad.id = "broken";
    bad.name = "Broken";
    bad.manifestUrl = "https://broken.example/manifest.json";
    bad.baseUrl = "https://broken.example/";
    bad.types = {"movie", "series"};
    bad.resources = {"stream"};

    AddonManifest catalogOnly;
    catalogOnly.id = "cat";
    catalogOnly.name = "CatalogOnly";
    catalogOnly.manifestUrl = "https://cat.example/manifest.json";
    catalogOnly.baseUrl = "https://cat.example/";
    catalogOnly.types = {"movie"};
    catalogOnly.resources = {"catalog"};

    http.onGet("https://hdhub.example/eyJcfg/stream/movie/tt0816692.json",
               jsonResponse(R"({"streams":[
                   {"name":"HDHub","title":"Interstellar 2014 720p","url":"https://cdn.hdhub.example/i720.mkv"},
                   {"name":"HDHub","title":"Interstellar 2014 1080p","url":"https://cdn.hdhub.example/i1080.mkv"}
               ]})"));
    HttpResponse broken;
    broken.code = 0;
    broken.error = "connection refused";
    http.onGet("https://broken.example/stream/movie/tt0816692.json", broken);

    bool progressSeen = false;
    int lastTotal = 0;
    auto streams = fetchStreams(http, {good, bad, catalogOnly}, "movie", "tt0816692",
                                [&](int, int total) {
                                    progressSeen = true;
                                    lastTotal = total;
                                });

    CHECK_EQ_INT(streams.size(), 2);
    if (streams.size() == 2) {
        CHECK(streams[0].serverName.find("Interstellar") != std::string::npos);
        CHECK_EQ_STR(streams[0].quality, "720P");
        CHECK_EQ_STR(streams[1].quality, "1080P");
    }
    CHECK_EQ_INT(http.getCount("https://hdhub.example/eyJcfg/stream/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://broken.example/stream/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.totalRequestsMatching("https://cat.example/"), 0);
    CHECK(progressSeen);
    if (progressSeen) CHECK_EQ_INT(lastTotal, 2);

    // Streaming fan-out: onAddon runs once per stream addon as soon as it answers,
    // with that addon's links and the addon count, while progress is not used.
    MockHttpClient streamHttp;
    streamHttp.onGet("https://hdhub.example/eyJcfg/stream/movie/tt0816692.json",
                     jsonResponse(R"({"streams":[
                         {"name":"HDHub","title":"Interstellar 2014 720p","url":"https://cdn.hdhub.example/i720.mkv"},
                         {"name":"HDHub","title":"Interstellar 2014 1080p","url":"https://cdn.hdhub.example/i1080.mkv"}
                     ]})"));
    streamHttp.onGet("https://broken.example/stream/movie/tt0816692.json", broken);
    std::mutex cbMu;
    std::vector<int> cbDone;
    std::vector<int> cbTotal;
    int cbStreams = 0;
    auto streamed = fetchStreams(streamHttp, {good, bad, catalogOnly}, "movie", "tt0816692", nullptr,
                                 [&](const std::vector<StreamSource>& s, int done, int total) {
                                     std::lock_guard<std::mutex> lk(cbMu);
                                     cbDone.push_back(done);
                                     cbTotal.push_back(total);
                                     cbStreams += static_cast<int>(s.size());
                                 });
    CHECK_EQ_INT(streamed.size(), 2);
    CHECK_EQ_INT(cbDone.size(), 2);
    CHECK_EQ_INT(cbStreams, 2);
    bool sawLast = false;
    bool totalOk = true;
    for (size_t i = 0; i < cbDone.size(); ++i) {
        if (cbDone[i] == 2) sawLast = true;
        if (cbTotal[i] != 2) totalOk = false;
    }
    CHECK(sawLast);
    CHECK(totalOk);
    CHECK_EQ_INT(streamHttp.totalRequestsMatching("https://cat.example/"), 0);
}

static void testCheckSourcePage() {
    std::printf("[test] checkSourcePage (10-link page, live results, retry pass)\n");
    auto make = [](const std::string& name, const std::string& url, const std::string& quality) {
        StreamSource s;
        s.serverName = name;
        s.url = url;
        s.sourceName = "Test";
        s.quality = quality;
        return s;
    };
    MockHttpClient http;
    http.onProbe("https://good.example/a.mkv", probeOk());
    HttpResponse notFound;
    notFound.code = 404;
    http.onProbe("https://missing.example/b.mkv", notFound);
    HttpResponse forbidden;
    forbidden.code = 403;
    http.onProbe("https://locked.example/c.mkv", forbidden);
    HttpResponse timeout;
    timeout.code = 0;
    timeout.timedOut = true;
    timeout.error = "Operation timed out";
    http.queueProbe("https://slow.example/d.mkv", timeout);
    http.queueProbe("https://slow.example/d.mkv", probeOk());
    HttpResponse pageBody;
    pageBody.code = 200;
    pageBody.contentType = "text/html";
    pageBody.body = "<html>player</html>";
    http.onProbe("https://web.example/watch", pageBody);

    std::vector<StreamSource> page;
    page.push_back(make("Good 1080p", "https://good.example/a.mkv", "1080P"));
    page.push_back(make("Missing 1080p", "https://missing.example/b.mkv", "1080P"));
    page.push_back(make("Forbidden 1080p", "https://locked.example/c.mkv", "1080P"));
    page.push_back(make("Slow 720p", "https://slow.example/d.mkv", "720P"));
    page.push_back(make("Web page", "https://web.example/watch", ""));
    StreamSource tor;
    tor.serverName = "Torrent 1080p";
    tor.url = "magnet:?xt=urn:btih:abcdef0123456789";
    tor.isTorrent = true;
    tor.seeders = 7;
    page.push_back(tor);
    page.push_back(make("No scheme", "ftp://files.example/e.mkv", ""));

    std::mutex cbMu;
    int calls = 0;
    std::vector<int> seen(page.size(), 0);
    std::vector<int> statusAtCallback(page.size(), -1);
    std::vector<int> retry = checkSourcePage(http, page, [&](int index, const StreamSource& s) {
        std::lock_guard<std::mutex> lk(cbMu);
        if (index >= 0 && index < static_cast<int>(seen.size())) {
            ++seen[static_cast<size_t>(index)];
            statusAtCallback[static_cast<size_t>(index)] = static_cast<int>(s.health.status);
        }
        ++calls;
    });

    CHECK_EQ_INT(calls, static_cast<int>(page.size()));
    for (int i = 0; i < static_cast<int>(page.size()); ++i) {
        CHECK_EQ_INT(seen[static_cast<size_t>(i)], 1);
    }
    CHECK_EQ_INT((int)page[0].health.status, (int)SourceStatus::WORKING);
    CHECK(page[0].health.latencyMs >= 0);
    CHECK_EQ_INT((int)page[1].health.status, (int)SourceStatus::DEAD);
    CHECK_EQ_STR(page[1].health.note, "HTTP 404");
    CHECK_EQ_INT((int)page[2].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(page[2].health.note, "HTTP 403");
    CHECK_EQ_INT((int)page[3].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(page[3].health.note, "Slow");
    CHECK_EQ_INT((int)page[4].health.status, (int)SourceStatus::DEAD);
    CHECK_EQ_STR(page[4].health.note, "Not a video");
    CHECK(page[5].isTorrent);
    CHECK_EQ_INT((int)page[5].health.status, (int)SourceStatus::WORKING);
    CHECK(page[5].health.note.find("7") != std::string::npos);
    CHECK_EQ_INT((int)page[6].health.status, (int)SourceStatus::UNKNOWN);
    // The live callbacks saw each row's answer as soon as it was judged.
    CHECK_EQ_INT(statusAtCallback[0], (int)SourceStatus::WORKING);
    CHECK_EQ_INT(statusAtCallback[1], (int)SourceStatus::DEAD);
    CHECK_EQ_INT(statusAtCallback[5], (int)SourceStatus::WORKING);

    // Only the inconclusive direct link is worth one more probe (403 is a stable answer).
    CHECK_EQ_INT(retry.size(), 1);
    if (retry.size() == 1) CHECK_EQ_INT(retry[0], 3);
    CHECK_EQ_INT(http.probeCount("https://slow.example/d.mkv"), 1);
    CHECK_EQ_INT(http.probeCount("https://good.example/a.mkv"), 1);
    CHECK_EQ_INT(http.probeCount("https://missing.example/b.mkv"), 1);
    CHECK_EQ_INT(http.probeCount("https://locked.example/c.mkv"), 1);
    CHECK_EQ_INT(http.totalRequestsMatching("magnet:"), 0);
    CHECK_EQ_INT(http.totalRequestsMatching("ftp://"), 0);

    // retrySourcePage: the slow link answers now and its callback reports WORKING.
    int retryCalls = 0;
    int retryIndex = -1;
    int retryStatus = -1;
    retrySourcePage(http, page, retry, [&](int index, const StreamSource& s) {
        ++retryCalls;
        retryIndex = index;
        retryStatus = static_cast<int>(s.health.status);
    });
    CHECK_EQ_INT(retryCalls, 1);
    CHECK_EQ_INT(retryIndex, 3);
    CHECK_EQ_INT(retryStatus, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)page[3].health.status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT(http.probeCount("https://slow.example/d.mkv"), 2);
    CHECK_EQ_INT(http.probeCount("https://missing.example/b.mkv"), 1);

    // After the page is sorted: working direct links first, then the torrent, then the rest.
    sortSourcesForAudio(page, AnimeAudio::Subbed);
    CHECK_EQ_INT((int)page[0].health.status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)page[1].health.status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)page[2].health.status, (int)SourceStatus::WORKING);
    CHECK(page[2].isTorrent);
    CHECK_EQ_INT((int)page[3].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_INT((int)page[4].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_INT((int)page[5].health.status, (int)SourceStatus::DEAD);
    CHECK_EQ_INT((int)page[6].health.status, (int)SourceStatus::DEAD);

    // 5xx and network errors are inconclusive: queued for the retry pass; a 503 that
    // answers on the retry turns Working, a failing host stays Unverified "Unreachable".
    MockHttpClient flakyHttp;
    HttpResponse error503;
    error503.code = 503;
    flakyHttp.queueProbe("https://busy.example/a.mkv", error503);
    flakyHttp.queueProbe("https://busy.example/a.mkv", probeOk());
    HttpResponse networkError;
    networkError.code = 0;
    networkError.error = "Could not resolve host";
    flakyHttp.onProbe("https://down.example/b.mkv", networkError);
    std::vector<StreamSource> flakyPage;
    flakyPage.push_back(make("Busy 1080p", "https://busy.example/a.mkv", "1080P"));
    flakyPage.push_back(make("Down 720p", "https://down.example/b.mkv", "720P"));
    std::vector<int> flakyRetry = checkSourcePage(flakyHttp, flakyPage);
    CHECK_EQ_INT((int)flakyPage[0].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(flakyPage[0].health.note, "HTTP 503");
    CHECK_EQ_INT((int)flakyPage[1].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(flakyPage[1].health.note, "Unreachable");
    CHECK_EQ_INT(flakyRetry.size(), 2);
    if (flakyRetry.size() == 2) {
        CHECK_EQ_INT(flakyRetry[0], 0);
        CHECK_EQ_INT(flakyRetry[1], 1);
    }
    retrySourcePage(flakyHttp, flakyPage, flakyRetry);
    CHECK_EQ_INT((int)flakyPage[0].health.status, (int)SourceStatus::WORKING);
    CHECK_EQ_INT((int)flakyPage[1].health.status, (int)SourceStatus::UNKNOWN);
    CHECK_EQ_STR(flakyPage[1].health.note, "Unreachable");
    CHECK_EQ_INT(flakyHttp.probeCount("https://busy.example/a.mkv"), 2);
    CHECK_EQ_INT(flakyHttp.probeCount("https://down.example/b.mkv"), 2);

    // Empty page: no probes, no callbacks; out-of-range indexes are ignored.
    std::vector<StreamSource> empty;
    int emptyCalls = 0;
    CHECK(checkSourcePage(http, empty, [&](int, const StreamSource&) { ++emptyCalls; }).empty());
    CHECK_EQ_INT(emptyCalls, 0);
    retrySourcePage(http, empty, {0, 1});
}

static void testLog() {
    std::printf("[test] log\n");

    // URL redaction: query strings and fragments are removed, the rest of the text stays.
    CHECK_EQ_STR(applog::redactUrls("https://cdn.example/a.mkv?token=SECRET&x=1"),
                 "https://cdn.example/a.mkv?<redacted>");
    CHECK_EQ_STR(applog::redactUrls("probe https://h.example/p?t=1 failed: timeout"),
                 "probe https://h.example/p?<redacted> failed: timeout");
    CHECK_EQ_STR(applog::redactUrls("HTTP://H.EXAMPLE/p#frag"), "HTTP://H.EXAMPLE/p#<redacted>");
    CHECK_EQ_STR(applog::redactUrls("(see https://h.example/p?t=1)"),
                 "(see https://h.example/p?<redacted>)");
    CHECK_EQ_STR(applog::redactUrls("plain text, no urls"), "plain text, no urls");
    CHECK_EQ_STR(applog::redactUrls("https://h.example/plain.mkv"), "https://h.example/plain.mkv");
    CHECK_EQ_STR(applog::redactUrls("magnet:?xt=urn:btih:abc"), "magnet:?xt=urn:btih:abc");
    CHECK_EQ_STR(applog::redactUrls("https://a.example/x?t=1 and https://b.example/y?s=2 tail"),
                 "https://a.example/x?<redacted> and https://b.example/y?<redacted> tail");

    // Host extraction.
    CHECK_EQ_STR(applog::urlHost("https://cdn.example.com:8080/a/b.mkv?x=1"), "cdn.example.com");
    CHECK_EQ_STR(applog::urlHost("http://host/path"), "host");
    CHECK_EQ_STR(applog::urlHost("magnet:?xt=urn:btih:abc"), "");
    CHECK_EQ_STR(applog::urlHost(""), "");

    // Sink: one line per call, level and tag present, secrets redacted, newlines folded.
    std::vector<std::string> lines;
    applog::setSink([&lines](const std::string& line) { lines.push_back(line); });
    CHECK(applog::enabled());
    applog::info("net", "get https://h.example/a.mkv?token=SECRET");
    applog::warn("net", "first line\nsecond line");
    applog::error("play", "boom");
    applog::setSink(nullptr);
    CHECK(!applog::enabled());
    CHECK_EQ_INT(lines.size(), 3);
    if (lines.size() == 3) {
        CHECK(lines[0].find("[INFO] net: get https://h.example/a.mkv?<redacted>") != std::string::npos);
        CHECK(lines[0].find("SECRET") == std::string::npos);
        CHECK(lines[1].find("[WARN] net: first line second line") != std::string::npos);
        CHECK(lines[2].find("[ERROR] play: boom") != std::string::npos);
    }

    // Core call sites emit lines through the same sink, and URLs are redacted there too.
    {
        MockHttpClient http;
        http.onProbe("https://cdn.example/movie.mkv", probeOk());
        StreamSource s;
        s.serverName = "HdHub 720p";
        s.sourceName = "HDHub";
        s.quality = "720P";
        s.url = "https://cdn.example/movie.mkv?token=SECRET";
        std::vector<StreamSource> sources = {s};
        std::vector<std::string> logLines;
        applog::setSink([&logLines](const std::string& line) { logLines.push_back(line); });
        verifySources(http, sources);
        applog::setSink(nullptr);
        bool sawStart = false;
        bool sawSource = false;
        bool leaked = false;
        for (const std::string& line : logLines) {
            if (line.find("checking 1 sources: 1 direct, 0 torrents") != std::string::npos) sawStart = true;
            if (line.find("source: HdHub 720p | HDHub | 720P | Working") != std::string::npos) sawSource = true;
            if (line.find("SECRET") != std::string::npos) leaked = true;
        }
        CHECK(sawStart);
        CHECK(sawSource);
        CHECK(!leaked);
    }

    // File output with rotation: each open moves the old log to vidiio_test.prev.log.
    const std::string path = "build_host/vidiio_test.log";
    const std::string prev = "build_host/vidiio_test.prev.log";
    std::remove(path.c_str());
    std::remove(prev.c_str());
    CHECK(applog::openFile(path));
    applog::info("test", "first run");
    applog::close();
    CHECK(!applog::enabled());
    CHECK(applog::openFile(path));
    applog::info("test", "second run");
    applog::close();

    auto readAll = [](const std::string& p) {
        std::ifstream in(p.c_str(), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string cur = readAll(path);
    const std::string old = readAll(prev);
    CHECK(cur.find("second run") != std::string::npos);
    CHECK(cur.find("first run") == std::string::npos);
    CHECK(old.find("first run") != std::string::npos);
    std::remove(path.c_str());
    std::remove(prev.c_str());
    CHECK(!applog::enabled());

    // A log path that cannot be opened turns logging off instead of failing.
    CHECK(!applog::openFile("build_host/no_such_dir/vidiio_test.log"));
    CHECK(!applog::enabled());
    applog::info("test", "dropped when no log is open");
}

static void testFrameStats() {
    std::printf("[test] frame stats\n");
    FrameStats fs;
    CHECK(!fs.due());
    CHECK_EQ_STR(fs.takeReport("Home"), "");

    // Zero, negative, NaN and infinite samples are ignored.
    fs.addFrame(0.0);
    fs.addFrame(-5.0);
    fs.addFrame(std::numeric_limits<double>::quiet_NaN());
    fs.addFrame(std::numeric_limits<double>::infinity());
    CHECK(!fs.due());
    CHECK_EQ_STR(fs.takeReport("Home"), "");

    // 490 frames of 10 ms, one slow 60 ms frame and 4 more frames of 10 ms = 5000 ms.
    for (int i = 0; i < 490; ++i) fs.addFrame(10.0);
    CHECK(!fs.due());
    fs.addFrame(60.0);
    for (int i = 0; i < 4; ++i) fs.addFrame(10.0);
    CHECK(fs.due());
    CHECK_EQ_STR(fs.takeReport("Home"),
                 "frames: 5.0 s, 495 frames, avg 10.1 ms (99 fps), worst 60.0 ms, 1 slow (over 33 ms), screen Home");
    // The counters restart after a report.
    CHECK(!fs.due());
    CHECK_EQ_STR(fs.takeReport("Home"), "");

    // Without a screen name the line has no screen part.
    for (int i = 0; i < 500; ++i) fs.addFrame(10.0);
    CHECK(fs.due());
    CHECK_EQ_STR(fs.takeReport(""),
                 "frames: 5.0 s, 500 frames, avg 10.0 ms (100 fps), worst 10.0 ms, 0 slow (over 33 ms)");

    // A 33.0 ms frame is not slow; a 33.1 ms frame is (window: 5046.1 ms).
    for (int i = 0; i < 498; ++i) fs.addFrame(10.0);
    fs.addFrame(33.0);
    fs.addFrame(33.1);
    CHECK(fs.due());
    CHECK_EQ_STR(fs.takeReport("Settings"),
                 "frames: 5.0 s, 500 frames, avg 10.1 ms (99 fps), worst 33.1 ms, 1 slow (over 33 ms), screen Settings");

    // A huge sample (console sleep, long stall) counts as 1000 ms.
    FrameStats huge;
    huge.addFrame(60000.0);
    for (int i = 0; i < 500; ++i) huge.addFrame(8.0);
    CHECK(huge.due());
    CHECK_EQ_STR(huge.takeReport("Player"),
                 "frames: 5.0 s, 501 frames, avg 10.0 ms (100 fps), worst 1000.0 ms, 1 slow (over 33 ms), screen Player");
}

static void testMpvHeaders() {
    std::printf("[test] mpv headers\n");
    CHECK_EQ_STR(mpvHeaderFields({}), "");
    CHECK_EQ_STR(mpvHeaderFields({Header{"", "x"}, Header{"Referer", ""}}), "");
    CHECK_EQ_STR(mpvHeaderFields({Header{"Referer", "https://example.org/"}}),
                 "Referer: https://example.org/");

    // Moviezz CastleTV HLS headers: the browser User-Agent and Accept contain commas.
    // mpv splits http-header-fields on commas, so each comma must be escaped.
    const std::string ua =
        "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
        "Chrome/137.0.0.0 Safari/537.36";
    const std::string accept =
        "video/webm,video/ogg,video/*;q=0.9,application/ogg;q=0.7,audio/*;q=0.6,*/*;q=0.5";
    const std::string fields =
        mpvHeaderFields({{"User-Agent", ua}, {"Accept", accept}, {"DNT", "1"}});
    // Read it the way mpv does: split on unescaped commas, then unescape.
    std::vector<std::string> items;
    std::string item;
    for (size_t i = 0; i < fields.size(); ++i) {
        const char c = fields[i];
        if (c == '\\' && i + 1 < fields.size()) {
            item.push_back(fields[++i]);
        } else if (c == ',') {
            items.push_back(item);
            item.clear();
        } else {
            item.push_back(c);
        }
    }
    items.push_back(item);
    CHECK_EQ_INT(static_cast<int>(items.size()), 3);
    if (items.size() == 3) {
        CHECK_EQ_STR(items[0], "User-Agent: " + ua);
        CHECK_EQ_STR(items[1], "Accept: " + accept);
        CHECK_EQ_STR(items[2], "DNT: 1");
    }

    // A backslash is escaped, and CR/LF are dropped.
    CHECK_EQ_STR(mpvHeaderFields({{"X-Test", "a\\b"}}), "X-Test: a\\\\b");
    CHECK_EQ_STR(mpvHeaderFields({{"X-Test", "one\r\ntwo"}}), "X-Test: onetwo");
    CHECK_EQ_STR(mpvHeaderField("X-A", "a,b"), "X-A: a\\,b");
}

static void testNonVideoSource() {
    std::printf("[test] non-video sources\n");
    StreamSource page;
    page.url = "https://hubcloud.mov/drive/zd/example";
    page.health = SourceHealth::dead("Not a video");
    CHECK(isNonVideoSource(page));
    StreamSource playlist = page;
    playlist.health = SourceHealth::dead("Bad playlist");
    CHECK(isNonVideoSource(playlist));
    StreamSource http404 = page;
    http404.health = SourceHealth::dead("HTTP 404");
    CHECK(!isNonVideoSource(http404));
    StreamSource working = page;
    working.health = SourceHealth::working(120, "m3u8");
    CHECK(!isNonVideoSource(working));
    StreamSource unknown = page;
    unknown.health = SourceHealth::unknown("HTTP 403");
    CHECK(!isNonVideoSource(unknown));
    StreamSource torrent = page;
    torrent.isTorrent = true;
    CHECK(!isNonVideoSource(torrent));
}

static void testAnimePrefs() {
    std::printf("[test] anime prefs\n");
    CHECK_EQ_STR(animeAudioLabel(AnimeAudio::Subbed), "Subbed");
    CHECK_EQ_STR(animeAudioLabel(AnimeAudio::Dubbed), "Dubbed");
    CHECK_EQ_STR(animeAudioLabel(AnimeAudio::Both), "Both");
    CHECK_EQ_STR(animeAudioDetail(AnimeAudio::Subbed), "Japanese audio, English subtitles");
    CHECK_EQ_STR(animeAudioDetail(AnimeAudio::Dubbed), "English audio");
    CHECK_EQ_STR(animeAudioDetail(AnimeAudio::Both), "Japanese or English audio");
    CHECK_EQ_STR(animeBestStreamLabel(AnimeBestStream::Off), "Off");
    CHECK_EQ_STR(animeBestStreamLabel(AnimeBestStream::Subbed), "Best subbed");
    CHECK_EQ_STR(animeBestStreamLabel(AnimeBestStream::Dubbed), "Best dubbed");
    CHECK(animeBestStreamAudio(AnimeBestStream::Subbed) == AnimeAudio::Subbed);
    CHECK(animeBestStreamAudio(AnimeBestStream::Dubbed) == AnimeAudio::Dubbed);
    CHECK(animeBestStreamAudio(AnimeBestStream::Off) == AnimeAudio::Subbed);

    // Choices cycle with Right/A (+1) and Left (-1).
    CHECK(nextAnimeAudio(AnimeAudio::Subbed, 1) == AnimeAudio::Dubbed);
    CHECK(nextAnimeAudio(AnimeAudio::Dubbed, 1) == AnimeAudio::Both);
    CHECK(nextAnimeAudio(AnimeAudio::Both, 1) == AnimeAudio::Subbed);
    CHECK(nextAnimeAudio(AnimeAudio::Subbed, -1) == AnimeAudio::Both);
    CHECK(nextAnimeBestStream(AnimeBestStream::Off, 1) == AnimeBestStream::Subbed);
    CHECK(nextAnimeBestStream(AnimeBestStream::Subbed, 1) == AnimeBestStream::Dubbed);
    CHECK(nextAnimeBestStream(AnimeBestStream::Dubbed, 1) == AnimeBestStream::Off);
    CHECK(nextAnimeBestStream(AnimeBestStream::Off, -1) == AnimeBestStream::Dubbed);

    const std::string path = "build_host/anime_settings_test.txt";
    std::remove(path.c_str());
    AnimePrefs def = loadAnimePrefs(path);
    CHECK(def.audio == AnimeAudio::Subbed);
    CHECK(def.bestStream == AnimeBestStream::Off);

    AnimePrefs p;
    p.audio = AnimeAudio::Both;
    p.bestStream = AnimeBestStream::Dubbed;
    CHECK(saveAnimePrefs(path, p));
    AnimePrefs got = loadAnimePrefs(path);
    CHECK(got.audio == AnimeAudio::Both);
    CHECK(got.bestStream == AnimeBestStream::Dubbed);

    p.audio = AnimeAudio::Dubbed;
    p.bestStream = AnimeBestStream::Subbed;
    CHECK(saveAnimePrefs(path, p));
    got = loadAnimePrefs(path);
    CHECK(got.audio == AnimeAudio::Dubbed);
    CHECK(got.bestStream == AnimeBestStream::Subbed);

    p.audio = AnimeAudio::Subbed;
    p.bestStream = AnimeBestStream::Off;
    CHECK(saveAnimePrefs(path, p));
    got = loadAnimePrefs(path);
    CHECK(got.audio == AnimeAudio::Subbed);
    CHECK(got.bestStream == AnimeBestStream::Off);

    // Tolerant parsing: comments, spaces, CRLF, unknown keys, bad values.
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("# anime settings\r\n  audio = DUB \r\nfoo=bar\r\nbest_stream = sub\r\n", f);
            std::fclose(f);
        }
    }
    got = loadAnimePrefs(path);
    CHECK(got.audio == AnimeAudio::Dubbed);
    CHECK(got.bestStream == AnimeBestStream::Subbed);
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("audio=both\nbest_stream=maybe\n", f);
            std::fclose(f);
        }
    }
    got = loadAnimePrefs(path);
    CHECK(got.audio == AnimeAudio::Both);
    CHECK(got.bestStream == AnimeBestStream::Off);
    // Older settings files: auto_best=1 maps to the best stream for the saved audio.
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("audio=dub\nauto_best=1\n", f);
            std::fclose(f);
        }
    }
    got = loadAnimePrefs(path);
    CHECK(got.audio == AnimeAudio::Dubbed);
    CHECK(got.bestStream == AnimeBestStream::Dubbed);
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("audio=sub\nauto_best=1\n", f);
            std::fclose(f);
        }
    }
    got = loadAnimePrefs(path);
    CHECK(got.bestStream == AnimeBestStream::Subbed);
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        CHECK(f != nullptr);
        if (f) {
            std::fputs("audio=sub\nauto_best=1\nbest_stream=off\n", f);
            std::fclose(f);
        }
    }
    got = loadAnimePrefs(path);
    CHECK(got.bestStream == AnimeBestStream::Off);
    // Empty path and missing file keep the defaults.
    CHECK(loadAnimePrefs("").audio == AnimeAudio::Subbed);
    CHECK(!saveAnimePrefs("", p));
    std::remove(path.c_str());
}

static void testReleaseAudio() {
    std::printf("[test] release audio tags\n");
    CHECK(releaseAudioTag("Moviezz \xC2\xB7 MMani \xC2\xB7 SUB \xC2\xB7 MMani R-HD \xC2\xB7 1080p") == ReleaseAudio::Sub);
    CHECK(releaseAudioTag("Moviezz \xC2\xB7 AnimeHeaven \xC2\xB7 SUB \xC2\xB7 AnimeHeaven") == ReleaseAudio::Sub);
    CHECK(releaseAudioTag("Moviezz \xC2\xB7 AnimeSalt \xC2\xB7 Japanese \xC2\xB7 Ravok") == ReleaseAudio::Sub);
    CHECK(releaseAudioTag("Moviezz \xC2\xB7 AnimeSalt \xC2\xB7 English \xC2\xB7 Ravok") == ReleaseAudio::Dub);
    CHECK(releaseAudioTag("Moviezz \xC2\xB7 AnimeSalt \xC2\xB7 Telugu \xC2\xB7 Ravok") == ReleaseAudio::Foreign);
    CHECK(releaseAudioTag("JUJUTSU KAISEN 2020 4KHDHub 1080p \xC2\xB7 WEB-DL \xC2\xB7 H.264 \xC2\xB7 English \xC2\xB7 603.73 MB") ==
          ReleaseAudio::Dub);
    CHECK(releaseAudioTag("Moviezz \xE2\x80\xA2 1080p \xE2\x80\xA2 4KHDHub \xE2\x80\xA2 Pixeldrain") == ReleaseAudio::Unknown);
    CHECK(releaseAudioTag("[Judas] Jujutsu Kaisen (Season 2) [1080p][Dual-Audio][Multi-Subs]") == ReleaseAudio::Dual);
    CHECK(releaseAudioTag("[Salieri] Jujutsu Kaisen - S2 - BD (1080p) [Dual Audio]") == ReleaseAudio::Dual);
    CHECK(releaseAudioTag("4k HDR | MultiDub/Subs MKV") == ReleaseAudio::Dual);
    CHECK(releaseAudioTag("[SubsPlease] Jujutsu Kaisen - 29v2 (1080p)") == ReleaseAudio::Sub);
    CHECK(releaseAudioTag("[Dubs-Empire] Jujutsu Kaisen S02 [Multi-Dub][Multi-Sub]") == ReleaseAudio::Dual);
    CHECK(releaseAudioTag("Jujutsu Kaisen S02E05 1080p [Hindi DDP 2.0 + English DDP 5.1 + Japanese DDP]") ==
          ReleaseAudio::Dual);
    CHECK(releaseAudioTag("Jujutsu.Kaisen.S02E05.720p.WEB-DL.AAC2.0.H.264-4kHdHub.Com") == ReleaseAudio::Unknown);
    CHECK(releaseAudioTag("Anime S01E01 English Dub 1080p") == ReleaseAudio::Dub);
    CHECK(releaseAudioTag("Anime S01E01 (Dubbed)") == ReleaseAudio::Dub);
    CHECK(releaseAudioTag("Anime S01E01 Subbed") == ReleaseAudio::Sub);
    CHECK(releaseAudioTag("The Substitute 1080p") == ReleaseAudio::Unknown);
    CHECK(releaseAudioTag("Dublin Story 720p") == ReleaseAudio::Unknown);
    CHECK(releaseAudioTag("") == ReleaseAudio::Unknown);
    CHECK(releaseAudioTag("Show 1080p French") == ReleaseAudio::Foreign);

    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Sub, AnimeAudio::Subbed), 0);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Dual, AnimeAudio::Subbed), 0);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Unknown, AnimeAudio::Subbed), 1);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Dub, AnimeAudio::Subbed), 2);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Foreign, AnimeAudio::Subbed), 3);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Dub, AnimeAudio::Dubbed), 0);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Sub, AnimeAudio::Dubbed), 2);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Dual, AnimeAudio::Both), 0);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Sub, AnimeAudio::Both), 1);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Dub, AnimeAudio::Both), 1);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Unknown, AnimeAudio::Both), 2);
    CHECK_EQ_INT(releaseAudioRank(ReleaseAudio::Foreign, AnimeAudio::Both), 3);

    CHECK(releaseAudioAllowed(ReleaseAudio::Sub, AnimeAudio::Subbed));
    CHECK(releaseAudioAllowed(ReleaseAudio::Dual, AnimeAudio::Subbed));
    CHECK(releaseAudioAllowed(ReleaseAudio::Unknown, AnimeAudio::Subbed));
    CHECK(!releaseAudioAllowed(ReleaseAudio::Dub, AnimeAudio::Subbed));
    CHECK(!releaseAudioAllowed(ReleaseAudio::Foreign, AnimeAudio::Subbed));
    CHECK(releaseAudioAllowed(ReleaseAudio::Dub, AnimeAudio::Dubbed));
    CHECK(!releaseAudioAllowed(ReleaseAudio::Sub, AnimeAudio::Dubbed));
    CHECK(releaseAudioAllowed(ReleaseAudio::Sub, AnimeAudio::Both));
    CHECK(releaseAudioAllowed(ReleaseAudio::Dub, AnimeAudio::Both));
    CHECK(releaseAudioAllowed(ReleaseAudio::Dual, AnimeAudio::Both));
    CHECK(releaseAudioAllowed(ReleaseAudio::Unknown, AnimeAudio::Both));
    CHECK(!releaseAudioAllowed(ReleaseAudio::Foreign, AnimeAudio::Both));
}

static void testAudioMatch() {
    std::printf("[test] audio track match\n");
    CHECK(audioTagIsEnglish("eng"));
    CHECK(audioTagIsEnglish("en-US"));
    CHECK(audioTagIsEnglish(" EN "));
    CHECK(!audioTagIsEnglish("jpn"));
    CHECK(audioTagIsJapanese("jpn"));
    CHECK(audioTagIsJapanese("ja"));
    CHECK(!audioTagIsJapanese("eng"));
    CHECK(audioTagIsUnknown(""));
    CHECK(audioTagIsUnknown("und"));
    CHECK(audioTagIsUnknown("und-x"));
    CHECK(!audioTagIsUnknown("eng"));

    CHECK(audioMatchesPreference({}, AnimeAudio::Subbed));
    CHECK(audioMatchesPreference({}, AnimeAudio::Dubbed));
    CHECK(audioMatchesPreference({"jpn"}, AnimeAudio::Subbed));
    CHECK(!audioMatchesPreference({"eng"}, AnimeAudio::Subbed));
    CHECK(audioMatchesPreference({"jpn", "eng"}, AnimeAudio::Subbed));
    CHECK(audioMatchesPreference({"jpn", "eng"}, AnimeAudio::Dubbed));
    CHECK(audioMatchesPreference({"eng"}, AnimeAudio::Dubbed));
    CHECK(!audioMatchesPreference({"jpn"}, AnimeAudio::Dubbed));
    CHECK(audioMatchesPreference({"und"}, AnimeAudio::Subbed));
    CHECK(audioMatchesPreference({"und"}, AnimeAudio::Dubbed));
    CHECK(audioMatchesPreference({"eng", "und"}, AnimeAudio::Subbed));
    CHECK(!audioMatchesPreference({"eng", "fre"}, AnimeAudio::Subbed));
    CHECK(!audioMatchesPreference({"jpn", "jpn"}, AnimeAudio::Dubbed));
    CHECK(!audioMatchesPreference({"spa", "eng"}, AnimeAudio::Subbed));
    CHECK(audioMatchesPreference({"jpn"}, AnimeAudio::Both));
    CHECK(audioMatchesPreference({"eng"}, AnimeAudio::Both));
    CHECK(audioMatchesPreference({"jpn", "eng"}, AnimeAudio::Both));
    CHECK(audioMatchesPreference({"und"}, AnimeAudio::Both));
    CHECK(audioMatchesPreference({"spa", "eng"}, AnimeAudio::Both));
    CHECK(!audioMatchesPreference({"spa", "fre"}, AnimeAudio::Both));
}

static void testSortSourcesForAudio() {
    std::printf("[test] audio source sorting\n");
    auto make = [](const std::string& name, const std::string& url, const std::string& quality,
                   SourceStatus st, long latency) {
        StreamSource s;
        s.serverName = name;
        s.url = url;
        s.quality = quality;
        s.health.status = st;
        s.health.latencyMs = latency;
        return s;
    };
    std::vector<StreamSource> v;
    v.push_back(make("Untagged 1080p", "https://a.example/u.mkv", "1080P", SourceStatus::WORKING, 100));
    v.push_back(make("Show Dub 1080p", "https://b.example/d.mkv", "1080P", SourceStatus::WORKING, 100));
    v.push_back(make("Show Sub 720p", "https://c.example/s.mkv", "720P", SourceStatus::WORKING, 300));
    v.push_back(make("Show Dual Audio 1080p", "https://d.example/x.mkv", "1080P", SourceStatus::WORKING, 200));
    v.push_back(make("Show French 1080p", "https://e.example/f.mkv", "1080P", SourceStatus::WORKING, 50));
    v.push_back(make("Show Sub 1080p", "https://f.example/s.mkv", "1080P", SourceStatus::WORKING, 400));
    v.push_back(make("Dead Sub 1080p", "https://g.example/s.mkv", "1080P", SourceStatus::DEAD, -1));
    v.push_back(make("Show Sub Torrent 1080p", "magnet:?xt=urn:btih:aaa", "1080P", SourceStatus::WORKING, -1));
    v.back().isTorrent = true;
    sortSourcesForAudio(v, AnimeAudio::Subbed);
    CHECK_EQ_STR(v[0].serverName, "Show Dual Audio 1080p");
    CHECK_EQ_STR(v[1].serverName, "Show Sub 1080p");
    CHECK_EQ_STR(v[2].serverName, "Show Sub 720p");
    CHECK_EQ_STR(v[3].serverName, "Untagged 1080p");
    CHECK_EQ_STR(v[4].serverName, "Show Dub 1080p");
    CHECK_EQ_STR(v[5].serverName, "Show French 1080p");
    CHECK_EQ_STR(v[6].serverName, "Show Sub Torrent 1080p");
    CHECK_EQ_STR(v[7].serverName, "Dead Sub 1080p");

    std::vector<StreamSource> v2;
    v2.push_back(make("Show Sub 1080p", "https://a.example/s.mkv", "1080P", SourceStatus::WORKING, 100));
    v2.push_back(make("Untagged 1080p", "https://b.example/u.mkv", "1080P", SourceStatus::WORKING, 100));
    v2.push_back(make("Show Dub 720p", "https://c.example/d.mkv", "720P", SourceStatus::WORKING, 100));
    v2.push_back(make("Show Dual Audio 1080p", "https://d.example/x.mkv", "1080P", SourceStatus::WORKING, 300));
    sortSourcesForAudio(v2, AnimeAudio::Dubbed);
    CHECK_EQ_STR(v2[0].serverName, "Show Dual Audio 1080p");
    CHECK_EQ_STR(v2[1].serverName, "Show Dub 720p");
    CHECK_EQ_STR(v2[2].serverName, "Untagged 1080p");
    CHECK_EQ_STR(v2[3].serverName, "Show Sub 1080p");

    // Both: dual audio first, then subbed and dubbed releases, then untagged, other last.
    std::vector<StreamSource> v3;
    v3.push_back(make("Untagged 1080p", "https://a.example/u.mkv", "1080P", SourceStatus::WORKING, 50));
    v3.push_back(make("Show Sub 720p", "https://b.example/s.mkv", "720P", SourceStatus::WORKING, 100));
    v3.push_back(make("Show Dub 1080p", "https://c.example/d.mkv", "1080P", SourceStatus::WORKING, 100));
    v3.push_back(make("Show Sub 1080p", "https://d.example/s.mkv", "1080P", SourceStatus::WORKING, 200));
    v3.push_back(make("Show Dual Audio 720p", "https://e.example/x.mkv", "720P", SourceStatus::WORKING, 100));
    v3.push_back(make("Show French 1080p", "https://f.example/f.mkv", "1080P", SourceStatus::WORKING, 10));
    sortSourcesForAudio(v3, AnimeAudio::Both);
    CHECK_EQ_STR(v3[0].serverName, "Show Dual Audio 720p");
    CHECK_EQ_STR(v3[1].serverName, "Show Dub 1080p");
    CHECK_EQ_STR(v3[2].serverName, "Show Sub 1080p");
    CHECK_EQ_STR(v3[3].serverName, "Show Sub 720p");
    CHECK_EQ_STR(v3[4].serverName, "Untagged 1080p");
    CHECK_EQ_STR(v3[5].serverName, "Show French 1080p");
}

static void testPickBestStream() {
    std::printf("[test] pick best stream\n");
    auto make = [](const std::string& name, const std::string& url, const std::string& quality,
                   SourceStatus st) {
        StreamSource s;
        s.serverName = name;
        s.url = url;
        s.quality = quality;
        s.health.status = st;
        return s;
    };
    std::vector<StreamSource> v;
    v.push_back(make("Show Sub 720p", "https://a.example/s720.mkv", "720P", SourceStatus::WORKING));
    v.push_back(make("Show Dub 1080p", "https://b.example/d1080.mkv", "1080P", SourceStatus::WORKING));
    v.push_back(make("Untagged 1080p", "https://c.example/u1080.mkv", "1080P", SourceStatus::WORKING));
    StreamSource page = make("HubCloud", "https://hubcloud.mov/drive/zd/x", "", SourceStatus::DEAD);
    page.health = SourceHealth::dead("Not a video");
    v.push_back(page);
    v.push_back(make("Unverified 1080p", "https://d.example/u.mkv", "1080P", SourceStatus::UNKNOWN));
    StreamSource tor = make("Show Sub Torrent", "magnet:?xt=urn:btih:abc", "1080P", SourceStatus::WORKING);
    tor.isTorrent = true;
    v.push_back(tor);
    sortSourcesForAudio(v, AnimeAudio::Subbed);

    std::vector<std::string> tried;
    int i = pickBestStreamIndex(v, AnimeAudio::Subbed, tried);
    CHECK(i >= 0);
    if (i >= 0) CHECK_EQ_STR(v[static_cast<size_t>(i)].url, "https://a.example/s720.mkv");
    if (i >= 0) tried.push_back(v[static_cast<size_t>(i)].url);
    i = pickBestStreamIndex(v, AnimeAudio::Subbed, tried);
    CHECK(i >= 0);
    if (i >= 0) CHECK_EQ_STR(v[static_cast<size_t>(i)].url, "https://c.example/u1080.mkv");
    if (i >= 0) tried.push_back(v[static_cast<size_t>(i)].url);
    // After the working direct links the working torrent is next.
    i = pickBestStreamIndex(v, AnimeAudio::Subbed, tried);
    CHECK(i >= 0);
    if (i >= 0) CHECK_EQ_STR(v[static_cast<size_t>(i)].url, "magnet:?xt=urn:btih:abc");
    if (i >= 0) tried.push_back(v[static_cast<size_t>(i)].url);
    // The Dub link, the unverified link and the page are not auto-played.
    CHECK_EQ_INT(pickBestStreamIndex(v, AnimeAudio::Subbed, tried), -1);

    std::vector<std::string> none;
    int j = pickBestStreamIndex(v, AnimeAudio::Dubbed, none);
    CHECK(j >= 0);
    if (j >= 0) CHECK_EQ_STR(v[static_cast<size_t>(j)].serverName, "Show Dub 1080p");
    CHECK_EQ_INT(pickBestStreamIndex({}, AnimeAudio::Subbed, none), -1);

    // Both: any audio works, dual audio first; untagged is accepted, other languages are not.
    std::vector<StreamSource> both;
    both.push_back(make("Show Sub 720p", "https://a.example/s720.mkv", "720P", SourceStatus::WORKING));
    both.push_back(make("Show Dub 1080p", "https://b.example/d1080.mkv", "1080P", SourceStatus::WORKING));
    both.push_back(make("Untagged 1080p", "https://c.example/u1080.mkv", "1080P", SourceStatus::WORKING));
    both.push_back(make("Show Dual Audio 720p", "https://e.example/x720.mkv", "720P", SourceStatus::WORKING));
    both.push_back(make("Show French 1080p", "https://f.example/f1080.mkv", "1080P", SourceStatus::WORKING));
    both.push_back(make("Unverified 1080p", "https://d.example/u.mkv", "1080P", SourceStatus::UNKNOWN));
    sortSourcesForAudio(both, AnimeAudio::Both);
    std::vector<std::string> bothTried;
    int k = pickBestStreamIndex(both, AnimeAudio::Both, bothTried);
    CHECK(k >= 0);
    if (k >= 0) {
        CHECK_EQ_STR(both[static_cast<size_t>(k)].serverName, "Show Dual Audio 720p");
        bothTried.push_back(both[static_cast<size_t>(k)].url);
    }
    k = pickBestStreamIndex(both, AnimeAudio::Both, bothTried);
    CHECK(k >= 0);
    if (k >= 0) {
        CHECK_EQ_STR(both[static_cast<size_t>(k)].serverName, "Show Dub 1080p");
        bothTried.push_back(both[static_cast<size_t>(k)].url);
    }
    k = pickBestStreamIndex(both, AnimeAudio::Both, bothTried);
    CHECK(k >= 0);
    if (k >= 0) {
        CHECK_EQ_STR(both[static_cast<size_t>(k)].serverName, "Show Sub 720p");
        bothTried.push_back(both[static_cast<size_t>(k)].url);
    }
    k = pickBestStreamIndex(both, AnimeAudio::Both, bothTried);
    CHECK(k >= 0);
    if (k >= 0) {
        CHECK_EQ_STR(both[static_cast<size_t>(k)].serverName, "Untagged 1080p");
        bothTried.push_back(both[static_cast<size_t>(k)].url);
    }
    // The unverified link and the French release are not auto-played.
    CHECK_EQ_INT(pickBestStreamIndex(both, AnimeAudio::Both, bothTried), -1);

    // Torrents next to direct links: a working direct link stays first, then torrents.
    // Unknown-seeder (UNKNOWN "Torrent") torrents count; 0-seeder / dead torrents never do.
    auto makeTorrent = [](const std::string& name, const std::string& url, int seeders,
                          SourceStatus st, const std::string& note) {
        StreamSource s;
        s.serverName = name;
        s.url = url;
        s.isTorrent = true;
        s.seeders = seeders;
        s.health.status = st;
        s.health.note = note;
        return s;
    };
    std::vector<std::string> none2;
    std::vector<StreamSource> mixed;
    mixed.push_back(makeTorrent("Show Sub Torrent 1080p", "magnet:?xt=urn:btih:mix", -1,
                                SourceStatus::WORKING, "5 seeders"));
    mixed.push_back(make("Untagged direct 720p", "https://m.example/u720.mkv", "720P",
                         SourceStatus::WORKING));
    sortSourcesForAudio(mixed, AnimeAudio::Subbed);
    int m = pickBestStreamIndex(mixed, AnimeAudio::Subbed, none2);
    CHECK(m >= 0);
    if (m >= 0) CHECK_EQ_STR(mixed[static_cast<size_t>(m)].url, "https://m.example/u720.mkv");
    std::vector<std::string> mixedTried;
    mixedTried.push_back("https://m.example/u720.mkv");
    m = pickBestStreamIndex(mixed, AnimeAudio::Subbed, mixedTried);
    CHECK(m >= 0);
    if (m >= 0) CHECK_EQ_STR(mixed[static_cast<size_t>(m)].url, "magnet:?xt=urn:btih:mix");

    // One Pace: only torrents, no audio tag and no seeder count (One Pace sends none).
    // Best subbed and Best dubbed (Both for One Pace) both pick the torrent.
    StreamSource onePace = makeTorrent("P2P 1080p · Romance Dawn 01", "magnet:?xt=urn:btih:onepace",
                                       -1, SourceStatus::UNKNOWN, "Torrent");
    CHECK(releaseAudioTag(onePace.serverName) == ReleaseAudio::Unknown);
    std::vector<StreamSource> paceOnly;
    paceOnly.push_back(onePace);
    CHECK_EQ_INT(pickBestStreamIndex(paceOnly, AnimeAudio::Subbed, none2), 0);
    CHECK_EQ_INT(pickBestStreamIndex(paceOnly, AnimeAudio::Dubbed, none2), 0);
    CHECK_EQ_INT(pickBestStreamIndex(paceOnly, AnimeAudio::Both, none2), 0);
    std::vector<std::string> paceTried;
    paceTried.push_back(onePace.url);
    CHECK_EQ_INT(pickBestStreamIndex(paceOnly, AnimeAudio::Both, paceTried), -1);

    // Torrent audio tags still apply: a Dub torrent is skipped for Subbed; dead or
    // 0-seeder torrents are never picked, even when their status says WORKING.
    std::vector<StreamSource> paceMix;
    paceMix.push_back(onePace);
    paceMix.push_back(makeTorrent("One Pace Dub 1080p", "magnet:?xt=urn:btih:dub", -1,
                                  SourceStatus::UNKNOWN, "Torrent"));
    paceMix.push_back(makeTorrent("Dead torrent 1080p", "magnet:?xt=urn:btih:dead", 0,
                                  SourceStatus::DEAD, "No seeders"));
    paceMix.push_back(makeTorrent("Zero seeder 1080p", "magnet:?xt=urn:btih:zero", 0,
                                  SourceStatus::WORKING, "0 seeders"));
    sortSourcesForAudio(paceMix, AnimeAudio::Subbed);
    int p = pickBestStreamIndex(paceMix, AnimeAudio::Subbed, none2);
    CHECK(p >= 0);
    if (p >= 0) CHECK_EQ_STR(paceMix[static_cast<size_t>(p)].url, "magnet:?xt=urn:btih:onepace");
    paceTried.clear();
    if (p >= 0) paceTried.push_back(paceMix[static_cast<size_t>(p)].url);
    CHECK_EQ_INT(pickBestStreamIndex(paceMix, AnimeAudio::Subbed, paceTried), -1);
    int pd = pickBestStreamIndex(paceMix, AnimeAudio::Dubbed, none2);
    CHECK(pd >= 0);
    if (pd >= 0) CHECK_EQ_STR(paceMix[static_cast<size_t>(pd)].url, "magnet:?xt=urn:btih:dub");

    // verifySourcesForAudio() sorts the verified list for the audio choice.
    MockHttpClient http;
    http.onProbe("https://a.example/s.mkv", probeOk());
    http.onProbe("https://b.example/d.mkv", probeOk());
    http.onProbe("https://c.example/u.mkv", probeOk());
    std::vector<StreamSource> vr;
    StreamSource s1;
    s1.serverName = "Show Sub 1080p";
    s1.url = "https://a.example/s.mkv";
    s1.quality = "1080P";
    vr.push_back(s1);
    StreamSource s2;
    s2.serverName = "Untagged 1080p";
    s2.url = "https://c.example/u.mkv";
    s2.quality = "1080P";
    vr.push_back(s2);
    StreamSource s3;
    s3.serverName = "Show Dub 1080p";
    s3.url = "https://b.example/d.mkv";
    s3.quality = "1080P";
    vr.push_back(s3);
    verifySourcesForAudio(http, vr, AnimeAudio::Dubbed);
    CHECK_EQ_INT(vr.size(), 3);
    if (vr.size() == 3) {
        CHECK_EQ_STR(vr[0].serverName, "Show Dub 1080p");
        CHECK_EQ_STR(vr[1].serverName, "Untagged 1080p");
        CHECK_EQ_STR(vr[2].serverName, "Show Sub 1080p");
    }

    // One Pace torrents stay UNKNOWN ("Torrent") after verification and are still picked
    // for Best subbed, Best dubbed and Both (the audio used by One Pace Best dubbed).
    std::vector<StreamSource> paceVerified;
    paceVerified.push_back(onePace);
    verifySourcesForAudio(http, paceVerified, AnimeAudio::Subbed);
    CHECK_EQ_INT(paceVerified.size(), 1);
    if (paceVerified.size() == 1) {
        CHECK_EQ_INT((int)paceVerified[0].health.status, (int)SourceStatus::UNKNOWN);
        CHECK_EQ_STR(paceVerified[0].health.note, "Torrent");
    }
    CHECK_EQ_INT(pickBestStreamIndex(paceVerified, AnimeAudio::Subbed, none2), 0);
    CHECK_EQ_INT(pickBestStreamIndex(paceVerified, AnimeAudio::Dubbed, none2), 0);
    CHECK_EQ_INT(pickBestStreamIndex(paceVerified, AnimeAudio::Both, none2), 0);
}

static void testSourcePages() {
    std::printf("[test] source pages\n");
    CHECK_EQ_INT(kAnimeSourcesPageSize, 10);
    CHECK_EQ_INT(sourcePageCount(0), 1);
    CHECK_EQ_INT(sourcePageCount(1), 1);
    CHECK_EQ_INT(sourcePageCount(10), 1);
    CHECK_EQ_INT(sourcePageCount(11), 2);
    CHECK_EQ_INT(sourcePageCount(25), 3);
    CHECK_EQ_INT(sourcePageFirst(0, 25), 0);
    CHECK_EQ_INT(sourcePageFirst(1, 25), 10);
    CHECK_EQ_INT(sourcePageFirst(2, 25), 20);
    CHECK_EQ_INT(sourcePageFirst(9, 25), 20);
    CHECK_EQ_INT(sourcePageFirst(0, 0), 0);

    int sel = 0, page = 0;
    goToSourcePage(sel, page, 25, 1);
    CHECK_EQ_INT(page, 1);
    CHECK_EQ_INT(sel, 10);
    goToSourcePage(sel, page, 25, 5);
    CHECK_EQ_INT(page, 2);
    CHECK_EQ_INT(sel, 20);
    goToSourcePage(sel, page, 25, -3);
    CHECK_EQ_INT(page, 0);
    CHECK_EQ_INT(sel, 0);

    for (int i = 0; i < 9; ++i) moveSourceSelection(sel, page, 25, 1);
    CHECK_EQ_INT(sel, 9);
    CHECK_EQ_INT(page, 0);
    moveSourceSelection(sel, page, 25, 1);
    CHECK_EQ_INT(sel, 10);
    CHECK_EQ_INT(page, 1);
    moveSourceSelection(sel, page, 25, -1);
    CHECK_EQ_INT(sel, 9);
    CHECK_EQ_INT(page, 0);
    moveSourceSelection(sel, page, 25, 100);
    CHECK_EQ_INT(sel, 24);
    CHECK_EQ_INT(page, 2);
    moveSourceSelection(sel, page, 25, -100);
    CHECK_EQ_INT(sel, 0);
    CHECK_EQ_INT(page, 0);
    sel = 5;
    page = 2;
    moveSourceSelection(sel, page, 0, 1);
    CHECK_EQ_INT(sel, 0);
    CHECK_EQ_INT(page, 0);
}

static void testNami() {
    std::printf("[test] nami catalogs\n");

    // The manifest URL is the bundled add-on URL the app is built with.
    CHECK_EQ_STR(namiManifestUrl(),
                 "https://nami-catalogs.onrender.com/"
                 "eyJ2IjoyLCJsIjoiZW5nbGlzaCIsIm4iOjAsInAiOiJraXRzdSIsImMiOlsia2l0c3UtdHJlbmRpbmciLCJraXRzdS1wb3B1bGFyIiwia2l0c3UtdG9wIiwia2l0c3Utc2Vhc29uIiwia2l0c3UtdXBjb21pbmciLCJraXRzdS1tb3ZpZXMiLCJhbmltZS1wb3B1bGFyIiwiYW5pbWUtc2Vhc29uIiwiYW5pbWUtdHJlbmRpbmciLCJhbmltZS10b3AiLCJhbmltZS1tb3ZpZXMiXX0/"
                 "manifest.json");
    CHECK_EQ_STR(namiBaseUrl() + "manifest.json", namiManifestUrl());

    AddonManifest m = namiAddonManifest();
    CHECK_EQ_STR(m.id, "community.nami.catalogs");
    CHECK_EQ_STR(m.name, "Nami Catalogs");
    CHECK_EQ_STR(m.version, "1.8.0");
    CHECK_EQ_STR(m.baseUrl, namiBaseUrl());
    CHECK(m.hasResource("catalog"));
    CHECK(m.hasResource("meta"));
    CHECK(!m.hasResource("stream"));  // no streams: playback goes through the stream add-ons
    CHECK(m.hasType("series"));
    CHECK(m.hasType("movie"));
    CHECK(m.hasType("anime"));
    CHECK(isNamiAddonId(m.id));
    CHECK(isNamiAddonId("community.nami.catalogs"));
    CHECK(!isNamiAddonId("community.anilist"));
    CHECK(!isNamiAddonId(""));

    const std::vector<NamiCatalog>& cats = namiCatalogs();
    CHECK_EQ_INT(cats.size(), 11);
    if (cats.size() == 11) {
        CHECK_EQ_STR(cats[0].label, "Kitsu Trending");
        CHECK_EQ_STR(cats[0].type, "series");
        CHECK_EQ_STR(cats[0].id, "kitsu-trending");
        CHECK_EQ_STR(cats[5].label, "Kitsu Movies");
        CHECK_EQ_STR(cats[5].type, "movie");
        CHECK_EQ_STR(cats[5].id, "kitsu-movies");
        CHECK_EQ_STR(cats[6].label, "Nami Popular");
        CHECK_EQ_STR(cats[6].type, "anime");
        CHECK_EQ_STR(cats[6].id, "anime-popular");
        CHECK_EQ_STR(cats[10].label, "Nami Movies");
        CHECK_EQ_STR(cats[10].type, "anime");
        CHECK_EQ_STR(cats[10].id, "anime-movies");
        for (size_t i = 0; i < cats.size(); ++i) {
            CHECK(!cats[i].label.empty());
            CHECK(!cats[i].type.empty());
            CHECK(!cats[i].id.empty());
            for (size_t j = i + 1; j < cats.size(); ++j) CHECK(cats[i].label != cats[j].label);
        }
    }

    // Catalogue parse: series and film entries, bad entries dropped.
    const std::string catJson = R"JSON({"metas":[
      {"id":"kitsu:7442","type":"series","name":"Attack on Titan","poster":"https://x/p.jpg","background":"https://x/b.jpg","description":"<p>Titans &amp; walls.</p>\n\nHumans fight.","releaseInfo":"2013","imdbRating":"8.4","genres":["Action","Drama"]},
      {"id":"kitsu:11614","type":"movie","name":"Your Name.","poster":"https://x/y.jpg","description":"Comet.","releaseInfo":"2016","imdbRating":8.3},
      {"id":"","type":"series","name":"No id"},
      {"id":"kitsu:9","type":"series","name":""},
      "not an object"
    ]})JSON";
    std::vector<NamiItem> items = parseNamiCatalog(catJson);
    CHECK_EQ_INT(items.size(), 2);
    if (items.size() == 2) {
        CHECK_EQ_STR(items[0].id, "kitsu:7442");
        CHECK(!items[0].isMovie);
        CHECK_EQ_STR(items[0].name, "Attack on Titan");
        CHECK_EQ_STR(items[0].poster, "https://x/p.jpg");
        CHECK_EQ_STR(items[0].background, "https://x/b.jpg");
        CHECK_EQ_STR(items[0].description, "Titans &amp; walls. Humans fight.");
        CHECK_EQ_INT(items[0].year, 2013);
        CHECK(items[0].rating > 8.39 && items[0].rating < 8.41);
        CHECK_EQ_STR(items[0].genres, "Action, Drama");
        CHECK(items[1].isMovie);
        CHECK_EQ_STR(items[1].name, "Your Name.");
        CHECK_EQ_INT(items[1].year, 2016);
        CHECK(items[1].rating > 8.29 && items[1].rating < 8.31);
    }
    CHECK(parseNamiCatalog("not json").empty());
    CHECK(parseNamiCatalog("{}").empty());
    CHECK(parseNamiCatalog("{\"metas\":{}}").empty());

    // Link URL parsers.
    CHECK_EQ_INT(namiAnilistIdFromUrl("https://anilist.co/anime/16498"), 16498);
    CHECK_EQ_INT(namiAnilistIdFromUrl("https://anilist.co/anime/16498/"), 16498);
    CHECK_EQ_INT(namiAnilistIdFromUrl("https://anilist.co/anime/21459?x=1"), 21459);
    CHECK_EQ_INT(namiAnilistIdFromUrl("https://kitsu.app/anime/attack-on-titan"), 0);
    CHECK_EQ_INT(namiAnilistIdFromUrl(""), 0);
    CHECK_EQ_INT(namiAnilistIdFromUrl("https://anilist.co/anime/"), 0);
    CHECK_EQ_INT(namiMalIdFromUrl("https://myanimelist.net/anime/16498"), 16498);
    CHECK_EQ_INT(namiMalIdFromUrl("https://myanimelist.net/anime/32281/"), 32281);
    CHECK_EQ_INT(namiMalIdFromUrl("https://anilist.co/anime/16498"), 0);
    CHECK_EQ_STR(namiImdbIdFromUrl("https://www.imdb.com/title/tt2560140/"), "tt2560140");
    CHECK_EQ_STR(namiImdbIdFromUrl("http://imdb.com/title/tt5311514"), "tt5311514");
    CHECK_EQ_STR(namiImdbIdFromUrl("https://www.imdb.com/title/tt2560140/?ref_=x"), "tt2560140");
    CHECK_EQ_STR(namiImdbIdFromUrl("https://www.imdb.com/title/"), "");
    CHECK_EQ_STR(namiImdbIdFromUrl("https://www.imdb.com/name/nm0001/"), "");
    CHECK_EQ_STR(namiImdbIdFromUrl("https://www.imdb.com/title/tt12/"), "");  // too short for a title id

    // Meta parse: links resolve the AniList, MAL and IMDb ids; videos give the episodes.
    const std::string metaJson = R"JSON({"meta":{
      "id":"kitsu:7442","type":"series","name":"Attack on Titan","poster":"https://k/p.jpg","background":"https://k/b.jpg",
      "description":"Humans fight titans.","releaseInfo":"2013","imdbRating":"8.4",
      "links":[{"name":"Kitsu","category":"Source","url":"https://kitsu.app/anime/attack-on-titan"},
               {"name":"AniList","category":"Source","url":"https://anilist.co/anime/16498"},
               {"name":"MyAnimeList","category":"Source","url":"https://myanimelist.net/anime/16498"},
               {"name":"IMDb","category":"Source","url":"https://www.imdb.com/title/tt2560140/"}],
      "videos":[{"id":"kitsu:7442:1","title":"To You, in 2000 Years","season":1,"episode":1},
                {"id":"kitsu:7442:2","title":"That Day","season":1,"episode":2},
                {"id":"","title":"No id","season":1,"episode":3}]
    }})JSON";
    NamiMeta meta;
    CHECK(parseNamiMeta(metaJson, meta));
    CHECK(meta.valid);
    CHECK_EQ_STR(meta.id, "kitsu:7442");
    CHECK(!meta.isMovie);
    CHECK_EQ_STR(meta.name, "Attack on Titan");
    CHECK_EQ_STR(meta.poster, "https://k/p.jpg");
    CHECK_EQ_STR(meta.description, "Humans fight titans.");
    CHECK_EQ_INT(meta.year, 2013);
    CHECK(meta.rating > 8.39 && meta.rating < 8.41);
    CHECK_EQ_INT(meta.anilistId, 16498);
    CHECK_EQ_INT(meta.malId, 16498);
    CHECK_EQ_STR(meta.imdbId, "tt2560140");
    CHECK_EQ_INT(meta.links.size(), 4);
    CHECK_EQ_INT(meta.videos.size(), 2);
    if (meta.videos.size() == 2) {
        CHECK_EQ_STR(meta.videos[0].id, "kitsu:7442:1");
        CHECK_EQ_STR(meta.videos[0].title, "To You, in 2000 Years");
        CHECK_EQ_INT(meta.videos[0].season, 1);
        CHECK_EQ_INT(meta.videos[0].episode, 1);
        CHECK_EQ_INT(meta.videos[1].episode, 2);
    }

    // Film meta (no videos); releaseInfo range; missing links leave ids empty.
    NamiMeta film;
    CHECK(parseNamiMeta(
        R"({"meta":{"id":"kitsu:11614","type":"movie","name":"Your Name.","releaseInfo":"2016","links":[{"name":"IMDb","url":"https://www.imdb.com/title/tt5311514/"}]}})",
        film));
    CHECK(film.valid);
    CHECK(film.isMovie);
    CHECK(film.videos.empty());
    CHECK_EQ_INT(film.anilistId, 0);
    CHECK_EQ_STR(film.imdbId, "tt5311514");
    NamiMeta range;
    CHECK(parseNamiMeta(
        R"({"meta":{"id":"kitsu:42765","type":"series","name":"JUJUTSU KAISEN","releaseInfo":"2020-2021"}})",
        range));
    CHECK_EQ_INT(range.year, 2020);
    CHECK_EQ_INT(range.anilistId, 0);
    CHECK_EQ_STR(range.imdbId, "");
    NamiMeta bad;
    bad.valid = true;
    CHECK(!parseNamiMeta("not json", bad));
    CHECK(!bad.valid);
    CHECK(!parseNamiMeta("{\"meta\":{}}", bad));
    CHECK(!parseNamiMeta("{\"metas\":[]}", bad));

    // fetchNamiCatalog / fetchNamiMeta: exact request URLs, movie and series meta paths.
    MockHttpClient http;
    const std::string catUrl = namiBaseUrl() + "catalog/series/kitsu-trending.json";
    http.onGet(catUrl, jsonResponse(catJson));
    std::vector<NamiItem> fetched = fetchNamiCatalog(http, cats[0]);
    CHECK_EQ_INT(fetched.size(), 2);
    CHECK_EQ_INT(http.getCount(catUrl), 1);

    const std::string metaUrl = namiBaseUrl() + "meta/series/kitsu:7442.json";
    http.onGet(metaUrl, jsonResponse(metaJson));
    NamiMeta fetchedMeta = fetchNamiMeta(http, "kitsu:7442", false);
    CHECK(fetchedMeta.valid);
    CHECK_EQ_STR(fetchedMeta.imdbId, "tt2560140");
    CHECK_EQ_INT(http.getCount(metaUrl), 1);
    const std::string movieMetaUrl = namiBaseUrl() + "meta/movie/kitsu:11614.json";
    http.onGet(movieMetaUrl, jsonResponse(R"({"meta":{"id":"kitsu:11614","type":"movie","name":"Your Name."}})"));
    NamiMeta movieMeta = fetchNamiMeta(http, "kitsu:11614", true);
    CHECK(movieMeta.valid);
    CHECK(movieMeta.isMovie);
    CHECK_EQ_INT(http.getCount(movieMetaUrl), 1);

    // Failed request (no route) is empty / invalid and never throws.
    const NamiCatalog missing{"Missing", "series", "nope"};
    CHECK(fetchNamiCatalog(http, missing).empty());
    CHECK(!fetchNamiMeta(http, "kitsu:404", false).valid);
}

int main() {
    testManifest();
    testBuiltinUrls();
    testAddonList();
    testStreamsResponse();
    testMpvHeaders();
    testNonVideoSource();
    testAnimePrefs();
    testReleaseAudio();
    testAudioMatch();
    testSortSourcesForAudio();
    testPickBestStream();
    testSourcePages();
    testCinemeta();
    testOnePace();
    testNami();
    testVerifierRules();
    testSortSources();
    testVerifySources();
    testVerifyRangeRetryAndHls();
    testFetchStreams();
    testCheckSourcePage();
    testLog();
    testFrameStats();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
