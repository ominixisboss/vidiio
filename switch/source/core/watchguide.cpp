// One Piece watch guide table. See watchguide.h.
#include "watchguide.h"

#include "strutil.h"

#include <cctype>

namespace {

// Matching key for an arc name: trimmed, lower case, single spaces between words.
std::string arcKey(const std::string& name) {
    const std::string s = strutil::trim(name);
    std::string out;
    bool gap = false;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            gap = true;
            continue;
        }
        if (gap && !out.empty()) out.push_back(' ');
        gap = false;
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

}  // namespace

const std::vector<WatchGuideArc>& watchGuideArcs() {
    // Story arcs in order (manga order), with the anime episode range of each arc. The gaps
    // between ranges are anime-only filler episodes. One Pace coverage is marked per arc.
    static const std::vector<WatchGuideArc> arcs = {
        {1, "Romance Dawn", "East Blue", 1, 4, OnePaceCoverage::Covered},
        {2, "Orange Town", "East Blue", 4, 8, OnePaceCoverage::Covered},
        {3, "Syrup Village", "East Blue", 9, 18, OnePaceCoverage::Covered},
        {4, "Baratie", "East Blue", 19, 30, OnePaceCoverage::Covered},
        {5, "Arlong Park", "East Blue", 31, 44, OnePaceCoverage::Covered},
        {6, "Loguetown", "East Blue", 45, 53, OnePaceCoverage::Covered},
        {7, "Reverse Mountain", "Arabasta", 62, 63, OnePaceCoverage::Covered},
        {8, "Whisky Peak", "Arabasta", 64, 67, OnePaceCoverage::Covered},
        {9, "Little Garden", "Arabasta", 70, 77, OnePaceCoverage::Covered},
        {10, "Drum Island", "Arabasta", 78, 91, OnePaceCoverage::Covered},
        {11, "Arabasta", "Arabasta", 92, 130, OnePaceCoverage::Covered},
        {12, "Jaya", "Sky Island", 144, 152, OnePaceCoverage::Covered},
        {13, "Skypiea", "Sky Island", 153, 195, OnePaceCoverage::Covered},
        {14, "Long Ring Long Land", "Water 7", 207, 219, OnePaceCoverage::Covered},
        {15, "Water Seven", "Water 7", 229, 263, OnePaceCoverage::Covered},
        {16, "Enies Lobby", "Water 7", 264, 312, OnePaceCoverage::Covered},
        {17, "Post-Enies Lobby", "Water 7", 313, 325, OnePaceCoverage::Covered},
        {18, "Thriller Bark", "Thriller Bark", 337, 381, OnePaceCoverage::Covered},
        {19, "Sabaody Archipelago", "Summit War", 385, 405, OnePaceCoverage::Covered},
        {20, "Amazon Lily", "Summit War", 408, 421, OnePaceCoverage::Covered},
        {21, "Impel Down", "Summit War", 422, 458, OnePaceCoverage::Covered},
        {22, "Marineford", "Summit War", 459, 489, OnePaceCoverage::Covered},
        {23, "Post-War", "Summit War", 490, 516, OnePaceCoverage::Covered},
        {24, "Return to Sabaody", "Fish-Man Island", 517, 522, OnePaceCoverage::Covered},
        {25, "Fish-Man Island", "Fish-Man Island", 523, 574, OnePaceCoverage::Covered},
        {26, "Punk Hazard", "Dressrosa", 579, 625, OnePaceCoverage::Covered},
        {27, "Dressrosa", "Dressrosa", 629, 746, OnePaceCoverage::Covered},
        {28, "Zou", "Whole Cake Island", 751, 779, OnePaceCoverage::Covered},
        {29, "Whole Cake Island", "Whole Cake Island", 783, 877, OnePaceCoverage::Covered},
        {30, "Reverie", "Whole Cake Island", 878, 891, OnePaceCoverage::Covered},
        {31, "Wano", "Wano Country", 892, 1088, OnePaceCoverage::Covered},
        {32, "Egghead", "Final Saga", 1089, 1155, OnePaceCoverage::InProgress},
        {33, "Elbaph", "Final Saga", 1156, 0, OnePaceCoverage::NotCovered},
    };
    return arcs;
}

