// Host unit tests for One Pace arc progress (switch/source/core/arcprogress.*).
// Built with MSVC via run_host_tests.cmd. No SDL, no libnx, no libcurl.
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/arcprogress.h"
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

static Episode ep(int season, int episode, const char* name) {
    Episode e;
    e.season = season;
    e.episode = episode;
    e.name = name;
    return e;
}

static const char* kPath = "build_host/arcs_test.json";
static const char* kTmp = "build_host/arcs_test.json.tmp";
static const char* kBad = "build_host/arcs_bad.json";
static const char* kMissing = "build_host/arcs_missing.json";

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

static void cleanFiles() {
    std::remove(kPath);
    std::remove(kTmp);
    std::remove(kBad);
    std::remove(kMissing);
}

static void testEpisodeKey() {
    std::printf("[test] episode key check\n");
    CHECK(isOnePaceEpisodeKey("pp_onepace:1:12"));
    CHECK(isOnePaceEpisodeKey("pp_onepacee:0:1"));
    CHECK(isOnePaceEpisodeKey("pp_muhnpace:3:4"));
    CHECK(!isOnePaceEpisodeKey("tt0944947:1:2"));
    CHECK(!isOnePaceEpisodeKey("pp_onepace"));
    CHECK(!isOnePaceEpisodeKey(""));
}

static void testStoreMemory() {
    std::printf("[test] finished store memory\n");
    FinishedEpisodesStore s;
    CHECK_EQ_INT(s.size(), 0);
    CHECK(!s.contains("pp_onepace:1:1"));
    CHECK(s.mark("pp_onepace:1:1"));
    CHECK(s.mark("pp_onepace:1:2"));
    CHECK(!s.mark("pp_onepace:1:1"));  // already stored
    CHECK(!s.mark(""));                 // empty key ignored
    CHECK_EQ_INT(s.size(), 2);
    CHECK(s.contains("pp_onepace:1:1"));
    CHECK(s.contains("pp_onepace:1:2"));
    CHECK(!s.contains("pp_onepace:1:3"));
    CHECK_EQ_STR(s.keys()[0], "pp_onepace:1:1");

    // Cap: 4005 keys -> the 4000 newest stay, the 5 oldest are dropped.
    FinishedEpisodesStore big;
    for (int i = 0; i < 4005; ++i) big.mark("pp_onepace:1:" + std::to_string(i + 1));
    CHECK_EQ_INT(big.size(), 4000);
    CHECK(!big.contains("pp_onepace:1:1"));
    CHECK(!big.contains("pp_onepace:1:5"));
    CHECK(big.contains("pp_onepace:1:6"));
    CHECK(big.contains("pp_onepace:1:4005"));
}

static void testStoreFile() {
    std::printf("[test] finished store file\n");
    cleanFiles();

    FinishedEpisodesStore empty;
    CHECK(!empty.load(kMissing));  // missing file: empty, false
    CHECK_EQ_INT(empty.size(), 0);
    CHECK(!empty.load(""));
    CHECK(!empty.save(""));

    FinishedEpisodesStore s;
    s.mark("pp_onepace:1:1");
    s.mark("pp_onepace:1:2");
    s.mark("pp_onepacee:2:1");
    CHECK(s.save(kPath));
    CHECK(readText(kTmp).empty());  // temp file renamed away
    const std::string raw = readText(kPath);
    CHECK(raw.find("\"version\"") != std::string::npos);
    CHECK(raw.find("\"finished\"") != std::string::npos);
    CHECK(raw.find("pp_onepace:1:1") != std::string::npos);

    FinishedEpisodesStore loaded;
    CHECK(loaded.load(kPath));
    CHECK_EQ_INT(loaded.size(), 3);
    CHECK(loaded.contains("pp_onepace:1:1"));
    CHECK(loaded.contains("pp_onepace:1:2"));
    CHECK(loaded.contains("pp_onepacee:2:1"));

    // Saving again replaces the existing file (also on Windows).
    loaded.mark("pp_onepace:3:1");
    CHECK(loaded.save(kPath));
    CHECK(readText(kTmp).empty());
    FinishedEpisodesStore again;
    CHECK(again.load(kPath));
    CHECK_EQ_INT(again.size(), 4);
    CHECK(again.contains("pp_onepace:3:1"));

    // Bad content and bad shapes leave the store empty.
    CHECK(writeText(kBad, "{ not json"));
    FinishedEpisodesStore bad;
    CHECK(bad.mark("pp_onepace:9:9"));
    CHECK(!bad.load(kBad));
    CHECK_EQ_INT(bad.size(), 0);
    CHECK(writeText(kBad, "[1,2,3]"));
    CHECK(!bad.load(kBad));
    CHECK(writeText(kBad, "{\"version\":1}"));
    CHECK(!bad.load(kBad));

    // Mixed list: non-strings and blanks are skipped, duplicates are kept once, trimmed.
    CHECK(writeText(kBad,
                    "{\"version\":1,\"finished\":[\"pp_onepace:1:1\", 42, \"\", \" pp_onepace:1:2 \","
                    "\"pp_onepace:1:1\", null]}"));
    CHECK(bad.load(kBad));
    CHECK_EQ_INT(bad.size(), 2);
    CHECK(bad.contains("pp_onepace:1:1"));
    CHECK(bad.contains("pp_onepace:1:2"));

    // Oversized file keeps the 4000 newest entries.
    std::string big = "{\"version\":1,\"finished\":[";
    for (int i = 0; i < 4005; ++i) {
        if (i) big += ",";
        big += "\"pp_onepace:1:" + std::to_string(i + 1) + "\"";
    }
    big += "]}";
    CHECK(writeText(kBad, big));
    FinishedEpisodesStore capped;
    CHECK(capped.load(kBad));
    CHECK_EQ_INT(capped.size(), 4000);
    CHECK(!capped.contains("pp_onepace:1:5"));
    CHECK(capped.contains("pp_onepace:1:6"));
    CHECK(capped.contains("pp_onepace:1:4005"));

    // Saving to an impossible path fails cleanly.
    CHECK(!capped.save("build_host/no_such_dir/arcs.json"));
    cleanFiles();
}

