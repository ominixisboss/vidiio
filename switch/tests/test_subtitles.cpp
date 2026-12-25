// Host unit tests for the Stremio subtitle addon module (core/subtitles.h).
// Standalone program: prints "N checks, M failures" and returns nonzero when any check fails.
#include <cstdio>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/addons.h"
#include "core/log.h"
#include "core/subtitles.h"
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

static AddonManifest makeAddon(const std::string& id,
                               const std::string& name,
                               const std::string& baseUrl,
                               std::vector<std::string> types,
                               std::vector<std::string> resources) {
    AddonManifest m;
    m.id = id;
    m.name = name;
    m.manifestUrl = baseUrl + "manifest.json";
    m.baseUrl = baseUrl;
    m.types = std::move(types);
    m.resources = std::move(resources);
    return m;
}

// ---------------------------------------------------------------------------------------------
static void testLanguageNames() {
    std::printf("[test] subtitle language names\n");
    CHECK_EQ_STR(subtitleLanguageName(""), "Unknown");
    CHECK_EQ_STR(subtitleLanguageName("   "), "Unknown");
    CHECK_EQ_STR(subtitleLanguageName("en"), "English");
    CHECK_EQ_STR(subtitleLanguageName("ENG"), "English");
    CHECK_EQ_STR(subtitleLanguageName(" eng "), "English");
    CHECK_EQ_STR(subtitleLanguageName("spa"), "Spanish");
    CHECK_EQ_STR(subtitleLanguageName("fre"), "French");
    CHECK_EQ_STR(subtitleLanguageName("fra"), "French");
    CHECK_EQ_STR(subtitleLanguageName("ger"), "German");
    CHECK_EQ_STR(subtitleLanguageName("deu"), "German");
    CHECK_EQ_STR(subtitleLanguageName("dut"), "Dutch");
    CHECK_EQ_STR(subtitleLanguageName("nld"), "Dutch");
    CHECK_EQ_STR(subtitleLanguageName("chi"), "Chinese");
    CHECK_EQ_STR(subtitleLanguageName("zho"), "Chinese");
    CHECK_EQ_STR(subtitleLanguageName("cze"), "Czech");
    CHECK_EQ_STR(subtitleLanguageName("ell"), "Greek");
    CHECK_EQ_STR(subtitleLanguageName("ron"), "Romanian");
    CHECK_EQ_STR(subtitleLanguageName("ukr"), "Ukrainian");
    // Unrecognised codes pass through with the first letter uppercased.
    CHECK_EQ_STR(subtitleLanguageName("pob"), "Pob");
    CHECK_EQ_STR(subtitleLanguageName("klingon"), "Klingon");
    CHECK_EQ_STR(subtitleLanguageName("English"), "English");
}

