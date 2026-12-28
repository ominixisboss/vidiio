// Host unit tests for the One Piece watch guide table (switch/source/core/watchguide.*).
// Built with MSVC via run_host_tests.cmd. No SDL, no libnx, no libcurl.
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "core/watchguide.h"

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

static void testTable() {
    std::printf("[test] arc table\n");
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    CHECK_EQ_INT(watchGuideArcCount(), 33);
    CHECK_EQ_INT(arcs.size(), 33);
    if (arcs.size() != 33) return;

    // Story order: numbers 1..33, every arc has a name and a saga, every range is valid
    // and the ranges move forward through the anime.
    bool numbering = true, names = true, ranges = true, forward = true;
    for (size_t i = 0; i < arcs.size(); ++i) {
        if (arcs[i].number != static_cast<int>(i) + 1) numbering = false;
        if (arcs[i].name.empty() || arcs[i].saga.empty()) names = false;
        if (arcs[i].animeFrom <= 0) ranges = false;
        if (arcs[i].animeTo != 0 && arcs[i].animeTo < arcs[i].animeFrom) ranges = false;
        if (i > 0 && arcs[i].animeFrom < arcs[i - 1].animeFrom) forward = false;
    }
    CHECK(numbering);
    CHECK(names);
    CHECK(ranges);
    CHECK(forward);

    // Only the last arc (Elbaph) is still airing.
    for (size_t i = 0; i + 1 < arcs.size(); ++i) {
        ++g_checks;
        if (arcs[i].animeTo == 0) {
            ++g_failures;
            std::printf("FAIL arcs[%zu] %s has no end episode\n", i, arcs[i].name.c_str());
        }
    }
    CHECK_EQ_INT(arcs.back().animeTo, 0);

    // Known arcs at known places.
    CHECK_EQ_STR(arcs[0].name, "Romance Dawn");
    CHECK_EQ_STR(arcs[5].name, "Loguetown");
    CHECK_EQ_STR(arcs[10].name, "Arabasta");
    CHECK_EQ_STR(arcs[13].name, "Long Ring Long Land");
    CHECK_EQ_STR(arcs[17].name, "Thriller Bark");
    CHECK_EQ_STR(arcs[18].name, "Sabaody Archipelago");
    CHECK_EQ_STR(arcs[24].name, "Fish-Man Island");
    CHECK_EQ_STR(arcs[27].name, "Zou");
    CHECK_EQ_STR(arcs[29].name, "Reverie");
    CHECK_EQ_STR(arcs[30].name, "Wano");
    CHECK_EQ_STR(arcs[31].name, "Egghead");
    CHECK_EQ_STR(arcs[32].name, "Elbaph");
}

static void testSagas() {
    std::printf("[test] sagas\n");
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    CHECK_EQ_STR(arcs[0].saga, "East Blue");
    CHECK_EQ_STR(arcs[6].saga, "Arabasta");
    CHECK_EQ_STR(arcs[11].saga, "Sky Island");
    CHECK_EQ_STR(arcs[13].saga, "Water 7");
    CHECK_EQ_STR(arcs[17].saga, "Thriller Bark");
    CHECK_EQ_STR(arcs[18].saga, "Summit War");
    CHECK_EQ_STR(arcs[23].saga, "Fish-Man Island");
    CHECK_EQ_STR(arcs[25].saga, "Dressrosa");
    CHECK_EQ_STR(arcs[27].saga, "Whole Cake Island");
    CHECK_EQ_STR(arcs[30].saga, "Wano Country");
    CHECK_EQ_STR(arcs[31].saga, "Final Saga");
    CHECK_EQ_STR(arcs[32].saga, "Final Saga");

    // A saga starts exactly where the saga name changes, and at the first arc.
    std::vector<int> starts;
    bool matches = true;
    for (size_t i = 0; i < arcs.size(); ++i) {
        const bool expected = (i == 0) || arcs[i].saga != arcs[i - 1].saga;
        if (watchGuideIsSagaStart(i) != expected) matches = false;
        if (expected) starts.push_back(static_cast<int>(i));
    }
    CHECK(matches);
    const std::vector<int> expectedStarts = {0, 6, 11, 13, 17, 18, 23, 25, 27, 30, 31};
    CHECK(starts == expectedStarts);
    CHECK(watchGuideIsSagaStart(0));
    CHECK(!watchGuideIsSagaStart(5));
    CHECK(!watchGuideIsSagaStart(12));
    CHECK(!watchGuideIsSagaStart(32));
    CHECK(!watchGuideIsSagaStart(arcs.size()));
    CHECK(!watchGuideIsSagaStart(9999));
}