static void testArcProgress() {
    std::printf("[test] arc progress\n");
    // Three seasons (arcs) with shuffled input; seasons carry arc names.
    const std::vector<Episode> eps = {
        ep(2, 2, "s2e2"), ep(1, 2, "s1e2"), ep(3, 1, "s3e1"), ep(1, 1, "s1e1"), ep(2, 1, "s2e1"),
    };
    const std::vector<std::pair<int, std::string>> names = {{1, "Romance Dawn"}, {2, "Orange Town"}};

    FinishedEpisodesStore finished;
    auto arcs = arcProgressFor("pp_onepace", eps, names, finished);
    CHECK_EQ_INT(arcs.size(), 3);
    if (arcs.size() == 3) {
        CHECK_EQ_INT(arcs[0].season, 1);
        CHECK_EQ_STR(arcs[0].name, "Romance Dawn");
        CHECK_EQ_INT(arcs[0].episodeCount, 2);
        CHECK_EQ_INT(arcs[0].finishedCount, 0);
        CHECK(!arcs[0].finished);
        CHECK_EQ_INT(arcs[1].season, 2);
        CHECK_EQ_STR(arcs[1].name, "Orange Town");
        CHECK_EQ_INT(arcs[1].episodeCount, 2);
        CHECK_EQ_INT(arcs[2].season, 3);
        CHECK_EQ_STR(arcs[2].name, "Season 3");  // no name for season 3
        CHECK_EQ_INT(arcs[2].episodeCount, 1);
    }

    // Part of an arc finished: count moves, arc is not finished yet.
    finished.mark("pp_onepace:1:1");
    arcs = arcProgressFor("pp_onepace", eps, names, finished);
    CHECK_EQ_INT(arcs[0].finishedCount, 1);
    CHECK(!arcs[0].finished);

    // All episodes of an arc finished: the arc is finished. Keys of other series do not count.
    finished.mark("pp_onepace:1:2");
    finished.mark("pp_onepacee:2:1");
    finished.mark("pp_onepacee:2:2");
    arcs = arcProgressFor("pp_onepace", eps, names, finished);
    CHECK_EQ_INT(arcs[0].finishedCount, 2);
    CHECK(arcs[0].finished);
    CHECK_EQ_INT(arcs[1].finishedCount, 0);
    CHECK(!arcs[1].finished);
    CHECK(!arcs[2].finished);
    // Another One Pace id has its own keys: its season 2 (both episodes marked) is finished,
    // its season 1 (no pp_onepacee keys) is not.
    arcs = arcProgressFor("pp_onepacee", eps, names, finished);
    CHECK_EQ_INT(arcs[1].finishedCount, 2);
    CHECK(arcs[1].finished);
    CHECK_EQ_INT(arcs[0].finishedCount, 0);
    CHECK(!arcs[0].finished);

    // Specials (season 0) come first and use the add-on's name or "Specials".
    const std::vector<Episode> withSpecials = {ep(1, 1, "s1e1"), ep(0, 1, "sp1"), ep(0, 2, "sp2")};
    auto sp = arcProgressFor("pp_onepace", withSpecials, {}, finished);
    CHECK_EQ_INT(sp.size(), 2);
    if (sp.size() == 2) {
        CHECK_EQ_INT(sp[0].season, 0);
        CHECK_EQ_STR(sp[0].name, "Specials");
        CHECK_EQ_INT(sp[0].episodeCount, 2);
        CHECK_EQ_INT(sp[1].season, 1);
        CHECK_EQ_STR(sp[1].name, "Season 1");
    }
    auto named = arcProgressFor("pp_x", withSpecials, {{0, "Fan Letter"}}, finished);
    if (named.size() == 2) CHECK_EQ_STR(named[0].name, "Fan Letter");

    // Empty episode list: no arcs.
    CHECK(arcProgressFor("pp_onepace", {}, names, finished).empty());
}

