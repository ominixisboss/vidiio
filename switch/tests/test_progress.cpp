// Host unit tests for the Switch watch-progress store (switch/source/core/progress.*).
// Standalone program built by run_progress_test.cmd; no SDL, libnx or libcurl.
#include <cstdio>
#include <string>
#include <vector>

#include "core/log.h"
#include "core/progress.h"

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

#define CHECK_NEAR(actual, expected)                                             \
    do {                                                                         \
        ++g_checks;                                                              \
        const double a_ = (actual);                                              \
        const double e_ = (expected);                                            \
        const double d_ = a_ - e_;                                               \
        if (d_ > 1e-6 || d_ < -1e-6) {                                           \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got: %.6f, expected: %.6f\n",       \
                        __FILE__, __LINE__, #actual, a_, e_);                    \
        }                                                                        \
    } while (0)

static const char* kPath = "build_host/progress_test.json";
static const char* kTmp = "build_host/progress_test.json.tmp";
static const char* kCorrupt = "build_host/progress_corrupt.json";
static const char* kMissing = "build_host/progress_missing.json";

static void cleanFiles() {
    std::remove(kPath);
    std::remove(kTmp);
    std::remove(kCorrupt);
    std::remove(kMissing);
}

static bool writeText(const std::string& path, const std::string& text) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t n = std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return n == text.size();
}

static std::string readText(const std::string& path) {
    std::string out;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

// ---------------------------------------------------------------------------------------------
static void testEpisodeKey() {
    std::printf("[test] episode key\n");
    CHECK_EQ_STR(ProgressStore::episodeKey("tt0944947", 1, 2), "tt0944947:1:2");
    CHECK_EQ_STR(ProgressStore::episodeKey("tt0903747", 5, 16), "tt0903747:5:16");
    CHECK_EQ_STR(ProgressStore::episodeKey("tt0903747", 0, 1), "tt0903747:0:1");
}

static void testMissingAndCorrupt() {
    std::printf("[test] missing and corrupt files\n");
    std::remove(kMissing);

    ProgressStore store;
    CHECK(!store.load(kMissing));
    CHECK_EQ_INT(store.size(), 0);
    CHECK_EQ_INT(store.recent(10).size(), 0);
    CHECK_NEAR(store.resumePosition("tt0816692"), 0.0);
    CHECK(store.get("tt0816692") == nullptr);

    // Unreadable file content: still empty, load reports false, no exception.
    CHECK(writeText(kCorrupt, "{ this is not json"));
    ProgressStore bad;
    CHECK(!bad.load(kCorrupt));
    CHECK_EQ_INT(bad.size(), 0);
    CHECK_NEAR(bad.resumePosition("tt0816692"), 0.0);

    // Valid JSON but not the expected shape.
    CHECK(writeText(kCorrupt, "[1, 2, 3]"));
    CHECK(!bad.load(kCorrupt));
    CHECK_EQ_INT(bad.size(), 0);
    CHECK(writeText(kCorrupt, "{\"version\": 1}"));
    CHECK(!bad.load(kCorrupt));
    CHECK_EQ_INT(bad.size(), 0);
}

static void testUpdateRules() {
    std::printf("[test] update thresholds\n");
    ProgressStore store;

    // First save: a movie 60 s into a 6000 s film.
    store.update("tt0816692", "Interstellar", 60.0, 6000.0, 1000);
    CHECK_EQ_INT(store.size(), 1);
    const ProgressEntry* e = store.get("tt0816692");
    CHECK(e != nullptr);
    if (e) {
        CHECK_EQ_STR(e->key, "tt0816692");
        CHECK_EQ_STR(e->title, "Interstellar");
        CHECK_NEAR(e->positionSec, 60.0);
        CHECK_NEAR(e->durationSec, 6000.0);
        CHECK_EQ_INT(e->updatedAt, 1000);
    }
    CHECK_NEAR(store.resumePosition("tt0816692"), 60.0);

    // Position under 30 s is ignored and does not create an entry.
    store.update("tt9999999", "Short Start", 29.5, 3600.0, 1001);
    CHECK(store.get("tt9999999") == nullptr);
    CHECK_EQ_INT(store.size(), 1);

    // A restart under 30 s leaves an existing entry exactly as it was (Android returns early).
    store.update("tt0816692", "Interstellar", 5.0, 6000.0, 1002);
    e = store.get("tt0816692");
    CHECK(e != nullptr);
    if (e) {
        CHECK_NEAR(e->positionSec, 60.0);
        CHECK_EQ_INT(e->updatedAt, 1000);
    }

    // Duration <= 0, negative and NaN values are ignored.
    store.update("tt0000001", "Bad Duration", 100.0, 0.0, 1003);
    store.update("tt0000001", "Bad Duration", 100.0, -10.0, 1003);
    store.update("tt0000001", "Negative", -50.0, 3600.0, 1003);
    store.update("", "No Key", 100.0, 3600.0, 1003);
    CHECK_EQ_INT(store.size(), 1);

    // Normal update moves the saved position and timestamp forward.
    store.update("tt0816692", "Interstellar", 120.0, 6000.0, 1010);
    e = store.get("tt0816692");
    CHECK(e != nullptr);
    if (e) {
        CHECK_NEAR(e->positionSec, 120.0);
        CHECK_EQ_INT(e->updatedAt, 1010);
    }
    // An empty title keeps the stored title.
    store.update("tt0816692", "", 180.0, 6000.0, 1020);
    e = store.get("tt0816692");
    CHECK(e != nullptr);
    if (e) {
        CHECK_EQ_STR(e->title, "Interstellar");
        CHECK_NEAR(e->positionSec, 180.0);
    }

    // 92% exactly is kept; anything above 92% removes the entry.
    store.update("tt0000002", "Edge Kept", 920.0, 1000.0, 1030);
    CHECK(store.get("tt0000002") != nullptr);
    store.update("tt0000003", "Edge Gone", 921.0, 1000.0, 1031);
    CHECK(store.get("tt0000003") == nullptr);
    store.update("tt0816692", "Interstellar", 5521.0, 6000.0, 1040);  // 0.92017
    CHECK(store.get("tt0816692") == nullptr);
    CHECK_NEAR(store.resumePosition("tt0816692"), 0.0);

    // A finished title that was never saved stays absent.
    store.update("tt0000004", "Never Saved Finished", 990.0, 1000.0, 1050);
    CHECK(store.get("tt0000004") == nullptr);
    CHECK_EQ_INT(store.size(), 1);  // only tt0000002

    // Removing an entry directly.
    store.remove("tt0000002");
    CHECK(store.get("tt0000002") == nullptr);
    CHECK_EQ_INT(store.size(), 0);
    store.remove("tt0000002");  // removing a missing key is harmless
}

static void testResumePosition() {
    std::printf("[test] resume position\n");
    ProgressStore store;

    // 300 s into a 2 hour film: resumes at 300 s.
    store.update("tt1000001", "Normal", 300.0, 7200.0, 2000);
    CHECK_NEAR(store.resumePosition("tt1000001"), 300.0);

    // Unknown key -> 0.
    CHECK_NEAR(store.resumePosition("tt4040404"), 0.0);

    // Saved point within 60 s of the end: saved (90% < 92%) but resumes from the start.
    store.update("tt1000002", "Near End", 450.0, 500.0, 2001);
    CHECK(store.get("tt1000002") != nullptr);
    CHECK_NEAR(store.resumePosition("tt1000002"), 0.0);

    // Exactly 60 s before the end counts as near end (Android uses >= duration - 60 s).
    store.update("tt1000003", "Sixty Left", 440.0, 500.0, 2002);
    CHECK_NEAR(store.resumePosition("tt1000003"), 0.0);

    // 61 s before the end still resumes.
    store.update("tt1000004", "SixtyOne Left", 439.0, 500.0, 2003);
    CHECK_NEAR(store.resumePosition("tt1000004"), 439.0);

    // An entry loaded from a file with a position under 30 s does not resume.
    ProgressStore loaded;
    CHECK(writeText(kCorrupt,
                    "{\"version\":1,\"entries\":["
                    "{\"key\":\"tt1000005\",\"title\":\"Tiny\",\"positionSec\":12.0,"
                    "\"durationSec\":3600.0,\"updatedAt\":2004}]}"));
    CHECK(loaded.load(kCorrupt));
    CHECK_NEAR(loaded.resumePosition("tt1000005"), 0.0);
    std::remove(kCorrupt);
}

static void testRecentOrderingAndCap() {
    std::printf("[test] recent ordering and entry cap\n");
    ProgressStore store;
    store.update("tt2000001", "Oldest", 100.0, 3600.0, 100);
    store.update("tt2000002", "Middle", 100.0, 3600.0, 200);
    store.update("tt2000003", "Newest", 100.0, 3600.0, 300);

    auto recent = store.recent(10);
    CHECK_EQ_INT(recent.size(), 3);
    if (recent.size() == 3) {
        CHECK_EQ_STR(recent[0].key, "tt2000003");
        CHECK_EQ_STR(recent[1].key, "tt2000002");
        CHECK_EQ_STR(recent[2].key, "tt2000001");
    }
    auto top2 = store.recent(2);
    CHECK_EQ_INT(top2.size(), 2);
    if (top2.size() == 2) {
        CHECK_EQ_STR(top2[0].key, "tt2000003");
        CHECK_EQ_STR(top2[1].key, "tt2000002");
    }
    CHECK_EQ_INT(store.recent(0).size(), 0);

    // Updating an old entry moves it to the front.
    store.update("tt2000001", "Oldest", 500.0, 3600.0, 400);
    recent = store.recent(10);
    CHECK_EQ_INT(recent.size(), 3);
    if (recent.size() == 3) {
        CHECK_EQ_STR(recent[0].key, "tt2000001");
        CHECK_NEAR(recent[0].positionSec, 500.0);
        CHECK_EQ_STR(recent[1].key, "tt2000003");
        CHECK_EQ_STR(recent[2].key, "tt2000002");
    }

    // Cap: 205 entries -> the 200 newest are kept, the 5 oldest are dropped.
    ProgressStore big;
    for (int i = 0; i < 205; ++i) {
        const std::string key = "tt3" + std::to_string(100000 + i);
        big.update(key, "Title", 120.0, 3600.0, 5000 + i);
    }
    CHECK_EQ_INT(big.size(), 200);
    CHECK(big.get("tt3100000") == nullptr);
    CHECK(big.get("tt3100004") == nullptr);
    CHECK(big.get("tt3100005") != nullptr);
    CHECK(big.get("tt3100204") != nullptr);
    auto all = big.recent(1000);
    CHECK_EQ_INT(all.size(), 200);
    if (all.size() == 200) {
        CHECK_EQ_STR(all.front().key, "tt3100204");
        CHECK_EQ_STR(all.back().key, "tt3100005");
        for (size_t i = 1; i < all.size(); ++i) {
            CHECK(all[i - 1].updatedAt >= all[i].updatedAt);
        }
    }
}

static void testSaveLoadRoundTrip() {
    std::printf("[test] save and load round trip\n");
    cleanFiles();

    ProgressStore store;
    store.update("tt0816692", "Interstellar", 123.5, 10140.0, 1766500000);
    store.update("tt0944947:1:2", "Amélie", 600.0, 3600.0, 1766500100);
    store.update("tt0944947:1:1", "Pilot", 900.0, 3600.0, 1766500050);

    CHECK(store.save(kPath));
    CHECK(readText(kTmp).empty());             // the temp file was renamed away
    const std::string raw = readText(kPath);
    CHECK(raw.find("\"version\"") != std::string::npos);
    CHECK(raw.find("Interstellar") != std::string::npos);
    CHECK(raw.find("Amélie") != std::string::npos);

    ProgressStore loaded;
    CHECK(loaded.load(kPath));
    CHECK_EQ_INT(loaded.size(), 3);
    CHECK_NEAR(loaded.resumePosition("tt0816692"), 123.5);
    CHECK_NEAR(loaded.resumePosition("tt0944947:1:2"), 600.0);
    CHECK_NEAR(loaded.resumePosition("tt0944947:1:1"), 900.0);
    const ProgressEntry* e = loaded.get("tt0944947:1:2");
    CHECK(e != nullptr);
    if (e) {
        CHECK_EQ_STR(e->title, "Amélie");
        CHECK_NEAR(e->durationSec, 3600.0);
        CHECK_EQ_INT(e->updatedAt, 1766500100);
    }
    auto recent = loaded.recent(10);
    CHECK_EQ_INT(recent.size(), 3);
    if (recent.size() == 3) {
        CHECK_EQ_STR(recent[0].key, "tt0944947:1:2");
        CHECK_EQ_STR(recent[1].key, "tt0944947:1:1");
        CHECK_EQ_STR(recent[2].key, "tt0816692");
    }

    // Saving again replaces the existing file (also on Windows, where rename() cannot replace).
    loaded.update("tt0816692", "Interstellar", 200.0, 10140.0, 1766500200);
    CHECK(loaded.save(kPath));
    CHECK(readText(kTmp).empty());
    ProgressStore again;
    CHECK(again.load(kPath));
    CHECK_EQ_INT(again.size(), 3);
    CHECK_NEAR(again.resumePosition("tt0816692"), 200.0);

    // Saving to an impossible path fails cleanly and leaves the store untouched.
    const std::string badPath = "build_host/no_such_dir/progress.json";
    CHECK(!again.save(badPath));
    CHECK_EQ_INT(again.size(), 3);

    // Saving an empty store writes a valid file that loads back empty.
    ProgressStore empty;
    CHECK(empty.save(kCorrupt));
    ProgressStore emptyLoaded;
    CHECK(emptyLoaded.load(kCorrupt));
    CHECK_EQ_INT(emptyLoaded.size(), 0);

    cleanFiles();
}

static void testLoadFiltersAndDedupes() {
    std::printf("[test] load filtering, dedupe and cap\n");

    // Mixed valid/invalid rows; rows are in random order; the newer duplicate wins.
    const std::string mixed =
        "{\"version\":1,\"entries\":["
        "{\"key\":\"tt5000001\",\"title\":\"Good Old\",\"positionSec\":100.0,\"durationSec\":3600.0,\"updatedAt\":10},"
        "{\"key\":\"\",\"title\":\"No Key\",\"positionSec\":100.0,\"durationSec\":3600.0,\"updatedAt\":20},"
        "{\"title\":\"Missing Key\",\"positionSec\":100.0,\"durationSec\":3600.0,\"updatedAt\":21},"
        "{\"key\":\"tt5000002\",\"positionSec\":\"oops\",\"durationSec\":3600.0,\"updatedAt\":22},"
        "{\"key\":\"tt5000003\",\"positionSec\":100.0,\"durationSec\":0.0,\"updatedAt\":23},"
        "{\"key\":\"tt5000004\",\"positionSec\":-5.0,\"durationSec\":3600.0,\"updatedAt\":24},"
        "{\"key\":\"tt5000005\",\"title\":\"Finished\",\"positionSec\":950.0,\"durationSec\":1000.0,\"updatedAt\":25},"
        "{\"key\":\"tt5000006\",\"title\":\"Good New\",\"positionSec\":200.0,\"durationSec\":3600.0,\"updatedAt\":30},"
        "{\"key\":\"tt5000001\",\"title\":\"Good Old\",\"positionSec\":150.0,\"durationSec\":3600.0,\"updatedAt\":40},"
        "42,"
        "{\"key\":\"tt5000007\",\"title\":\"No Time\",\"positionSec\":300.0,\"durationSec\":3600.0}"
        "]}";
    CHECK(writeText(kCorrupt, mixed));
    ProgressStore store;
    CHECK(store.load(kCorrupt));
    CHECK_EQ_INT(store.size(), 3);
    CHECK(store.get("tt5000002") == nullptr);
    CHECK(store.get("tt5000003") == nullptr);
    CHECK(store.get("tt5000004") == nullptr);
    CHECK(store.get("tt5000005") == nullptr);
    const ProgressEntry* old = store.get("tt5000001");
    CHECK(old != nullptr);
    if (old) {
        CHECK_NEAR(old->positionSec, 150.0);  // newer duplicate won
        CHECK_EQ_INT(old->updatedAt, 40);
    }
    const ProgressEntry* noTime = store.get("tt5000007");
    CHECK(noTime != nullptr);
    if (noTime) CHECK_EQ_INT(noTime->updatedAt, 0);
    auto recent = store.recent(10);
    if (recent.size() == 3) {
        CHECK_EQ_STR(recent[0].key, "tt5000001");
        CHECK_EQ_STR(recent[1].key, "tt5000006");
        CHECK_EQ_STR(recent[2].key, "tt5000007");
    }
    std::remove(kCorrupt);

    // An oversized file keeps the 200 newest entries.
    std::string big = "{\"version\":1,\"entries\":[";
    for (int i = 0; i < 205; ++i) {
        if (i) big += ",";
        big += "{\"key\":\"tt6" + std::to_string(100000 + i) + "\",\"title\":\"T\",\"positionSec\":100.0,";
        big += "\"durationSec\":3600.0,\"updatedAt\":" + std::to_string(9000 + i) + "}";
    }
    big += "]}";
    CHECK(writeText(kCorrupt, big));
    ProgressStore capped;
    CHECK(capped.load(kCorrupt));
    CHECK_EQ_INT(capped.size(), 200);
    CHECK(capped.get("tt6100000") == nullptr);
    CHECK(capped.get("tt6100004") == nullptr);
    CHECK(capped.get("tt6100005") != nullptr);
    CHECK(capped.get("tt6100204") != nullptr);
    std::remove(kCorrupt);
}

static void testLogging() {
    std::printf("[test] logging\n");
    std::vector<std::string> lines;
    applog::setSink([&lines](const std::string& line) { lines.push_back(line); });

    ProgressStore store;
    store.update("tt7000001", "Logged Film", 60.0, 3600.0, 500);
    store.update("tt7000001", "Logged Film", 120.0, 3600.0, 510);  // plain update: no extra line
    store.update("tt7000001", "Logged Film", 3500.0, 3600.0, 520);  // finished: removed
    store.update("tt7000002", "Kept Film", 60.0, 3600.0, 530);
    CHECK(store.save(kPath));
    ProgressStore loaded;
    CHECK(loaded.load(kPath));
    CHECK(!loaded.load(kMissing));
    applog::setSink(nullptr);
    cleanFiles();

    bool sawStarted = false;
    bool sawFinished = false;
    bool sawSaved = false;
    bool sawLoaded = false;
    bool sawMissing = false;
    for (const std::string& line : lines) {
        if (line.find("[INFO] progress: started tracking \"Logged Film\" at 60 s of 3600 s") != std::string::npos)
            sawStarted = true;
        if (line.find("[INFO] progress: finished, removed \"Logged Film\"") != std::string::npos)
            sawFinished = true;
        if (line.find("[INFO] progress: saved 1 entries") != std::string::npos) sawSaved = true;
        if (line.find("[INFO] progress: loaded 1 entries") != std::string::npos) sawLoaded = true;
        if (line.find("[INFO] progress: no saved progress at") != std::string::npos) sawMissing = true;
    }
    CHECK(sawStarted);
    CHECK(sawFinished);
    CHECK(sawSaved);
    CHECK(sawLoaded);
    CHECK(sawMissing);

    int startedCount = 0;
    for (const std::string& line : lines) {
        if (line.find("started tracking \"Logged Film\"") != std::string::npos) ++startedCount;
    }
    CHECK_EQ_INT(startedCount, 1);  // the middle update did not log again
}

int main() {
    cleanFiles();
    testEpisodeKey();
    testMissingAndCorrupt();
    testUpdateRules();
    testResumePosition();
    testRecentOrderingAndCap();
    testSaveLoadRoundTrip();
    testLoadFiltersAndDedupes();
    testLogging();
    cleanFiles();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