static void testEpisodes() {
    std::printf("[test] anime episode ranges\n");
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[0]), "1-4");       // Romance Dawn
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[5]), "45-53");     // Loguetown
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[10]), "92-130");   // Arabasta
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[11]), "144-152");  // Jaya
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[25]), "579-625");  // Punk Hazard
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[27]), "751-779");  // Zou
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[30]), "892-1088"); // Wano
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[31]), "1089-1155");
    CHECK_EQ_STR(watchGuideEpisodeRange(arcs[32]), "1156-now"); // Elbaph (airing)
    CHECK_EQ_STR(watchGuideEpisodeText(arcs[0]), "Anime episodes 1-4");
    CHECK_EQ_STR(watchGuideEpisodeText(arcs[31]), "Anime episodes 1089-1155");
    CHECK_EQ_STR(watchGuideEpisodeText(arcs[32]), "Anime episodes 1156-now (still airing)");
}

static void testCoverage() {
    std::printf("[test] One Pace coverage\n");
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    // One Pace covers arcs 1-31 (Romance Dawn to Wano), Egghead (arc 32) is in progress
    // and Elbaph (arc 33) is not covered yet. Covered arcs are a prefix.
    size_t covered = 0;
    for (const WatchGuideArc& a : arcs) {
        if (a.onePace == OnePaceCoverage::Covered) ++covered;
    }
    CHECK_EQ_INT(covered, 31);
    for (size_t i = 0; i < arcs.size(); ++i) {
        const OnePaceCoverage expected = i < 31 ? OnePaceCoverage::Covered
                                                : (i == 31 ? OnePaceCoverage::InProgress
                                                           : OnePaceCoverage::NotCovered);
        ++g_checks;
        if (arcs[i].onePace != expected) {
            ++g_failures;
            std::printf("FAIL arc %d (%s) has the wrong One Pace coverage\n", arcs[i].number,
                        arcs[i].name.c_str());
        }
    }
    CHECK_EQ_STR(watchGuideCoverageLabel(OnePaceCoverage::Covered), "One Pace");
    CHECK_EQ_STR(watchGuideCoverageLabel(OnePaceCoverage::InProgress), "One Pace: in progress");
    CHECK_EQ_STR(watchGuideCoverageLabel(OnePaceCoverage::NotCovered), "Not in One Pace");
}

static void testStartAndContinue() {
    std::printf("[test] start and continue points\n");
    const WatchGuideArc* start = watchGuideStartArc();
    CHECK(start != nullptr);
    if (start) {
        CHECK_EQ_INT(start->number, 1);
        CHECK_EQ_STR(start->name, "Romance Dawn");
        CHECK_EQ_INT(start->animeFrom, 1);
        CHECK(start->onePace == OnePaceCoverage::Covered);
    }
    const WatchGuideArc* cont = watchGuideContinueArc();
    CHECK(cont != nullptr);
    if (cont) {
        CHECK_EQ_INT(cont->number, 32);
        CHECK_EQ_STR(cont->name, "Egghead");
        CHECK_EQ_INT(cont->animeFrom, 1089);
        CHECK(cont->onePace == OnePaceCoverage::InProgress);
    }
    // The start arc is the first arc; the continue arc is the first arc One Pace does not
    // fully cover, and every arc before it is covered.
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    if (start && cont) {
        CHECK(start == &arcs.front());
        const int contIndex = static_cast<int>(cont - arcs.data());
        CHECK_EQ_INT(contIndex, 31);
        bool beforeCovered = true;
        for (int i = 0; i < contIndex; ++i) {
            if (arcs[static_cast<size_t>(i)].onePace != OnePaceCoverage::Covered) beforeCovered = false;
        }
        CHECK(beforeCovered);
    }
}