static void testArcEndAndNext() {
    std::printf("[test] arc end and next arc\n");
    // Shuffled list across three arcs; specials included.
    const std::vector<Episode> eps = {
        ep(2, 1, "s2e1"), ep(0, 1, "sp1"), ep(1, 2, "s1e2"), ep(3, 3, "s3e3"), ep(1, 1, "s1e1"),
        ep(2, 2, "s2e2"), ep(3, 1, "s3e1"), ep(3, 2, "s3e2"),
    };

    // Arc ends: the highest episode number of the season.
    CHECK(!isArcEnd(eps, 1, 1));
    CHECK(isArcEnd(eps, 1, 2));
    CHECK(isArcEnd(eps, 2, 2));
    CHECK(isArcEnd(eps, 3, 3));
    CHECK(isArcEnd(eps, 0, 1));  // the only specials episode ends the Specials arc
    CHECK(!isArcEnd(eps, 0, 2));  // episode not in the arc
    CHECK(!isArcEnd(eps, 1, 3));  // episode not in the arc
    CHECK(!isArcEnd(eps, 9, 1));  // unknown season
    CHECK(!isArcEnd({}, 1, 1));

    // Next arc: the first episode (lowest number) of the next season.
    const Episode* next = nextArcFirstEpisode(eps, 1);
    CHECK(next != nullptr);
    if (next) {
        CHECK_EQ_INT(next->season, 2);
        CHECK_EQ_INT(next->episode, 1);
        CHECK_EQ_STR(next->name, "s2e1");
    }
    next = nextArcFirstEpisode(eps, 2);
    CHECK(next != nullptr);
    if (next) {
        CHECK_EQ_INT(next->season, 3);
        CHECK_EQ_INT(next->episode, 1);
    }
    next = nextArcFirstEpisode(eps, 0);
    CHECK(next != nullptr);
    if (next) {
        CHECK_EQ_INT(next->season, 1);
        CHECK_EQ_INT(next->episode, 1);
    }
    // Last season: no next arc.
    CHECK(nextArcFirstEpisode(eps, 3) == nullptr);
    // Empty list: no next arc.
    CHECK(nextArcFirstEpisode({}, 1) == nullptr);

    // Only specials and one season: specials' next arc is season 1; season 1 is the last.
    const std::vector<Episode> sp = {ep(0, 1, "sp1"), ep(1, 1, "s1e1")};
    CHECK(isArcEnd(sp, 0, 1));
    next = nextArcFirstEpisode(sp, 0);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_INT(next->season, 1);
    CHECK(nextArcFirstEpisode(sp, 1) == nullptr);
}

