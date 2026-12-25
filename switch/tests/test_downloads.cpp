// Host unit tests for the Download helpers (switch/source/core/downloads.cpp).
// The Switch download engine (nx/downloads.cpp) uses libcurl and is not built here.
#include <cstdio>
#include <string>
#include <vector>

#include "core/downloads.h"
#include "core/log.h"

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

static const char* kDot = " \xC2\xB7 ";

static void testStateLabels() {
    std::printf("[test] state labels and keys\n");
    CHECK_EQ_STR(downloadStateLabel(DownloadState::Queued), "Queued");
    CHECK_EQ_STR(downloadStateLabel(DownloadState::Downloading), "Downloading");
    CHECK_EQ_STR(downloadStateLabel(DownloadState::Paused), "Paused");
    CHECK_EQ_STR(downloadStateLabel(DownloadState::Done), "Done");
    CHECK_EQ_STR(downloadStateLabel(DownloadState::Failed), "Failed");
    CHECK_EQ_STR(downloadStateLabel(DownloadState::Cancelled), "Cancelled");

    CHECK_EQ_STR(downloadStateKey(DownloadState::Queued), "queued");
    CHECK_EQ_STR(downloadStateKey(DownloadState::Downloading), "downloading");
    CHECK_EQ_STR(downloadStateKey(DownloadState::Paused), "paused");
    CHECK_EQ_STR(downloadStateKey(DownloadState::Done), "done");
    CHECK_EQ_STR(downloadStateKey(DownloadState::Failed), "failed");
    CHECK_EQ_STR(downloadStateKey(DownloadState::Cancelled), "cancelled");

    CHECK(downloadStateFromKey("done") == DownloadState::Done);
    CHECK(downloadStateFromKey("failed") == DownloadState::Failed);
    CHECK(downloadStateFromKey("cancelled") == DownloadState::Cancelled);
    CHECK(downloadStateFromKey("paused") == DownloadState::Paused);
    CHECK(downloadStateFromKey("queued") == DownloadState::Paused);
    CHECK(downloadStateFromKey("downloading") == DownloadState::Paused);
    CHECK(downloadStateFromKey("") == DownloadState::Paused);
    CHECK(downloadStateFromKey("bogus") == DownloadState::Paused);
    CHECK(downloadStateFromKey("DONE") == DownloadState::Paused);
}

static void testExtensionHints() {
    std::printf("[test] extension hints\n");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.mkv"), ".mkv");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.MP4?token=abc"), ".mp4");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/a/b.webm#t=1"), ".webm");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/a.mov?x=.mkv"), ".mov");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.ts"), ".ts");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.m4v"), ".m4v");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.avi"), ".avi");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.m2ts"), ".m2ts");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.flv"), ".flv");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.wmv"), ".wmv");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/movie.mpg"), ".mpg");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/stream?file=movie.mkv"), "");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/file.zip"), "");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/file.mkv.exe"), "");
    CHECK_EQ_STR(downloadExtensionHint(""), "");
    CHECK_EQ_STR(downloadExtensionHint("https://cdn.example/.mp4"), "");

    CHECK(isHlsUrl("https://cdn.example/live/master.m3u8"));
    CHECK(isHlsUrl("https://cdn.example/live/master.M3U8?token=1"));
    CHECK(isHlsUrl("https://cdn.example/live/master.m3u8#x"));
    CHECK(!isHlsUrl("https://cdn.example/movie.mkv"));
    CHECK(!isHlsUrl("https://cdn.example/playlist?f=a.m3u8"));
    CHECK(!isHlsUrl(""));
    CHECK(!isHlsUrl("https://cdn.example/m3u8"));
}