static void testNameMatching() {
    std::printf("[test] arc name matching\n");
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    // Every story arc name matches its own row (no case, extra spaces are ignored).
    bool all = true;
    for (size_t i = 0; i < arcs.size(); ++i) {
        if (watchGuideArcIndexByName(arcs[i].name) != static_cast<int>(i)) all = false;
    }
    CHECK(all);
    CHECK_EQ_INT(watchGuideArcIndexByName("Romance Dawn"), 0);
    CHECK_EQ_INT(watchGuideArcIndexByName("  romance   dawn "), 0);
    CHECK_EQ_INT(watchGuideArcIndexByName("WATER SEVEN"), 14);
    CHECK_EQ_INT(watchGuideArcIndexByName("Egghead"), 31);
    CHECK_EQ_INT(watchGuideArcIndexByName("Elbaph"), 32);
    // One Pace seasons that are not story arcs do not open a guide row.
    CHECK_EQ_INT(watchGuideArcIndexByName("Specials"), -1);
    CHECK_EQ_INT(watchGuideArcIndexByName("Gaimon"), -1);
    CHECK_EQ_INT(watchGuideArcIndexByName("Season 1"), -1);
    CHECK_EQ_INT(watchGuideArcIndexByName(""), -1);
    CHECK_EQ_INT(watchGuideArcIndexByName("   "), -1);
    CHECK_EQ_INT(watchGuideArcIndexByName("Romance"), -1);
}

static ArcProgress paceArc(int season, const std::string& name, int count, int finished) {
    ArcProgress a;
    a.season = season;
    a.name = name;
    a.episodeCount = count;
    a.finishedCount = finished;
    a.finished = count > 0 && finished == count;
    return a;
}

static void testArcStates() {
    std::printf("[test] arc progress states\n");
    const size_t n = watchGuideArcs().size();
    // Empty arc list: every guide arc is None with no counts.
    std::vector<WatchGuideArcState> states = watchGuideStates({});
    CHECK_EQ_INT(states.size(), n);
    bool none = true;
    for (const WatchGuideArcState& s : states) {
        if (s.state != WatchGuideState::None || s.finishedEpisodes != 0 || s.episodeCount != 0) none = false;
    }
    CHECK(none);
    // Episodes count but none finished: still None.
    states = watchGuideStates({paceArc(1, "Romance Dawn", 3, 0)});
    if (states.size() == n) {
        CHECK(states[0].state == WatchGuideState::None);
        CHECK_EQ_INT(states[0].episodeCount, 3);
        CHECK_EQ_INT(states[0].finishedEpisodes, 0);
    }

    // Finished, in progress and not started arcs; Specials and non-story seasons are ignored.
    const std::vector<ArcProgress> pace = {
        paceArc(0, "Specials", 2, 2),      paceArc(1, "Romance Dawn", 3, 3),  paceArc(2, "orange town", 2, 1),
        paceArc(3, "Gaimon", 1, 1),         paceArc(4, "Syrup Village", 2, 0), paceArc(31, "Egghead", 4, 2),
        paceArc(32, "Elbaph", 0, 0),
    };
    states = watchGuideStates(pace);
    CHECK_EQ_INT(states.size(), n);
    if (states.size() != n) return;
    CHECK(states[0].state == WatchGuideState::Finished);
    CHECK_EQ_INT(states[0].episodeCount, 3);
    CHECK_EQ_INT(states[0].finishedEpisodes, 3);
    CHECK(states[1].state == WatchGuideState::InProgress);
    CHECK_EQ_INT(states[1].episodeCount, 2);
    CHECK_EQ_INT(states[1].finishedEpisodes, 1);
    CHECK(states[2].state == WatchGuideState::None);
    CHECK_EQ_INT(states[2].episodeCount, 2);
    CHECK_EQ_INT(states[2].finishedEpisodes, 0);
    CHECK(states[3].state == WatchGuideState::None);  // Baratie: no One Pace data
    CHECK_EQ_INT(states[3].episodeCount, 0);
    CHECK(states[31].state == WatchGuideState::InProgress);  // Egghead (arc 32)
    CHECK_EQ_INT(states[31].episodeCount, 4);
    CHECK_EQ_INT(states[31].finishedEpisodes, 2);
    CHECK(states[32].state == WatchGuideState::None);  // Elbaph: not in One Pace

    // Two One Pace seasons with the same story arc name (case no matter) add up.
    states = watchGuideStates({paceArc(1, "Romance Dawn", 2, 2), paceArc(5, "ROMANCE DAWN", 2, 0)});
    if (states.size() == n) {
        CHECK(states[0].state == WatchGuideState::InProgress);
        CHECK_EQ_INT(states[0].episodeCount, 4);
        CHECK_EQ_INT(states[0].finishedEpisodes, 2);
    }
}