static void testUnwatch() {
    std::printf("[test] unwatch marks and arcs\n");
    FinishedEpisodesStore s;
    s.mark("pp_onepace:1:1");
    s.mark("pp_onepace:1:2");
    s.mark("pp_onepace:2:1");
    s.mark("pp_onepace:10:1");
    s.mark("pp_onepacee:1:1");

    // Unmark one key: only an existing key is removed, once.
    CHECK(s.unmark("pp_onepace:1:1"));
    CHECK(!s.unmark("pp_onepace:1:1"));
    CHECK(!s.unmark("pp_onepace:9:9"));
    CHECK(!s.unmark(""));
    CHECK(!s.contains("pp_onepace:1:1"));
    CHECK(s.contains("pp_onepace:1:2"));
    CHECK_EQ_INT(s.size(), 4);

    // A key can be marked again after unmarking (watched again), then unmarked again.
    CHECK(s.mark("pp_onepace:1:1"));
    CHECK(s.contains("pp_onepace:1:1"));
    CHECK(s.unmark("pp_onepace:1:1"));
    CHECK_EQ_INT(s.size(), 4);

    // Unmark a whole arc: only that series and season lose keys (season 1 does not touch
    // season 10, and another One Pace title keeps its keys).
    CHECK_EQ_INT(s.unmarkSeason("pp_onepace", 1), 1);  // pp_onepace:1:2
    CHECK(!s.contains("pp_onepace:1:2"));
    CHECK(s.contains("pp_onepace:2:1"));
    CHECK(s.contains("pp_onepace:10:1"));
    CHECK(s.contains("pp_onepacee:1:1"));
    CHECK_EQ_INT(s.unmarkSeason("pp_onepace", 1), 0);
    CHECK_EQ_INT(s.unmarkSeason("pp_onepace", 10), 1);
    CHECK(!s.contains("pp_onepace:10:1"));
    CHECK(s.contains("pp_onepace:2:1"));
    CHECK_EQ_INT(s.unmarkSeason("", 1), 0);
    CHECK_EQ_INT(s.unmarkSeason("pp_onepace", 2), 1);
    CHECK_EQ_INT(s.size(), 1);
    CHECK(s.contains("pp_onepacee:1:1"));
    CHECK_EQ_INT(s.unmarkSeason("pp_onepacee", 1), 1);
    CHECK_EQ_INT(s.size(), 0);

    // Arc progress after unwatching: the arc is no longer finished; marking every episode
    // of the arc again makes it finished again.
    const std::vector<Episode> eps = {ep(1, 1, "s1e1"), ep(1, 2, "s1e2"), ep(2, 1, "s2e1")};
    const std::vector<std::pair<int, std::string>> names = {{1, "Romance Dawn"}, {2, "Orange Town"}};
    FinishedEpisodesStore st;
    st.mark("pp_onepace:1:1");
    st.mark("pp_onepace:1:2");
    auto arcs = arcProgressFor("pp_onepace", eps, names, st);
    CHECK(arcs.size() == 2 && arcs[0].finished);
    CHECK_EQ_INT(st.unmarkSeason("pp_onepace", 1), 2);
    arcs = arcProgressFor("pp_onepace", eps, names, st);
    if (arcs.size() == 2) {
        CHECK(!arcs[0].finished);
        CHECK_EQ_INT(arcs[0].finishedCount, 0);
    }
    for (int i = 1; i <= 2; ++i) st.mark("pp_onepace:1:" + std::to_string(i));
    arcs = arcProgressFor("pp_onepace", eps, names, st);
    if (arcs.size() == 2) {
        CHECK(arcs[0].finished);
        CHECK_EQ_INT(arcs[0].finishedCount, 2);
    }

    // Unwatching survives the JSON round trip.
    cleanFiles();
    CHECK(st.save(kPath));
    FinishedEpisodesStore reloaded;
    CHECK(reloaded.load(kPath));
    CHECK_EQ_INT(reloaded.size(), 2);
    CHECK_EQ_INT(reloaded.unmarkSeason("pp_onepace", 1), 2);
    CHECK_EQ_INT(reloaded.size(), 0);
    cleanFiles();
}

static void testArcNames() {
    std::printf("[test] arc names\n");
    CHECK_EQ_STR(arcSeasonLabel(0), "Specials");
    CHECK_EQ_STR(arcSeasonLabel(-1), "Specials");
    CHECK_EQ_STR(arcSeasonLabel(1), "Season 1");
    CHECK_EQ_STR(arcSeasonLabel(12), "Season 12");
    const std::vector<std::pair<int, std::string>> names = {{1, "Romance Dawn"}, {2, ""}, {3, "Orange Town"}};
    CHECK_EQ_STR(arcName(names, 1), "Romance Dawn");
    CHECK_EQ_STR(arcName(names, 2), "Season 2");  // empty name falls back
    CHECK_EQ_STR(arcName(names, 3), "Orange Town");
    CHECK_EQ_STR(arcName(names, 4), "Season 4");
    CHECK_EQ_STR(arcName(names, 0), "Specials");
    CHECK_EQ_STR(arcName({}, 5), "Season 5");
}

static void testLogging() {
    std::printf("[test] logging\n");
    std::vector<std::string> lines;
    applog::setSink([&lines](const std::string& line) { lines.push_back(line); });
    cleanFiles();
    FinishedEpisodesStore s;
    s.mark("pp_onepace:1:1");
    CHECK(s.save(kPath));
    FinishedEpisodesStore loaded;
    CHECK(loaded.load(kPath));
    CHECK(!loaded.load(kMissing));
    applog::setSink(nullptr);
    cleanFiles();

    bool sawSaved = false, sawLoaded = false, sawMissing = false;
    for (const std::string& line : lines) {
        if (line.find("[INFO] arcs: saved 1 finished episodes") != std::string::npos) sawSaved = true;
        if (line.find("[INFO] arcs: loaded 1 finished episodes") != std::string::npos) sawLoaded = true;
        if (line.find("[INFO] arcs: no finished episodes at") != std::string::npos) sawMissing = true;
    }
    CHECK(sawSaved);
    CHECK(sawLoaded);
    CHECK(sawMissing);
}

int main() {
    cleanFiles();
    testEpisodeKey();
    testStoreMemory();
    testStoreFile();
    testArcProgress();
    testArcEndAndNext();
    testUnwatch();
    testArcNames();
    testLogging();
    cleanFiles();
    std::printf("test_arcprogress: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