static void testParse() {
    std::printf("[test] parseSubtitlesResponse\n");
    const std::string body = R"({
      "subtitles": [
        {"id": "1952", "url": "https://subs.example/en-1.srt", "lang": "eng"},
        {"id": "Interstellar.2014.1080p.BluRay", "url": "https://subs.example/en-2.srt", "lang": "eng"},
        {"url": "https://subs.example/sp-1.srt", "lang": "spa"},
        {"id": "987654321", "url": "https://subs.example/fr-1.srt", "lang": "fre"},
        {"id": "1234", "url": "https://subs.example/num.srt", "lang": "ger"},
        {"id": "12ab", "url": "https://subs.example/alpha.srt", "lang": "eng"},
        {"id": "  spaced-id  ", "url": "  https://subs.example/spaced.srt  ", "lang": "  eng  "},
        {"id": "dup", "url": "https://subs.example/en-1.srt", "lang": "eng"},
        {"id": "ftp", "url": "ftp://subs.example/x.srt", "lang": "eng"},
        {"id": "noscheme", "url": "subs.example/x.srt", "lang": "eng"},
        {"id": "nourl", "lang": "eng"},
        {"id": "emptyurl", "url": "   ", "lang": "eng"},
        {"id": 42, "url": "https://subs.example/numberid.srt", "lang": "eng"},
        {"id": "not-string-url", "url": 42, "lang": "eng"},
        null,
        7,
        "text"
      ]
    })";

    auto tracks = parseSubtitlesResponse(body, "OpenSubtitles v3");
    CHECK_EQ_INT(tracks.size(), 8);
    if (tracks.size() == 8) {
        CHECK_EQ_STR(tracks[0].addonName, "OpenSubtitles v3");
        CHECK_EQ_STR(tracks[0].id, "stremio:OpenSubtitles v3:1952");
        CHECK_EQ_STR(tracks[0].url, "https://subs.example/en-1.srt");
        CHECK_EQ_STR(tracks[0].lang, "eng");
        // An id that is only digits is not a useful release name: the addon name is shown.
        CHECK_EQ_STR(tracks[0].label, "OpenSubtitles v3");

        CHECK_EQ_STR(tracks[1].id, "stremio:OpenSubtitles v3:Interstellar.2014.1080p.BluRay");
        CHECK_EQ_STR(tracks[1].url, "https://subs.example/en-2.srt");
        CHECK_EQ_STR(tracks[1].label, "Interstellar.2014.1080p.BluRay");

        // No id: the last part of the URL path becomes the track id.
        CHECK_EQ_STR(tracks[2].id, "stremio:OpenSubtitles v3:sp-1.srt");
        CHECK_EQ_STR(tracks[2].url, "https://subs.example/sp-1.srt");
        CHECK_EQ_STR(tracks[2].lang, "spa");
        CHECK_EQ_STR(tracks[2].label, "OpenSubtitles v3");

        CHECK_EQ_STR(tracks[3].id, "stremio:OpenSubtitles v3:987654321");
        CHECK_EQ_STR(tracks[3].label, "OpenSubtitles v3");
        CHECK_EQ_STR(tracks[3].lang, "fre");

        // Numeric ids are never release names, even when longer than 3 characters.
        CHECK_EQ_STR(tracks[4].id, "stremio:OpenSubtitles v3:1234");
        CHECK_EQ_STR(tracks[4].label, "OpenSubtitles v3");
        CHECK_EQ_STR(tracks[4].lang, "ger");

        // Longer than 3 characters and not all digits: used as the label.
        CHECK_EQ_STR(tracks[5].id, "stremio:OpenSubtitles v3:12ab");
        CHECK_EQ_STR(tracks[5].url, "https://subs.example/alpha.srt");
        CHECK_EQ_STR(tracks[5].label, "12ab");

        // Whitespace around id, url and lang is trimmed.
        CHECK_EQ_STR(tracks[6].id, "stremio:OpenSubtitles v3:spaced-id");
        CHECK_EQ_STR(tracks[6].url, "https://subs.example/spaced.srt");
        CHECK_EQ_STR(tracks[6].lang, "eng");
        CHECK_EQ_STR(tracks[6].label, "spaced-id");

        // A non-string id is ignored; the URL path names the track instead.
        CHECK_EQ_STR(tracks[7].id, "stremio:OpenSubtitles v3:numberid.srt");
        CHECK_EQ_STR(tracks[7].url, "https://subs.example/numberid.srt");
        CHECK_EQ_STR(tracks[7].label, "OpenSubtitles v3");
    }

    // A duplicate URL is kept once.
    int en1Count = 0;
    for (const auto& t : tracks) {
        if (t.url == "https://subs.example/en-1.srt") ++en1Count;
    }
    CHECK_EQ_INT(en1Count, 1);

    // Bad bodies never throw and give an empty list.
    CHECK(parseSubtitlesResponse("", "X").empty());
    CHECK(parseSubtitlesResponse("{ not json", "X").empty());
    CHECK(parseSubtitlesResponse("[]", "X").empty());
    CHECK(parseSubtitlesResponse("{\"subtitles\":{}}", "X").empty());
    CHECK(parseSubtitlesResponse("{\"subtitles\":[null, 5, \"x\", {\"url\":42}, {\"id\":\"a\"}]}", "X").empty());

    // Uppercase scheme still counts as http(s).
    auto upper = parseSubtitlesResponse(
        R"({"subtitles":[{"url":"HTTPS://SUBS.EXAMPLE/UP.SRT","lang":"eng"}]})", "X");
    CHECK_EQ_INT(upper.size(), 1);
    if (upper.size() == 1) {
        CHECK_EQ_STR(upper[0].id, "stremio:X:UP.SRT");
        CHECK_EQ_STR(upper[0].label, "X");
    }

    // At most 60 tracks are kept, in the addon's order.
    std::string big = "{\"subtitles\":[";
    for (int i = 0; i < 80; ++i) {
        if (i > 0) big += ",";
        big += "{\"id\":\"track-" + std::to_string(i) + "\",\"url\":\"https://subs.example/t" +
               std::to_string(i) + ".srt\",\"lang\":\"eng\"}";
    }
    big += "]}";
    auto capped = parseSubtitlesResponse(big, "Big");
    CHECK_EQ_INT(capped.size(), 60);
    if (capped.size() == 60) {
        CHECK_EQ_STR(capped[0].id, "stremio:Big:track-0");
        CHECK_EQ_STR(capped[59].url, "https://subs.example/t59.srt");
    }
}