static WatchGuideTitle paceTitle(const std::string& id, const std::vector<ArcProgress>& arcs) {
    WatchGuideTitle t;
    t.id = id;
    t.arcs = arcs;
    return t;
}

static void testMergedMarks() {
    std::printf("[test] merged marks across One Pace titles\n");
    const size_t n = watchGuideArcs().size();
    // No titles: every guide arc is None and has no title to open.
    std::vector<WatchGuideArcMark> marks = watchGuideMarks({});
    CHECK_EQ_INT(marks.size(), n);
    bool none = true;
    for (const WatchGuideArcMark& m : marks) {
        if (m.state.state != WatchGuideState::None || m.state.episodeCount != 0 || !m.titleId.empty()) none = false;
    }
    CHECK(none);
    if (marks.size() != n) return;

    // One title: marks and title id as watchGuideStates gives them.
    marks = watchGuideMarks(
        {paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 3, 3), paceArc(2, "Orange Town", 2, 1)})});
    CHECK(marks[0].state.state == WatchGuideState::Finished);
    CHECK_EQ_INT(marks[0].state.finishedEpisodes, 3);
    CHECK_EQ_INT(marks[0].state.episodeCount, 3);
    CHECK_EQ_STR(marks[0].titleId, "pp_onepace");
    CHECK(marks[1].state.state == WatchGuideState::InProgress);
    CHECK_EQ_INT(marks[1].state.finishedEpisodes, 1);
    CHECK_EQ_INT(marks[1].state.episodeCount, 2);
    CHECK_EQ_STR(marks[1].titleId, "pp_onepace");
    CHECK(marks[2].state.state == WatchGuideState::None);  // Syrup Village: no progress
    CHECK(marks[2].titleId.empty());

    // Marks from every watched title: the main title has partial progress in Romance Dawn
    // and Orange Town; Muhn Pace finished Orange Town and has partial Syrup Village.
    const std::vector<WatchGuideTitle> two = {
        paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 3, 1), paceArc(2, "Orange Town", 2, 1)}),
        paceTitle("pp_muhnpace", {paceArc(2, "Orange Town", 2, 2), paceArc(4, "Syrup Village", 3, 2)}),
    };
    marks = watchGuideMarks(two);
    // Romance Dawn: only the main title has progress -> In progress 1/3, opens pp_onepace.
    CHECK(marks[0].state.state == WatchGuideState::InProgress);
    CHECK_EQ_INT(marks[0].state.finishedEpisodes, 1);
    CHECK_EQ_INT(marks[0].state.episodeCount, 3);
    CHECK_EQ_STR(marks[0].titleId, "pp_onepace");
    // Orange Town: main 1/2 (50 %) vs Muhn Pace 2/2 -> finished in Muhn Pace wins.
    CHECK(marks[1].state.state == WatchGuideState::Finished);
    CHECK_EQ_INT(marks[1].state.finishedEpisodes, 2);
    CHECK_EQ_INT(marks[1].state.episodeCount, 2);
    CHECK_EQ_STR(marks[1].titleId, "pp_muhnpace");
    // Syrup Village: only Muhn Pace has progress -> In progress 2/3, opens pp_muhnpace.
    CHECK(marks[2].state.state == WatchGuideState::InProgress);
    CHECK_EQ_INT(marks[2].state.finishedEpisodes, 2);
    CHECK_EQ_INT(marks[2].state.episodeCount, 3);
    CHECK_EQ_STR(marks[2].titleId, "pp_muhnpace");
    // Baratie: nothing finished anywhere -> no mark, no title.
    CHECK(marks[3].state.state == WatchGuideState::None);
    CHECK(marks[3].titleId.empty());

    // Two finished titles: the earlier title (main One Pace) is opened.
    marks = watchGuideMarks({
        paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 3, 3)}),
        paceTitle("pp_muhnpace", {paceArc(1, "Romance Dawn", 4, 4)}),
    });
    CHECK(marks[0].state.state == WatchGuideState::Finished);
    CHECK_EQ_STR(marks[0].titleId, "pp_onepace");
    CHECK_EQ_INT(marks[0].state.episodeCount, 3);

    // A finished title beats an in-progress title with a higher share.
    marks = watchGuideMarks({
        paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 3, 3)}),
        paceTitle("pp_muhnpace", {paceArc(1, "Romance Dawn", 4, 3)}),
    });
    CHECK(marks[0].state.state == WatchGuideState::Finished);
    CHECK_EQ_STR(marks[0].titleId, "pp_onepace");

    // Two in-progress titles: the higher finished share wins (1/3 vs 2/4 = 50 %).
    marks = watchGuideMarks({
        paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 3, 1)}),
        paceTitle("pp_muhnpace", {paceArc(1, "Romance Dawn", 4, 2)}),
    });
    CHECK(marks[0].state.state == WatchGuideState::InProgress);
    CHECK_EQ_STR(marks[0].titleId, "pp_muhnpace");
    CHECK_EQ_INT(marks[0].state.finishedEpisodes, 2);
    CHECK_EQ_INT(marks[0].state.episodeCount, 4);

    // Same finished share (1/2 and 2/4): more finished episodes wins.
    marks = watchGuideMarks({
        paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 2, 1)}),
        paceTitle("pp_muhnpace", {paceArc(1, "Romance Dawn", 4, 2)}),
    });
    CHECK(marks[0].state.state == WatchGuideState::InProgress);
    CHECK_EQ_STR(marks[0].titleId, "pp_muhnpace");
    CHECK_EQ_INT(marks[0].state.finishedEpisodes, 2);
    CHECK_EQ_INT(marks[0].state.episodeCount, 4);

    // Same share and same count: the earlier title wins.
    marks = watchGuideMarks({
        paceTitle("pp_onepace", {paceArc(1, "Romance Dawn", 4, 1)}),
        paceTitle("pp_muhnpace", {paceArc(1, "Romance Dawn", 4, 1)}),
    });
    CHECK(marks[0].state.state == WatchGuideState::InProgress);
    CHECK_EQ_STR(marks[0].titleId, "pp_onepace");
    CHECK_EQ_INT(marks[0].state.finishedEpisodes, 1);

    // Non-story seasons (Specials, Gaimon) in a second title do not mark a guide arc.
    marks = watchGuideMarks({
        paceTitle("pp_onepace", {}),
        paceTitle("pp_onepacee", {paceArc(0, "Specials", 2, 2), paceArc(3, "Gaimon", 1, 1)}),
    });
    none = true;
    for (const WatchGuideArcMark& m : marks) {
        if (m.state.state != WatchGuideState::None || !m.titleId.empty()) none = false;
    }
    CHECK(none);
}

int main() {
    testTable();
    testSagas();
    testEpisodes();
    testCoverage();
    testStartAndContinue();
    testNameMatching();
    testArcStates();
    testMergedMarks();
    std::printf("test_watchguide: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