static void testSanitize() {
    std::printf("[test] sanitizeFileName\n");
    CHECK_EQ_STR(sanitizeFileName("Interstellar", "1080P", "https://cdn.example/i.mkv"),
                 "Interstellar 1080P.mkv");
    CHECK_EQ_STR(sanitizeFileName("Interstellar", "1080p", "https://cdn.example/i.mkv"),
                 "Interstellar 1080p.mkv");
    // The quality is not added twice when the title already has it.
    CHECK_EQ_STR(sanitizeFileName("Interstellar 1080P", "1080P", "https://cdn.example/i.mkv"),
                 "Interstellar 1080P.mkv");
    CHECK_EQ_STR(sanitizeFileName("Movie", "", "https://cdn.example/video"), "Movie.mp4");
    CHECK_EQ_STR(sanitizeFileName("Movie", "", "https://cdn.example/video.mkv"), "Movie.mkv");
    // A title extension is replaced when the URL says another format.
    CHECK_EQ_STR(sanitizeFileName("Movie.mkv", "", "https://cdn.example/video.mp4"), "Movie.mp4");
    // Matching title and URL extensions stay single.
    CHECK_EQ_STR(sanitizeFileName("Movie.mp4", "", "https://cdn.example/video.mp4"), "Movie.mp4");

    // Invalid characters and separator runs collapse.
    CHECK_EQ_STR(sanitizeFileName("Spider-Man: No Way Home!", "1080P", "https://x/a.mkv"),
                 "Spider-Man No Way Home 1080P.mkv");
    CHECK_EQ_STR(sanitizeFileName("A   B", "", "https://x/a.mkv"), "A B.mkv");
    CHECK_EQ_STR(sanitizeFileName("A___B", "", "https://x/a.mkv"), "A_B.mkv");
    CHECK_EQ_STR(sanitizeFileName("  padded  name  ", "", "https://x/a.mkv"), "padded name.mkv");

    // Path traversal cannot survive.
    const std::string evil = sanitizeFileName("../../etc/passwd", "", "https://x/a.mkv");
    CHECK(evil.find('/') == std::string::npos);
    CHECK(evil.find('\\') == std::string::npos);
    CHECK(evil.find("..") == std::string::npos);
    CHECK(evil.find("passwd") != std::string::npos);
    const std::string winEvil = sanitizeFileName("..\\..\\Windows\\system32\\cmd.exe", "", "https://x/a.mkv");
    CHECK(winEvil.find("..") == std::string::npos);
    CHECK(winEvil.find('/') == std::string::npos);
    CHECK(winEvil.find('\\') == std::string::npos);
    CHECK_EQ_STR(sanitizeFileName("..", "", "https://x/a.mkv"), "video.mkv");
    CHECK_EQ_STR(sanitizeFileName("...", "", "https://x/a.mkv"), "video.mkv");
    CHECK_EQ_STR(sanitizeFileName("", "", "https://x/a.mkv"), "video.mkv");
    CHECK_EQ_STR(sanitizeFileName("   ", "", "https://x/a.mkv"), "video.mkv");
    CHECK_EQ_STR(sanitizeFileName("__--..", "", "https://x/a.mkv"), "video.mkv");
    CHECK_EQ_STR(sanitizeFileName("", "", "https://x/a"), "video.mp4");
    CHECK_EQ_STR(sanitizeFileName("..", "1080P", "https://x/a.mkv"), "1080P.mkv");

    // Non-ASCII titles become ASCII only, never raw bytes.
    const std::string weird = sanitizeFileName("Caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC", "", "https://x/a.mkv");
    bool ascii = true;
    for (unsigned char c : weird) {
        if (c >= 0x80) ascii = false;
    }
    CHECK(ascii);
    CHECK_EQ_STR(weird, "Caf.mkv");

    // Long names are capped at an 80-character stem plus the extension.
    const std::string longTitle(300, 'x');
    const std::string longName = sanitizeFileName(longTitle, "1080P", "https://x/a.mp4");
    CHECK_EQ_INT(longName.size(), 84);
    CHECK_EQ_STR(longName.substr(80), ".mp4");
    // A title extension past the cap is cut away, so the default .mp4 is added.
    const std::string longWithExt = sanitizeFileName(std::string(200, 'a') + ".mkv", "", "https://x/a");
    CHECK_EQ_INT(longWithExt.size(), 84);
    CHECK_EQ_STR(longWithExt.substr(80), ".mp4");
}

