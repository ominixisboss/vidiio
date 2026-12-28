// One Piece watch guide (the One Piece side of the Switch-only Vidiio Anime NRO).
//
// A static table of the One Piece story arcs in order (grouped by saga), with the anime
// episode range of each arc and whether One Pace covers it. It also names where new
// viewers start (Romance Dawn) and where One Pace viewers continue in the full anime
// (the first arc One Pace does not fully cover: Egghead).
// Coverage reflects One Pace as of the app build: One Pace covers arcs 1-31 (Romance Dawn
// to Wano), is still releasing Egghead (arc 32), and has not started Elbaph (arc 33).
// Plain data: no SDL, no libnx, no libcurl.
#pragma once

#include "arcprogress.h"

#include <cstddef>
#include <string>
#include <vector>

// One Pace coverage of one arc.
enum class OnePaceCoverage {
    Covered,     // every episode of the arc is in One Pace
    InProgress,  // One Pace is still releasing the arc
    NotCovered,  // One Pace has not started the arc
};

struct WatchGuideArc {
    int number = 0;                  // 1..33, story order
    std::string name;                // "Romance Dawn"
    std::string saga;                // "East Blue"
    int animeFrom = 0;               // first anime episode of the arc
    int animeTo = 0;                 // last anime episode of the arc; 0 = still airing
    OnePaceCoverage onePace = OnePaceCoverage::NotCovered;
};

// The One Piece story arcs in order (33 arcs, Romance Dawn to Elbaph).
const std::vector<WatchGuideArc>& watchGuideArcs();
int watchGuideArcCount();

// True when the arc at index starts a new saga (index 0 always does; false out of range).
bool watchGuideIsSagaStart(size_t index);

// Where to start watching: Romance Dawn (arc 1). nullptr for an empty table.
const WatchGuideArc* watchGuideStartArc();

// First arc that One Pace does not fully cover: where One Pace viewers continue in the
// full anime (Egghead, arc 32). nullptr when One Pace covers every arc.
const WatchGuideArc* watchGuideContinueArc();

// "1-4", or "1156-now" for an arc that is still airing.
std::string watchGuideEpisodeRange(const WatchGuideArc& arc);

// "Anime episodes 1-4", or "Anime episodes 1156-now (still airing)".
std::string watchGuideEpisodeText(const WatchGuideArc& arc);

// "One Pace", "One Pace: in progress" or "Not in One Pace".
std::string watchGuideCoverageLabel(OnePaceCoverage coverage);

// Guide arc that matches a One Pace arc (season) name, ignoring case and extra spaces:
// the 0-based index in watchGuideArcs(), or -1 when the name is not a story arc
// ("Specials", "Gaimon", "Season 3", ""). Links One Pace seasons and the arc progress
// store to the guide rows.
int watchGuideArcIndexByName(const std::string& name);

// Watch state of one guide arc, from the finished episode store.
enum class WatchGuideState {
    None,        // no finished One Pace episodes for the arc
    InProgress,  // some One Pace episodes of the arc are finished, not all
    Finished,    // every One Pace episode of the arc is finished
};

struct WatchGuideArcState {
    WatchGuideState state = WatchGuideState::None;
    int finishedEpisodes = 0;  // finished One Pace episodes of the arc
    int episodeCount = 0;      // One Pace episodes of the arc (0: arc not in One Pace)
};

// Per guide arc (same order as watchGuideArcs()): finished / in progress state worked out
// from a One Pace title's arc list (arcProgressFor). One Pace seasons that are not story
// arcs ("Specials", ...) are ignored. An empty list gives every arc state None.
std::vector<WatchGuideArcState> watchGuideStates(const std::vector<ArcProgress>& onePaceArcs);

// One One Pace title with its arc list (arcProgressFor), for merging guide marks.
struct WatchGuideTitle {
    std::string id;                 // One Pace title id ("pp_onepace", "pp_muhnpace", ...)
    std::vector<ArcProgress> arcs;  // its arcs (seasons) with finished state
};

// Per guide arc (same order as watchGuideArcs()): the best mark across one or more One Pace
// titles, and the title that has it (the title to open for the arc; "" when no title has
// progress for the arc).
struct WatchGuideArcMark {
    WatchGuideArcState state;
    std::string titleId;
};

// Merge the arc lists of one or more One Pace titles into per-guide-arc marks. For an arc
// with marks in several titles: Finished beats InProgress; between two InProgress marks the
// higher finished share wins, then more finished episodes, then the earlier title in
// `titles`. No titles gives every arc state None and an empty titleId.
std::vector<WatchGuideArcMark> watchGuideMarks(const std::vector<WatchGuideTitle>& titles);