static void testSortAndLabels() {
    std::printf("[test] subtitle ordering and labels\n");

    std::vector<SubtitleTrack> tracks;
    auto add = [&tracks](const std::string& lang, const std::string& label, const std::string& addon) {
        SubtitleTrack t;
        t.lang = lang;
        t.label = label;
        t.addonName = addon;
        t.url = "https://subs.example/" + label + ".srt";
        t.id = "stremio:" + addon + ":" + label;
        tracks.push_back(t);
    };
    add("spa", "b-label", "SubSource");
    add("eng", "z-label", "OpenSubtitles v3");
    add("fre", "a-label", "OpenSubtitles v3");
    add("en", "a-label", "SubSource");
    add("ger", "a-label", "SubSource");
    add("", "a-label", "SubSource");     // "Unknown"
    add("eng", "z-label", "Another");    // same language and label as the other "z-label"

    sortSubtitles(tracks);
    CHECK_EQ_INT(tracks.size(), 7);
    if (tracks.size() == 7) {
        // English first: label "a-label" before "z-label"; equal labels ordered by addon.
        CHECK_EQ_STR(tracks[0].lang, "en");
        CHECK_EQ_STR(tracks[0].label, "a-label");
        CHECK_EQ_STR(tracks[1].addonName, "Another");
        CHECK_EQ_STR(tracks[1].lang, "eng");
        CHECK_EQ_STR(tracks[1].label, "z-label");
        CHECK_EQ_STR(tracks[2].addonName, "OpenSubtitles v3");
        CHECK_EQ_STR(tracks[2].label, "z-label");
        // Other languages follow alphabetically by language name: French, German, Spanish, Unknown.
        CHECK_EQ_STR(tracks[3].lang, "fre");
        CHECK_EQ_STR(tracks[4].lang, "ger");
        CHECK_EQ_STR(tracks[5].lang, "spa");
        CHECK_EQ_STR(tracks[6].lang, "");
    }

    SubtitleTrack t1;
    t1.addonName = "OpenSubtitles v3";
    t1.label = "OpenSubtitles v3";
    t1.lang = "eng";
    CHECK_EQ_STR(formatSubtitleLabel(t1), "English - OpenSubtitles v3");

    SubtitleTrack t2;
    t2.addonName = "OpenSubtitles v3";
    t2.label = "Interstellar.2014.1080p";
    t2.lang = "en";
    CHECK_EQ_STR(formatSubtitleLabel(t2), "English - Interstellar.2014.1080p (OpenSubtitles v3)");

    SubtitleTrack t3;
    t3.addonName = "SubSource";
    t3.lang = "fre";
    CHECK_EQ_STR(formatSubtitleLabel(t3), "French - SubSource");

    SubtitleTrack t4;
    CHECK_EQ_STR(formatSubtitleLabel(t4), "Unknown - Subtitle");

    SubtitleTrack t5;
    t5.addonName = "SubSource";
    t5.label = "SubSource";
    t5.lang = "spa";
    CHECK_EQ_STR(formatSubtitleLabel(t5), "Spanish - SubSource");

    SubtitleTrack t6;
    t6.addonName = "SubSource";
    t6.label = "es-1";
    t6.lang = "spa";
    CHECK_EQ_STR(formatSubtitleLabel(t6), "Spanish - es-1 (SubSource)");
}