static void testUniqueNames() {
    std::printf("[test] uniqueFileName\n");
    CHECK_EQ_STR(uniqueFileName("Movie.mp4", {}), "Movie.mp4");
    CHECK_EQ_STR(uniqueFileName("Movie.mp4", {"Other.mp4"}), "Movie.mp4");
    CHECK_EQ_STR(uniqueFileName("Movie.mp4", {"Movie.mp4"}), "Movie (2).mp4");
    CHECK_EQ_STR(uniqueFileName("Movie.mp4", {"Movie.mp4", "Movie (2).mp4"}), "Movie (3).mp4");
    // Case-insensitive, like the SD card filesystem.
    CHECK_EQ_STR(uniqueFileName("Movie.mp4", {"movie.MP4"}), "Movie (2).mp4");
    CHECK_EQ_STR(uniqueFileName("Movie.mp4", {"MOVIE (2).MP4", "movie.mp4"}), "Movie (3).mp4");
    CHECK_EQ_STR(uniqueFileName("", {}), "video.mp4");
    CHECK_EQ_STR(uniqueFileName("video.mp4", {"video.mp4"}), "video (2).mp4");
}

static void testFormatBytes() {
    std::printf("[test] formatBytes\n");
    CHECK_EQ_STR(formatBytes(0), "0 B");
    CHECK_EQ_STR(formatBytes(-5), "0 B");
    CHECK_EQ_STR(formatBytes(1), "1 B");
    CHECK_EQ_STR(formatBytes(512), "512 B");
    CHECK_EQ_STR(formatBytes(1023), "1023 B");
    CHECK_EQ_STR(formatBytes(1024), "1.0 KB");
    CHECK_EQ_STR(formatBytes(1536), "1.5 KB");
    CHECK_EQ_STR(formatBytes(1024LL * 1024), "1.0 MB");
    CHECK_EQ_STR(formatBytes(24536678), "23.4 MB");
    CHECK_EQ_STR(formatBytes(1610612736LL), "1.5 GB");
    CHECK_EQ_STR(formatBytes(1099511627776LL), "1.0 TB");
    CHECK_EQ_STR(formatBytes(5LL * 1024 * 1024 * 1024 * 1024), "5.0 TB");
}

static void testProgressText() {
    std::printf("[test] downloadProgressText\n");
    DownloadEntry e;
    e.state = DownloadState::Queued;
    CHECK_EQ_STR(downloadProgressText(e), "0 B");

    e.state = DownloadState::Downloading;
    e.bytesTotal = 1744830464LL;
    e.bytesDone = 0;
    CHECK_EQ_STR(downloadProgressText(e), std::string("0%") + kDot + "0 B / 1.6 GB");

    e.bytesDone = 754974720;  // 43% of the 1.6 GB total = 720.0 MB
    const std::string mid = downloadProgressText(e);
    CHECK_EQ_STR(mid, std::string("43%") + kDot + "720.0 MB / 1.6 GB");

    e.bytesTotal = 1000;
    e.bytesDone = 450;
    CHECK_EQ_STR(downloadProgressText(e), std::string("45%") + kDot + "450 B / 1000 B");
    e.bytesDone = 1000;
    CHECK_EQ_STR(downloadProgressText(e), std::string("100%") + kDot + "1000 B / 1000 B");
    // More bytes than expected never shows over 100%.
    e.bytesDone = 1200;
    CHECK_EQ_STR(downloadProgressText(e), std::string("100%") + kDot + "1.2 KB / 1000 B");

    // No total from the server.
    e.bytesTotal = -1;
    e.bytesDone = 0;
    CHECK_EQ_STR(downloadProgressText(e), "0 B");
    e.bytesDone = 24536678;
    CHECK_EQ_STR(downloadProgressText(e), "23.4 MB");

    e.state = DownloadState::Paused;
    e.bytesTotal = 1024;
    e.bytesDone = 512;
    CHECK_EQ_STR(downloadProgressText(e), std::string("50%") + kDot + "512 B / 1.0 KB");

    e.state = DownloadState::Done;
    e.bytesTotal = 1744830464LL;
    e.bytesDone = 1744830464LL;
    CHECK_EQ_STR(downloadProgressText(e), std::string("Done") + kDot + "1.6 GB");
    e.bytesTotal = -1;
    e.bytesDone = 2048;
    CHECK_EQ_STR(downloadProgressText(e), std::string("Done") + kDot + "2.0 KB");
    e.bytesDone = 0;
    CHECK_EQ_STR(downloadProgressText(e), "Done");

    e.state = DownloadState::Failed;
    e.error = "HTTP 403";
    CHECK_EQ_STR(downloadProgressText(e), std::string("Failed") + kDot + "HTTP 403");
    e.error.clear();
    CHECK_EQ_STR(downloadProgressText(e), "Failed");

    e.state = DownloadState::Cancelled;
    CHECK_EQ_STR(downloadProgressText(e), "Cancelled");
}

