// Host unit tests for the up-next / skip-intro logic (switch/source/core/upnext.*).
// Built with MSVC via run_upnext_test.cmd. No SDL, no libnx, no libcurl.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/upnext.h"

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

#define CHECK_NEAR(actual, expected, eps)                                        \
    do {                                                                         \
        ++g_checks;                                                              \
        const double a_ = (actual);                                              \
        const double e_ = (expected);                                            \
        if (std::fabs(a_ - e_) > (eps)) {                                        \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got: %.6f, expected: %.6f\n",       \
                        __FILE__, __LINE__, #actual, a_, e_);                    \
        }                                                                        \
    } while (0)

using namespace upnext;

static Episode ep(int season, int episode, const char* name) {
    Episode e;
    e.season = season;
    e.episode = episode;
    e.name = name;
    return e;
}

// ---------------------------------------------------------------------------------------------
static void testNextEpisode() {
    std::printf("[test] next episode\n");

    // Unordered input: ordering must come from season/episode numbers, not list order.
    std::vector<Episode> eps = {
        ep(2, 2, "s2e2"), ep(1, 3, "s1e3"), ep(1, 1, "s1e1"), ep(2, 1, "s2e1"), ep(1, 2, "s1e2"),
    };

    const Episode* next = nextEpisode(eps, 1, 1);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s1e2");

    next = nextEpisode(eps, 1, 2);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s1e3");

    // Season boundary.
    next = nextEpisode(eps, 1, 3);
    CHECK(next != nullptr);
    if (next) {
        CHECK_EQ_STR(next->name, "s2e1");
        CHECK_EQ_INT(next->season, 2);
        CHECK_EQ_INT(next->episode, 1);
    }

    next = nextEpisode(eps, 2, 1);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s2e2");

    // End of the series.
    CHECK(nextEpisode(eps, 2, 2) == nullptr);
    // Current episode not in the list.
    CHECK(nextEpisode(eps, 1, 9) == nullptr);
    CHECK(nextEpisode(eps, 3, 1) == nullptr);
    // Empty list and a single episode.
    std::vector<Episode> none;
    CHECK(nextEpisode(none, 1, 1) == nullptr);
    std::vector<Episode> single = {ep(1, 1, "only")};
    CHECK(nextEpisode(single, 1, 1) == nullptr);

    // Specials (season 0) are skipped from normal seasons and offered from within specials.
    std::vector<Episode> withSpecials = {
        ep(1, 2, "s1e2"), ep(0, 2, "s0e2"), ep(1, 1, "s1e1"), ep(0, 1, "s0e1"), ep(2, 1, "s2e1"),
    };
    next = nextEpisode(withSpecials, 1, 1);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s1e2");

    next = nextEpisode(withSpecials, 1, 2);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s2e1");

    next = nextEpisode(withSpecials, 0, 1);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s0e2");

    // From the last special into season 1.
    next = nextEpisode(withSpecials, 0, 2);
    CHECK(next != nullptr);
    if (next) CHECK_EQ_STR(next->name, "s1e1");

    // A series with only specials ends after the last one.
    std::vector<Episode> onlySpecials = {ep(0, 1, "s0e1"), ep(0, 2, "s0e2")};
    CHECK(nextEpisode(onlySpecials, 0, 2) == nullptr);
    // Specials are never offered when the current episode is not in season 0.
    CHECK(nextEpisode(onlySpecials, 1, 1) == nullptr);
}

static void testSeasonEpisodeCode() {
    std::printf("[test] season/episode code\n");
    CHECK_EQ_STR(seasonEpisodeCode(1, 2), "S01E02");
    CHECK_EQ_STR(seasonEpisodeCode(12, 15), "S12E15");
    CHECK_EQ_STR(seasonEpisodeCode(0, 3), "S00E03");
    CHECK_EQ_STR(seasonEpisodeCode(1, 100), "S01E100");
    CHECK_EQ_STR(seasonEpisodeCode(100, 2), "S100E02");
}

static void testCreditsWindow() {
    std::printf("[test] up-next trigger window\n");

    // creditsWindowMs: (duration / 20) clamped to [20 s or 30 s from 20 min, 150 s].
    CHECK_NEAR(creditsWindowSeconds(300.0), 20.0, 1e-9);    // 5% = 15 s -> 20 s minimum
    CHECK_NEAR(creditsWindowSeconds(600.0), 30.0, 1e-9);    // 5% = 30 s
    CHECK_NEAR(creditsWindowSeconds(1000.0), 50.0, 1e-9);   // 5% = 50 s
    CHECK_NEAR(creditsWindowSeconds(1199.0), 59.95, 1e-9);  // just under 20 min: 5% = 59.95 s
    CHECK_NEAR(creditsWindowSeconds(1200.0), 60.0, 1e-9);   // 20 min: 5% = 60 s
    CHECK_NEAR(creditsWindowSeconds(6000.0), 150.0, 1e-9);  // 5% = 300 s -> 150 s maximum
    CHECK_NEAR(creditsWindowSeconds(60.0), 20.0, 1e-9);     // short clip -> 20 s floor
}

static void testUpNextState() {
    std::printf("[test] up-next countdown\n");

    UpNextState st;
    st.start(600.0);
    CHECK(st.phase() == Phase::Hidden);
    CHECK(!st.cancelled());
    CHECK_NEAR(st.triggerAt(), 570.0, 1e-9);
    CHECK_NEAR(st.remaining(), 0.0, 1e-9);
    CHECK_EQ_INT(st.remainingSeconds(), 0);

    // Not in the closing stretch yet.
    CHECK(st.tick(0.0, 0.016) == Phase::Hidden);
    CHECK(st.tick(500.0, 1.0) == Phase::Hidden);
    CHECK(st.tick(569.99, 0.016) == Phase::Hidden);
    CHECK_EQ_INT(st.remainingSeconds(), 0);

    // Trigger position starts the 10 s countdown without consuming time on the same tick.
    CHECK(st.tick(570.0, 0.5) == Phase::Showing);
    CHECK_NEAR(st.remaining(), 10.0, 1e-9);
    CHECK_EQ_INT(st.remainingSeconds(), 10);

    CHECK(st.tick(571.0, 3.0) == Phase::Showing);
    CHECK_NEAR(st.remaining(), 7.0, 1e-9);
    CHECK_EQ_INT(st.remainingSeconds(), 7);

    CHECK(st.tick(572.0, 6.2) == Phase::Showing);
    CHECK_NEAR(st.remaining(), 0.8, 1e-9);
    CHECK_EQ_INT(st.remainingSeconds(), 1);  // 0.8 s left rounds up for display

    // Reaching zero auto-advances.
    CHECK(st.tick(573.0, 0.81) == Phase::Due);
    CHECK_NEAR(st.remaining(), 0.0, 1e-9);
    CHECK_EQ_INT(st.remainingSeconds(), 0);
    // Due is sticky.
    CHECK(st.tick(574.0, 5.0) == Phase::Due);
    CHECK(st.tick(600.0, 0.016) == Phase::Due);

    // Cancelled: hidden forever for this episode, never Due.
    UpNextState cancelled;
    cancelled.start(600.0);
    CHECK(cancelled.tick(580.0, 0.016) == Phase::Showing);
    cancelled.dismiss();
    CHECK(cancelled.cancelled());
    CHECK(cancelled.phase() == Phase::Hidden);
    CHECK_EQ_INT(cancelled.remainingSeconds(), 0);
    CHECK(cancelled.tick(585.0, 20.0) == Phase::Hidden);
    CHECK(cancelled.tick(599.0, 20.0) == Phase::Hidden);
    CHECK(cancelled.tick(600.0, 20.0) == Phase::Hidden);

    // stop() resets everything, including a pending Due.
    UpNextState stopped;
    stopped.start(600.0);
    CHECK(stopped.tick(580.0, 0.5) == Phase::Showing);
    CHECK(stopped.tick(581.0, 10.5) == Phase::Due);
    stopped.stop();
    CHECK(stopped.phase() == Phase::Hidden);
    CHECK(!stopped.cancelled());
    CHECK_NEAR(stopped.duration(), 0.0, 1e-9);
    CHECK(stopped.tick(1000.0, 1.0) == Phase::Hidden);

    // No trigger without a known duration.
    UpNextState unknown;
    unknown.start(0.0);
    CHECK_NEAR(unknown.triggerAt(), 0.0, 1e-9);
    CHECK(unknown.tick(0.0, 1.0) == Phase::Hidden);
    CHECK(unknown.tick(120.0, 1.0) == Phase::Hidden);

    // Short video: 60 s -> 20 s window -> trigger at 40 s.
    UpNextState shortClip;
    shortClip.start(60.0);
    CHECK_NEAR(shortClip.triggerAt(), 40.0, 1e-9);
    CHECK(shortClip.tick(39.9, 0.1) == Phase::Hidden);
    CHECK(shortClip.tick(40.0, 0.1) == Phase::Showing);

    // Long video: 1 h -> capped 150 s window -> trigger at 3450 s.
    UpNextState longClip;
    longClip.start(3600.0);
    CHECK_NEAR(longClip.triggerAt(), 3450.0, 1e-9);
    CHECK(longClip.tick(3449.0, 0.1) == Phase::Hidden);
    CHECK(longClip.tick(3450.0, 0.1) == Phase::Showing);

    // Custom countdown and a paused tick (dt = 0) does not consume time.
    Config config;
    config.countdownSeconds = 5;
    UpNextState custom;
    custom.start(600.0, config);
    CHECK(custom.tick(580.0, 0.0) == Phase::Showing);
    CHECK_EQ_INT(custom.remainingSeconds(), 5);
    CHECK(custom.tick(580.0, 0.0) == Phase::Showing);
    CHECK_EQ_INT(custom.remainingSeconds(), 5);
    CHECK(custom.tick(580.0, 4.9) == Phase::Showing);
    CHECK_EQ_INT(custom.remainingSeconds(), 1);
    CHECK(custom.tick(580.0, 0.2) == Phase::Due);

    // A seek that lands past the trigger starts the countdown at once.
    UpNextState seeked;
    seeked.start(600.0);
    CHECK(seeked.tick(595.0, 0.016) == Phase::Showing);
    CHECK_EQ_INT(seeked.remainingSeconds(), 10);

    // A negative dt is ignored.
    UpNextState negative;
    negative.start(600.0);
    CHECK(negative.tick(580.0, 0.0) == Phase::Showing);
    CHECK(negative.tick(580.0, -5.0) == Phase::Showing);
    CHECK_EQ_INT(negative.remainingSeconds(), 10);
}

static void testSkipIntro() {
    std::printf("[test] skip intro\n");

    SkipIntroState s;
    // Hidden before 5 s and after 90 s.
    CHECK(!s.update(0.0, 0.5));
    CHECK(!s.update(4.99, 0.5));
    CHECK(!s.visible());

    // Visible from 5 s through 90 s.
    CHECK(s.update(5.0, 0.5));
    CHECK(s.visible());
    CHECK(s.update(20.0, 0.5));
    CHECK(s.update(89.9, 0.5));
    CHECK(s.visible());

    // Leaving the range hides it and forgets any dismissal.
    CHECK(!s.update(90.01, 0.5));
    CHECK(!s.visible());
    CHECK(!s.dismissed());

    // Back inside the range: shown again.
    CHECK(s.update(80.0, 0.5));
    CHECK(s.visible());

    // Skip jumps +85 s, clamped to the duration, and hides the button.
    CHECK_NEAR(s.skip(10.0, 600.0), 95.0, 1e-9);
    CHECK(!s.visible());
    CHECK(s.dismissed());
    CHECK_NEAR(s.skip(550.0, 600.0), 600.0, 1e-9);
    CHECK_NEAR(s.skip(10.0, 0.0), 95.0, 1e-9);  // unknown duration: plain jump

    // Dismissed while inside the range: stays hidden there.
    SkipIntroState d;
    CHECK(d.update(10.0, 0.5));
    CHECK(d.visible());
    d.dismiss();
    CHECK(d.dismissed());
    CHECK(!d.visible());
    CHECK(!d.update(11.0, 0.5));
    CHECK(!d.update(50.0, 0.5));
    CHECK(!d.visible());
    CHECK(d.dismissed());

    // Out of the range the dismissal is forgotten, so the next pass shows the button again.
    CHECK(!d.update(2.0, 0.5));
    CHECK(!d.dismissed());
    CHECK(d.update(6.0, 0.5));
    CHECK(d.visible());

    // reset() (new episode) forgets a dismissal.
    d.reset();
    CHECK(!d.dismissed());
    CHECK(!d.visible());
    d.dismiss();
    d.reset();
    CHECK(d.update(30.0, 0.1));
    CHECK(d.visible());

    // Auto-dismiss after 7 s of being visible (Android: delay(7000)).
    SkipIntroState autoDismiss;
    CHECK(autoDismiss.update(6.0, 0.0));
    double pos = 6.0;
    for (int i = 0; i < 13; ++i) {  // 13 * 0.5 = 6.5 s
        pos += 0.5;
        CHECK(autoDismiss.update(pos, 0.5));
    }
    CHECK(autoDismiss.visible());
    CHECK(!autoDismiss.dismissed());
    pos += 0.5;  // 7.0 s
    CHECK(!autoDismiss.update(pos, 0.5));
    CHECK(!autoDismiss.visible());
    CHECK(autoDismiss.dismissed());
    CHECK(!autoDismiss.update(pos + 0.5, 0.5));  // still hidden inside the range

    // The timer does not run while the button is hidden.
    SkipIntroState pausedTimer;
    CHECK(!pausedTimer.update(2.0, 10.0));  // 10 s spent outside the range
    CHECK(pausedTimer.update(6.0, 0.5));
    CHECK(pausedTimer.update(6.5, 6.0));
    CHECK(pausedTimer.visible());  // 6.5 s visible, not yet 7
    CHECK(!pausedTimer.update(12.5, 0.6));
    CHECK(pausedTimer.dismissed());

    // Exactly 5 s and exactly 90 s are inside the window (Kotlin 5000L..90000L).
    SkipIntroState edges;
    CHECK(edges.update(5.0, 0.1));
    CHECK(edges.update(90.0, 0.1));
}

int main() {
    testNextEpisode();
    testSeasonEpisodeCode();
    testCreditsWindow();
    testUpNextState();
    testSkipIntro();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
