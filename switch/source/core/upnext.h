// Next-episode selection, the "Up Next" countdown and the Skip Intro button rules.
// Ported from the Android app:
//   - data/repository/NextEpisode.kt      (nextEpisodeAfter)
//   - ui/player/PlayerViewModel.kt        (UP_NEXT_SECONDS, creditsWindowMs, skip intro window)
// Pure C++17: no SDL, no libnx, no libcurl. Unit-tested on the host.
#pragma once

#include "models.h"

#include <string>
#include <vector>

namespace upnext {

// "Up next" countdown defaults, taken from PlayerViewModel.kt.
struct Config {
    // PlayerViewModel.kt: private const val UP_NEXT_SECONDS = 10
    int countdownSeconds = 10;

    // PlayerViewModel.kt: creditsWindowMs(durationMs):
    //     (durationMs / 20).coerceIn(if (durationMs >= 20 * 60_000L) 30_000L else 20_000L, 150_000L)
    // i.e. about 5% of the video, at least 20 s (30 s from 20 minutes up) and at most 2.5 min.
    double longVideoThresholdSeconds = 20.0 * 60.0;
    double shortVideoMinWindowSeconds = 20.0;
    double longVideoMinWindowSeconds = 30.0;
    double maxWindowSeconds = 150.0;
};

// How many seconds before the end the "Up next" countdown begins for a video of durationSec.
// Mirrors creditsWindowMs(durationMs) / 1000.
double creditsWindowSeconds(double durationSec, const Config& config = Config());

// The episode after (currentSeason, currentEpisode) in watching order. Seasons are ordered by
// number and episodes by number; specials (season 0) are skipped unless the viewer is already
// in season 0, and are offered from there. Returns nullptr at the end of the show, when the
// list is empty, or when the current episode is not in the list. The returned pointer refers
// into `episodes`.
const Episode* nextEpisode(const std::vector<Episode>& episodes, int currentSeason, int currentEpisode);

// "S01E02" style code used by the Up Next card.
std::string seasonEpisodeCode(int season, int episode);

enum class Phase { Hidden, Showing, Due };

// "Up next" countdown shown in the closing stretch of an episode. Feed it the playback
// position and the elapsed time on every UI tick:
//   Hidden  -> Showing  when duration > 0 and position >= duration - creditsWindowSeconds(duration)
//   Showing -> Due      after countdownSeconds of Showing time; the caller then plays the
//                        next episode (Phase::Due is the "auto-advance now" signal)
//   Due stays Due until start(), stop() or dismiss() is called
class UpNextState {
public:
    void start(double durationSec, const Config& config = Config());
    void stop();
    Phase tick(double positionSec, double dtSeconds);
    // Cancel: hide the card and never auto-advance for this episode.
    void dismiss();

    Phase phase() const { return phase_; }
    bool cancelled() const { return cancelled_; }
    double remaining() const { return remaining_; }  // seconds left on the countdown
    int remainingSeconds() const;                    // ceil(remaining), 0 when not showing
    double triggerAt() const { return triggerAt_; }  // position where Showing starts
    double duration() const { return duration_; }

private:
    Config config_;
    double duration_ = 0.0;
    double triggerAt_ = 0.0;
    double remaining_ = 0.0;
    Phase phase_ = Phase::Hidden;
    bool cancelled_ = false;
};

// Skip Intro rules, taken from PlayerViewModel.kt's position polling loop and skipIntro():
//   - visible while position is in [5 s, 90 s] of the episode and not dismissed
//   - hidden again once position leaves that range; the dismissal is forgotten there too
//   - auto-dismissed after 7 s (delay(7000)) of being visible
//   - skipping jumps +85 s, clamped to the duration
struct SkipIntroConfig {
    double visibleFromSeconds = 5.0;
    double visibleUntilSeconds = 90.0;
    double dismissAfterSeconds = 7.0;
    double jumpSeconds = 85.0;
};

class SkipIntroState {
public:
    // Call when a new episode starts: forget dismissal and timers.
    void reset();
    // Feed the playback position and the elapsed time; returns true while the button should show.
    bool update(double positionSec, double dtSeconds);
    // The viewer dismissed the button (or skipped): stay hidden until playback leaves the range.
    void dismiss();
    // Returns the position to seek to after "Skip Intro" and hides the button. Jumps
    // jumpSeconds ahead, but not past the end of the video. With an unknown duration
    // (durationSec <= 0) the plain jump is returned.
    double skip(double positionSec, double durationSec);

    bool visible() const { return visible_; }
    bool dismissed() const { return dismissed_; }

private:
    SkipIntroConfig config_;
    bool dismissed_ = false;
    bool visible_ = false;
    double visibleFor_ = 0.0;
};

}  // namespace upnext