static DownloadEntry makeEntry(const std::string& id, DownloadState state) {
    DownloadEntry e;
    e.id = id;
    e.title = "Movie " + id;
    e.url = "https://cdn.example/" + id + ".mkv";
    e.fileName = "Movie " + id + ".mkv";
    e.filePath = "sdmc:/switch/vidiio_downloads/Movie " + id + ".mkv";
    e.quality = "1080P";
    e.state = state;
    return e;
}

static void testIndexJson() {
    std::printf("[test] download index JSON\n");
    CHECK(downloadIndexFromJson("").empty());
    CHECK(downloadIndexFromJson("not json").empty());
    CHECK(downloadIndexFromJson("{}").empty());
    CHECK(downloadIndexFromJson(R"({"entries":"nope"})").empty());
    CHECK(downloadIndexFromJson("[]").empty());

    std::vector<DownloadEntry> entries;
    DownloadEntry a = makeEntry("a", DownloadState::Queued);
    a.bytesDone = 100;
    a.bytesTotal = 1000;
    a.headers.push_back({"Referer", "https://example.org/"});
    a.headers.push_back({"User-Agent", "VLC/3.0"});
    entries.push_back(a);
    DownloadEntry b = makeEntry("b", DownloadState::Downloading);
    b.bytesDone = 2500;
    b.bytesTotal = 5000;
    entries.push_back(b);
    DownloadEntry c = makeEntry("c", DownloadState::Done);
    c.bytesDone = 4096;
    c.bytesTotal = 4096;
    entries.push_back(c);
    DownloadEntry d = makeEntry("d", DownloadState::Failed);
    d.error = "HTTP 403";
    d.bytesDone = 512;
    entries.push_back(d);
    DownloadEntry e = makeEntry("e", DownloadState::Cancelled);
    entries.push_back(e);
    DownloadEntry f = makeEntry("f", DownloadState::Paused);
    f.bytesDone = 10;
    entries.push_back(f);

    const std::string json = downloadIndexToJson(entries);
    CHECK(json.find("\"version\":1") != std::string::npos);
    CHECK(json.find("\"entries\"") != std::string::npos);
    CHECK(json.find("\"state\":\"queued\"") != std::string::npos);
    CHECK(json.find("\"headers\"") != std::string::npos);

    auto loaded = downloadIndexFromJson(json);
    CHECK_EQ_INT(loaded.size(), 6);
    if (loaded.size() != 6) return;

    // queued / downloading become paused.
    CHECK(loaded[0].id == "a");
    CHECK(loaded[0].state == DownloadState::Paused);
    CHECK(loaded[0].title == "Movie a");
    CHECK(loaded[0].url == "https://cdn.example/a.mkv");
    CHECK(loaded[0].fileName == "Movie a.mkv");
    CHECK(loaded[0].filePath == "sdmc:/switch/vidiio_downloads/Movie a.mkv");
    CHECK(loaded[0].quality == "1080P");
    CHECK_EQ_INT(loaded[0].bytesDone, 100);
    CHECK_EQ_INT(loaded[0].bytesTotal, 1000);
    CHECK_EQ_INT(loaded[0].headers.size(), 2);
    if (loaded[0].headers.size() == 2) {
        CHECK_EQ_STR(loaded[0].headers[0].name, "Referer");
        CHECK_EQ_STR(loaded[0].headers[0].value, "https://example.org/");
        CHECK_EQ_STR(loaded[0].headers[1].name, "User-Agent");
        CHECK_EQ_STR(loaded[0].headers[1].value, "VLC/3.0");
    }

    CHECK(loaded[1].state == DownloadState::Paused);
    CHECK_EQ_INT(loaded[1].bytesDone, 2500);
    CHECK_EQ_INT(loaded[1].bytesTotal, 5000);

    CHECK(loaded[2].state == DownloadState::Done);
    CHECK_EQ_INT(loaded[2].bytesDone, 4096);
    CHECK_EQ_INT(loaded[2].bytesTotal, 4096);
    CHECK(loaded[2].error.empty());

    CHECK(loaded[3].state == DownloadState::Failed);
    CHECK_EQ_STR(loaded[3].error, "HTTP 403");
    CHECK_EQ_INT(loaded[3].bytesDone, 512);
    CHECK_EQ_INT(loaded[3].bytesTotal, -1);

    CHECK(loaded[4].state == DownloadState::Cancelled);
    CHECK(loaded[5].state == DownloadState::Paused);
    CHECK_EQ_INT(loaded[5].bytesDone, 10);

    // Entries without id are skipped; missing optional fields get defaults.
    const std::string sparse = R"({"version":1,"entries":[
        {"id":"x","url":"https://cdn.example/x.mp4","state":"done","bytesDone":2048},
        {"url":"https://cdn.example/noid.mp4"},
        {"id":"y","title":"Y","url":"https://cdn.example/y.mp4","state":"weird","bytesDone":-5,"bytesTotal":"big"},
        "not an object"
    ]})";
    auto s = downloadIndexFromJson(sparse);
    CHECK_EQ_INT(s.size(), 2);
    if (s.size() == 2) {
        CHECK_EQ_STR(s[0].id, "x");
        CHECK(s[0].state == DownloadState::Done);
        CHECK_EQ_INT(s[0].bytesDone, 2048);
        CHECK_EQ_INT(s[0].bytesTotal, 2048);  // Done fills the total from bytesDone
        CHECK_EQ_STR(s[1].id, "y");
        CHECK_EQ_STR(s[1].title, "Y");
        CHECK(s[1].state == DownloadState::Paused);
        CHECK_EQ_INT(s[1].bytesDone, 0);
        CHECK_EQ_INT(s[1].bytesTotal, -1);
    }

    // bytesDone above bytesTotal is clamped; Failed keeps only its error text.
    const std::string clamp = R"({"entries":[
        {"id":"z","url":"https://cdn.example/z.mp4","state":"paused","bytesDone":900,"bytesTotal":500,"error":"old"},
        {"id":"w","url":"https://cdn.example/w.mp4","state":"failed","bytesDone":20,"error":"HTTP 404","headers":[{"name":"","value":"skip"},{"name":"X-Token","value":"1"}]}
    ]})";
    auto cl = downloadIndexFromJson(clamp);
    CHECK_EQ_INT(cl.size(), 2);
    if (cl.size() == 2) {
        CHECK_EQ_INT(cl[0].bytesDone, 500);
        CHECK(cl[0].error.empty());
        CHECK(cl[1].state == DownloadState::Failed);
        CHECK_EQ_STR(cl[1].error, "HTTP 404");
        CHECK_EQ_INT(cl[1].headers.size(), 1);
        if (cl[1].headers.size() == 1) CHECK_EQ_STR(cl[1].headers[0].name, "X-Token");
    }

    // Empty list round-trips to an empty list.
    CHECK(downloadIndexFromJson(downloadIndexToJson({})).empty());
}

static void testFileNamePipeline() {
    std::printf("[test] name + unique + progress pipeline\n");
    std::vector<std::string> taken;
    const std::string name1 = uniqueFileName(
        sanitizeFileName("The Matrix", "1080P", "https://cdn.example/matrix.mkv"), taken);
    taken.push_back(name1);
    const std::string name2 = uniqueFileName(
        sanitizeFileName("The Matrix", "1080P", "https://cdn.example/matrix2.mkv"), taken);
    taken.push_back(name2);
    CHECK_EQ_STR(name1, "The Matrix 1080P.mkv");
    CHECK_EQ_STR(name2, "The Matrix 1080P (2).mkv");

    DownloadEntry e = makeEntry("q", DownloadState::Done);
    e.bytesTotal = 1744830464LL;
    const std::string line = downloadProgressText(e);
    CHECK(line.find("Done") == 0);
    CHECK(line.find("1.6 GB") != std::string::npos);
}

int main() {
    applog::setSink([](const std::string&) {});
    testStateLabels();
    testExtensionHints();
    testSanitize();
    testUniqueNames();
    testFormatBytes();
    testProgressText();
    testIndexJson();
    testFileNamePipeline();
    applog::setSink(nullptr);
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