static void testFetch() {
    std::printf("[test] fetchSubtitles\n");
    MockHttpClient http;
    AddonManifest os = makeAddon("org.stremio.opensubtitlesv3", "OpenSubtitles v3", "https://os.example/",
                                 {"movie", "series"}, {"subtitles"});
    AddonManifest sub = makeAddon("com.subsource", "SubSource", "https://subsource.example/",
                                  {"movie"}, {"subtitles", "stream"});
    AddonManifest torrentio = makeAddon("org.stremio.torrentio", "Torrentio", "https://torrentio.example/",
                                        {"movie", "series"}, {"stream"});
    AddonManifest seriesOnly = makeAddon("series.subs", "Series Subs", "https://seriesonly.example/",
                                         {"series"}, {"subtitles"});
    AddonManifest broken = makeAddon("broken.subs", "Broken Subs", "https://broken.example/",
                                     {"movie"}, {"subtitles"});
    AddonManifest empty = makeAddon("empty.subs", "Empty Subs", "https://empty.example/",
                                    {"movie"}, {"subtitles"});
    AddonManifest serverError = makeAddon("err.subs", "Server Error Subs", "https://err.example/",
                                          {"movie"}, {"subtitles"});
    AddonManifest emptyBody = makeAddon("emptybody.subs", "Empty Body Subs", "https://emptybody.example/",
                                        {"movie"}, {"subtitles"});
    AddonManifest anyType = makeAddon("any.subs", "Any Type Subs", "https://any.example/",
                                      {}, {"subtitles"});

    http.onGet("https://os.example/subtitles/movie/tt0816692.json", jsonResponse(R"({"subtitles":[
        {"id":"1952","url":"https://subs.example/en-1.srt","lang":"eng"},
        {"id":"Interstellar.2014.1080p.BluRay","url":"https://subs.example/en-2.srt","lang":"eng"},
        {"id":"1952","url":"https://subs.example/en-1.srt","lang":"eng"},
        {"id":"bad","url":"ftp://subs.example/x.srt","lang":"eng"}
    ]})"));
    http.onGet("https://subsource.example/subtitles/movie/tt0816692.json", jsonResponse(R"({"subtitles":[
        {"id":"fr-track-1","url":"https://subs.example/fr-1.srt","lang":"fre"},
        {"id":"file-en-3","url":"https://subs.example/en-3.srt","lang":"en"},
        {"id":"es-1","url":"https://subs.example/es-1.srt","lang":"spa"}
    ]})"));
    HttpResponse refused;
    refused.code = 0;
    refused.error = "connection refused";
    http.onGet("https://broken.example/subtitles/movie/tt0816692.json", refused);
    http.onGet("https://empty.example/subtitles/movie/tt0816692.json", jsonResponse(R"({"subtitles":[]})"));
    HttpResponse serverFail;
    serverFail.code = 500;
    serverFail.body = "server exploded";
    http.onGet("https://err.example/subtitles/movie/tt0816692.json", serverFail);
    HttpResponse noBody;
    noBody.code = 200;
    noBody.body = "";
    http.onGet("https://emptybody.example/subtitles/movie/tt0816692.json", noBody);
    http.onGet("https://any.example/subtitles/movie/tt0816692.json", jsonResponse(R"({"subtitles":[
        {"id":"any-track-1","url":"https://subs.example/en-1.srt","lang":"eng"},
        {"id":"any-track-2","url":"https://subs.example/it-1.srt","lang":"ita"}
    ]})"));

    std::vector<std::string> logLines;
    std::mutex logMutex;
    applog::setSink([&logLines, &logMutex](const std::string& line) {
        std::lock_guard<std::mutex> lock(logMutex);
        logLines.push_back(line);
    });

    int progressCalls = 0;
    int lastDone = 0;
    int lastTotal = 0;
    std::vector<AddonManifest> addons = {os, sub, torrentio, seriesOnly, broken,
                                         empty, serverError, emptyBody, anyType};
    int failedAddons = 0;
    auto tracks = fetchSubtitles(http, addons, "movie", "tt0816692", [&](int done, int total) {
        ++progressCalls;
        lastDone = done;
        lastTotal = total;
    }, &failedAddons);
    applog::setSink(nullptr);
    // Broken, Server Error and Empty Body failed; Empty Subs answered with no tracks.
    CHECK_EQ_INT(failedAddons, 3);

    // os (2) + sub (3) + anyType (1 new, 1 duplicate URL) = 6.
    CHECK_EQ_INT(tracks.size(), 6);
    if (tracks.size() == 6) {
        // English first, ordered by label: file-en-3, Interstellar..., OpenSubtitles v3.
        CHECK_EQ_STR(tracks[0].url, "https://subs.example/en-3.srt");
        CHECK_EQ_STR(tracks[0].addonName, "SubSource");
        CHECK_EQ_STR(tracks[1].url, "https://subs.example/en-2.srt");
        CHECK_EQ_STR(tracks[1].label, "Interstellar.2014.1080p.BluRay");
        CHECK_EQ_STR(tracks[2].url, "https://subs.example/en-1.srt");
        // The duplicate from Any Type Subs must keep the first addon's name.
        CHECK_EQ_STR(tracks[2].addonName, "OpenSubtitles v3");
        CHECK_EQ_STR(formatSubtitleLabel(tracks[1]),
                     "English - Interstellar.2014.1080p.BluRay (OpenSubtitles v3)");
        // Then the other languages: French, Italian, Spanish.
        CHECK_EQ_STR(tracks[3].url, "https://subs.example/fr-1.srt");
        CHECK_EQ_STR(tracks[3].addonName, "SubSource");
        CHECK_EQ_STR(tracks[4].url, "https://subs.example/it-1.srt");
        CHECK_EQ_STR(tracks[4].addonName, "Any Type Subs");
        CHECK_EQ_STR(tracks[5].url, "https://subs.example/es-1.srt");
    }

    // Seven jobs: os, sub, broken, empty, serverError, emptyBody, anyType.
    CHECK_EQ_INT(progressCalls, 7);
    CHECK_EQ_INT(lastDone, 7);
    CHECK_EQ_INT(lastTotal, 7);

    CHECK_EQ_INT(http.getCount("https://os.example/subtitles/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://subsource.example/subtitles/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://broken.example/subtitles/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://empty.example/subtitles/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://err.example/subtitles/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://emptybody.example/subtitles/movie/tt0816692.json"), 1);
    CHECK_EQ_INT(http.getCount("https://any.example/subtitles/movie/tt0816692.json"), 1);
    // No "subtitles" resource, or the wrong type: never asked.
    CHECK_EQ_INT(http.totalRequestsMatching("https://torrentio.example/"), 0);
    CHECK_EQ_INT(http.totalRequestsMatching("https://seriesonly.example/"), 0);

    auto hasLog = [&logLines, &logMutex](const std::string& needle) {
        std::lock_guard<std::mutex> lock(logMutex);
        for (const std::string& line : logLines) {
            if (line.find(needle) != std::string::npos) return true;
        }
        return false;
    };
    CHECK(hasLog("[INFO] subtitles: request: movie tt0816692 | subtitle addons: 7"));
    CHECK(hasLog("[INFO] subtitles: subtitles from OpenSubtitles v3: 2 in "));
    CHECK(hasLog("[INFO] subtitles: subtitles from SubSource: 3 in "));
    CHECK(hasLog("[INFO] subtitles: subtitles from Empty Subs: 0 in "));
    CHECK(hasLog("[INFO] subtitles: subtitles from Any Type Subs: 2 in "));
    CHECK(hasLog("[WARN] subtitles: subtitles from Broken Subs failed: network error: connection refused in "));
    CHECK(hasLog("[WARN] subtitles: subtitles from Server Error Subs failed: HTTP 500 in "));
    CHECK(hasLog("[WARN] subtitles: subtitles from Empty Body Subs failed: empty body in "));
    CHECK(hasLog("[INFO] subtitles: found 6 subtitle tracks for tt0816692"));
    CHECK(!hasLog("torrentio.example"));
    CHECK(!hasLog("seriesonly.example"));
}