int watchGuideArcCount() {
    return static_cast<int>(watchGuideArcs().size());
}

bool watchGuideIsSagaStart(size_t index) {
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    if (index == 0) return !arcs.empty();
    if (index >= arcs.size()) return false;
    return arcs[index].saga != arcs[index - 1].saga;
}

const WatchGuideArc* watchGuideStartArc() {
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    return arcs.empty() ? nullptr : &arcs.front();
}

const WatchGuideArc* watchGuideContinueArc() {
    for (const WatchGuideArc& a : watchGuideArcs()) {
        if (a.onePace != OnePaceCoverage::Covered) return &a;
    }
    return nullptr;
}

std::string watchGuideEpisodeRange(const WatchGuideArc& arc) {
    return std::to_string(arc.animeFrom) + "-" +
           (arc.animeTo > 0 ? std::to_string(arc.animeTo) : std::string("now"));
}

std::string watchGuideEpisodeText(const WatchGuideArc& arc) {
    return "Anime episodes " + watchGuideEpisodeRange(arc) + (arc.animeTo > 0 ? "" : " (still airing)");
}

std::string watchGuideCoverageLabel(OnePaceCoverage coverage) {
    switch (coverage) {
        case OnePaceCoverage::Covered: return "One Pace";
        case OnePaceCoverage::InProgress: return "One Pace: in progress";
        case OnePaceCoverage::NotCovered: return "Not in One Pace";
    }
    return "Not in One Pace";
}

int watchGuideArcIndexByName(const std::string& name) {
    const std::string key = arcKey(name);
    if (key.empty()) return -1;
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    for (size_t i = 0; i < arcs.size(); ++i) {
        if (arcKey(arcs[i].name) == key) return static_cast<int>(i);
    }
    return -1;
}

std::vector<WatchGuideArcState> watchGuideStates(const std::vector<ArcProgress>& onePaceArcs) {
    std::vector<WatchGuideArcState> out(watchGuideArcs().size());
    for (const ArcProgress& a : onePaceArcs) {
        if (a.episodeCount <= 0) continue;
        const int index = watchGuideArcIndexByName(a.name);
        if (index < 0 || index >= static_cast<int>(out.size())) continue;
        WatchGuideArcState& st = out[static_cast<size_t>(index)];
        st.episodeCount += a.episodeCount;
        if (a.finishedCount > 0) st.finishedEpisodes += a.finishedCount;
    }
    for (WatchGuideArcState& st : out) {
        if (st.episodeCount <= 0 || st.finishedEpisodes <= 0) {
            st.state = WatchGuideState::None;
        } else if (st.finishedEpisodes >= st.episodeCount) {
            st.state = WatchGuideState::Finished;
        } else {
            st.state = WatchGuideState::InProgress;
        }
    }
    return out;
}

std::vector<WatchGuideArcMark> watchGuideMarks(const std::vector<WatchGuideTitle>& titles) {
    std::vector<WatchGuideArcMark> out(watchGuideArcs().size());
    // True when mark `a` beats the current best mark `b` of an arc.
    auto better = [](const WatchGuideArcState& a, const WatchGuideArcState& b) {
        if (a.state == WatchGuideState::None) return false;
        if (b.state == WatchGuideState::None) return true;
        if (a.state != b.state) return a.state == WatchGuideState::Finished;
        if (a.state == WatchGuideState::Finished) return false;  // keep the earlier title
        // Both in progress: higher finished share (no floating point), then more finished.
        const long long lhs = static_cast<long long>(a.finishedEpisodes) * b.episodeCount;
        const long long rhs = static_cast<long long>(b.finishedEpisodes) * a.episodeCount;
        if (lhs != rhs) return lhs > rhs;
        return a.finishedEpisodes > b.finishedEpisodes;
    };
    for (const WatchGuideTitle& t : titles) {
        const std::vector<WatchGuideArcState> states = watchGuideStates(t.arcs);
        for (size_t i = 0; i < states.size() && i < out.size(); ++i) {
            if (better(states[i], out[i].state)) {
                out[i].state = states[i];
                out[i].titleId = t.id;
            }
        }
    }
    return out;
}