static void testFetchEdgeCases() {
    std::printf("[test] fetchSubtitles edge cases\n");

    // Series episode id is percent-encoded in the URL path.
    {
        MockHttpClient http;
        http.onGet("https://os.example/subtitles/series/tt0816692%3A1%3A2.json", jsonResponse(R"({"subtitles":[
            {"id":"ep-track-1","url":"https://subs.example/ep.srt","lang":"eng"}]})"));
        AddonManifest os = makeAddon("org.stremio.opensubtitlesv3", "OpenSubtitles v3",
                                     "https://os.example/", {"movie", "series"}, {"subtitles"});
        auto tracks = fetchSubtitles(http, {os}, "series", "tt0816692:1:2");
        CHECK_EQ_INT(tracks.size(), 1);
        if (!tracks.empty()) CHECK_EQ_STR(tracks[0].url, "https://subs.example/ep.srt");
        CHECK_EQ_INT(http.getCount("https://os.example/subtitles/series/tt0816692%3A1%3A2.json"), 1);
    }

    // No addons at all: no requests and no crash.
    {
        MockHttpClient http;
        int failedAddons = -1;
        auto tracks = fetchSubtitles(http, {}, "movie", "tt1", nullptr, &failedAddons);
        CHECK(tracks.empty());
        CHECK_EQ_INT(failedAddons, 0);
        CHECK_EQ_INT(http.totalRequestsMatching("https://"), 0);
    }

    // A timeout on one addon is logged as a timeout; the other addon still answers.
    // Tokens in subtitle URLs are never written to the log.
    {
        MockHttpClient http;
        HttpResponse timeout;
        timeout.code = 0;
        timeout.timedOut = true;
        timeout.error = "Operation timed out";
        http.onGet("https://slow.example/subtitles/movie/tt2.json", timeout);
        http.onGet("https://fast.example/subtitles/movie/tt2.json", jsonResponse(R"({"subtitles":[
            {"id":"ok-track-1","url":"https://subs.example/ok.srt?token=SECRET","lang":"eng"}]})"));
        AddonManifest slow = makeAddon("slow.subs", "Slow Subs", "https://slow.example/", {"movie"}, {"subtitles"});
        AddonManifest fast = makeAddon("fast.subs", "Fast Subs", "https://fast.example/", {"movie"}, {"subtitles"});

        std::vector<std::string> logLines;
        std::mutex logMutex;
        applog::setSink([&logLines, &logMutex](const std::string& line) {
            std::lock_guard<std::mutex> lock(logMutex);
            logLines.push_back(line);
        });
        int failedAddons = 0;
        auto tracks = fetchSubtitles(http, {slow, fast}, "movie", "tt2", nullptr, &failedAddons);
        applog::setSink(nullptr);

        CHECK_EQ_INT(failedAddons, 1);
        CHECK_EQ_INT(tracks.size(), 1);
        if (!tracks.empty()) {
            CHECK_EQ_STR(tracks[0].id, "stremio:Fast Subs:ok-track-1");
            // The player needs the full URL, query included; only the log is redacted.
            CHECK_EQ_STR(tracks[0].url, "https://subs.example/ok.srt?token=SECRET");
        }
        bool sawTimeout = false;
        bool leaked = false;
        {
            std::lock_guard<std::mutex> lock(logMutex);
            for (const std::string& line : logLines) {
                if (line.find("subtitles from Slow Subs failed: network error: Operation timed out (timeout) in ") !=
                    std::string::npos) {
                    sawTimeout = true;
                }
                if (line.find("SECRET") != std::string::npos) leaked = true;
            }
        }
        CHECK(sawTimeout);
        CHECK(!leaked);
    }

    // Every addon fails: empty result, no crash.
    {
        MockHttpClient http;
        HttpResponse refused;
        refused.code = 0;
        refused.error = "connection refused";
        http.onGet("https://down.example/subtitles/movie/tt3.json", refused);
        AddonManifest down = makeAddon("down.subs", "Down Subs", "https://down.example/", {"movie"}, {"subtitles"});
        int failedAddons = 0;
        auto tracks = fetchSubtitles(http, {down}, "movie", "tt3", nullptr, &failedAddons);
        CHECK(tracks.empty());
        CHECK_EQ_INT(failedAddons, 1);
    }
}

int main() {
    testLanguageNames();
    testParse();
    testSortAndLabels();
    testFetch();
    testFetchEdgeCases();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
