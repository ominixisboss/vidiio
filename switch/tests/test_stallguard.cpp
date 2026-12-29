// Host unit tests for stream stall detection (switch/source/core/stallguard.*).
// Built with MSVC via run_host_tests.cmd. No SDL, no libnx, no libcurl.
#include <cmath>
#include <cstdio>
#include <limits>

#include "core/stallguard.h"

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

// The helper's rule: loaded, picture shown, playing, same position for kTimeoutSec.
static void testTimeout() {
    std::printf("[test] timeout\n");
    StallGuard g;
    // First step only records the position: never stalled yet.
    CHECK(!g.update(true, true, false, false, 10.0, 100.0));
    CHECK(g.timer() == 0.0);
    // 7.5 s without progress is not enough.
    for (int i = 0; i < 15; ++i) CHECK(!g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 7.5);
    // The 8 s mark counts as stalled.
    CHECK(g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 8.0);
    // A stall stays reported until the stream is reset or makes progress.
    CHECK(g.update(true, true, false, false, 10.0, 0.5));
}

static void testProgress() {
    std::printf("[test] position progress\n");
    StallGuard g;
    double pos = 10.0;
    CHECK(!g.update(true, true, false, false, pos, 1.0));
    // Advancing at normal speed clears the timer, however long playback runs.
    for (int i = 0; i < 30; ++i) {
        pos += 0.5;
        CHECK(!g.update(true, true, false, false, pos, 0.5));
        CHECK(g.timer() == 0.0);
    }
    // A tiny position jitter (<= 0.01 s) is not progress.
    CHECK(!g.update(true, true, false, false, pos + 0.005, 2.0));
    CHECK(g.timer() == 2.0);
    // A forward seek clears the timer.
    CHECK(!g.update(true, true, false, false, pos + 30.0, 0.1));
    CHECK(g.timer() == 0.0);
    // Without more progress the 8 s timer starts again from zero.
    CHECK(!g.update(true, true, false, false, pos + 30.0, 7.0));
    CHECK(!g.update(true, true, false, false, pos + 30.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.update(true, true, false, false, pos + 30.0, 0.5));
    CHECK(g.timer() == 8.0);
    CHECK(g.update(true, true, false, false, pos + 30.0, 0.1));
}

static void testTinyProgress() {
    std::printf("[test] tiny progress steps\n");
    CHECK(StallGuard::kMinProgressRate == 0.25);
    // A stream that only creeps (0.02 s of position every 7 s) still counts as stalled:
    // the tiny steps do not clear the 8 s timer.
    StallGuard g;
    double pos = 10.0;
    CHECK(!g.update(true, true, false, false, pos, 0.1));
    bool tripped = false;
    double elapsed = 0.0;
    for (int i = 0; i < 300 && !tripped; ++i) {
        if (i % 70 == 69) pos += 0.02;
        elapsed += 0.1;
        tripped = g.update(true, true, false, false, pos, 0.1);
    }
    CHECK(tripped);
    CHECK(elapsed > 7.9 && elapsed < 9.0);

    // Slow playback (0.3x) is real progress: the timer stays at zero.
    g.reset();
    pos = 100.0;
    CHECK(!g.update(true, true, false, false, pos, 0.1));
    bool everTripped = false;
    for (int i = 0; i < 1200; ++i) {
        pos += 0.03;
        if (g.update(true, true, false, false, pos, 0.1)) everTripped = true;
    }
    CHECK(!everTripped);
    CHECK(g.timer() == 0.0);

    // Buffering with the same tiny progress steps still reaches the 45 s limit.
    g.reset();
    pos = 200.0;
    CHECK(!g.update(true, true, false, false, pos, 0.1, true));
    tripped = false;
    elapsed = 0.0;
    for (int i = 0; i < 600 && !tripped; ++i) {
        if (i % 70 == 69) pos += 0.02;
        elapsed += 0.1;
        tripped = g.update(true, true, false, false, pos, 0.1, true);
    }
    CHECK(tripped);
    CHECK(g.bufferingTimer() >= StallGuard::kBufferingTimeoutSec);
    CHECK(elapsed > 44.9 && elapsed < 46.5);
}

static void testPause() {
    std::printf("[test] pause\n");
    StallGuard g;
    CHECK(!g.update(true, true, false, false, 30.0, 1.0));
    CHECK(!g.update(true, true, false, false, 30.0, 7.0));
    CHECK(g.timer() == 7.0);
    // A long pause never counts as a stall and clears the timer.
    CHECK(!g.update(true, true, true, false, 30.0, 60.0));
    CHECK(g.timer() == 0.0);
    // After resume the stream gets the full 8 s again at the same position.
    for (int i = 0; i < 14; ++i) CHECK(!g.update(true, true, false, false, 30.0, 0.5));
    CHECK(!g.update(true, true, false, false, 30.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.update(true, true, false, false, 30.0, 0.5));
    CHECK(g.timer() == 8.0);
    CHECK(g.update(true, true, false, false, 30.0, 0.5));
}

static void testSeek() {
    std::printf("[test] seek\n");
    // A seek that moves the position counts as progress, even without reset().
    StallGuard g;
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    CHECK(!g.update(true, true, false, false, 10.0, 7.0));
    CHECK(g.timer() == 7.0);
    CHECK(!g.update(true, true, false, false, 70.0, 0.1));
    CHECK(g.timer() == 0.0);
    // The new position is the sample for the next 8 s.
    CHECK(!g.update(true, true, false, false, 70.0, 7.0));
    CHECK(!g.update(true, true, false, false, 70.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.update(true, true, false, false, 70.0, 0.5));
    CHECK(g.timer() == 8.0);
    CHECK(g.update(true, true, false, false, 70.0, 0.1));

    // reset() (called after a player seek) drops the old sample too.
    g.reset();
    CHECK(g.timer() == 0.0);
    CHECK(!g.update(true, true, false, false, 70.0, 5.0));
    CHECK(g.timer() == 0.0);
    CHECK(!g.update(true, true, false, false, 70.0, 7.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.update(true, true, false, false, 70.0, 0.5));
}

static void testEof() {
    std::printf("[test] end of file\n");
    StallGuard g;
    CHECK(!g.update(true, true, false, false, 1400.0, 1.0));
    CHECK(!g.update(true, true, false, false, 1400.0, 7.0));
    CHECK(g.timer() == 7.0);
    // EOF is not a stall and clears the timer, even after a long time.
    CHECK(!g.update(true, true, false, true, 1400.0, 60.0));
    CHECK(g.timer() == 0.0);
    // Playing again after EOF starts with a fresh sample.
    CHECK(!g.update(true, true, false, false, 1400.0, 5.0));
    CHECK(g.timer() == 0.0);
    CHECK(!g.update(true, true, false, false, 1400.0, 7.0));
    CHECK(!g.update(true, true, false, false, 1400.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.update(true, true, false, false, 1400.0, 0.5));
    CHECK(g.timer() == 8.0);
    CHECK(g.update(true, true, false, false, 1400.0, 0.1));
}

static void testInactive() {
    std::printf("[test] not loaded or no video frame\n");
    StallGuard g;
    // Not loaded: no stall, timer cleared.
    CHECK(!g.update(false, true, false, false, 10.0, 60.0));
    CHECK(g.timer() == 0.0);
    CHECK(!g.update(false, true, false, false, 10.0, 60.0));
    // Loaded but no picture yet: no stall, timer cleared.
    CHECK(!g.update(true, false, false, false, 10.0, 1.0));
    CHECK(!g.update(true, false, false, false, 10.0, 7.0));
    CHECK(g.timer() == 0.0);
    CHECK(!g.update(true, false, false, false, 10.0, 60.0));
    // Once a picture is shown, a still position starts the 8 s timer.
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    CHECK(!g.update(true, true, false, false, 10.0, 7.0));
    CHECK(!g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 8.0);
    CHECK(g.update(true, true, false, false, 10.0, 0.1));
}

static void testBuffering() {
    std::printf("[test] cache buffering\n");
    // Slow Wi-Fi: mpv waits for the cache. The 8 s stall timer does not run.
    StallGuard g;
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    CHECK(!g.update(true, true, false, false, 10.0, 20.0, true));
    CHECK(g.timer() == 0.0);
    CHECK(g.bufferingTimer() == 20.0);
    // After the buffer fills, the stream gets the full 8 s to show progress. The buffering
    // timer is kept across the mode change, not cleared, until progress takes it down.
    for (int i = 0; i < 15; ++i) CHECK(!g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(g.bufferingTimer() == 20.0);
    CHECK(g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 8.0);

    // Buffering that never ends fails after kBufferingTimeoutSec, not 8 s.
    g.reset();
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    for (int i = 0; i < 44; ++i) CHECK(!g.update(true, true, false, false, 10.0, 1.0, true));
    CHECK(g.bufferingTimer() == 44.0);
    CHECK(g.timer() == 0.0);
    CHECK(g.update(true, true, false, false, 10.0, 1.0, true));
    CHECK(g.bufferingTimer() == 45.0);
    // The failure stays reported until reset or progress.
    CHECK(g.update(true, true, false, false, 10.0, 0.5, true));

    // Real progress takes credit off the buffering timer too: one 0.5 s step at normal
    // speed earns 2 s of credit, and enough progress clears the timer.
    g.reset();
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    for (int i = 0; i < 30; ++i) CHECK(!g.update(true, true, false, false, 10.0, 1.0, true));
    CHECK(g.bufferingTimer() == 30.0);
    CHECK(!g.update(true, true, false, false, 10.5, 0.5));
    CHECK(g.bufferingTimer() == 28.0);
    CHECK(g.timer() == 0.0);
    double p = 10.5;
    for (int i = 0; i < 14; ++i) {
        p += 0.5;
        CHECK(!g.update(true, true, false, false, p, 0.5));
    }
    CHECK(g.bufferingTimer() == 0.0);
    CHECK(g.timer() == 0.0);

    // A viewer pause during buffering clears both timers and never fails.
    CHECK(!g.update(true, true, false, false, 10.5, 1.0));
    CHECK(!g.update(true, true, false, false, 10.5, 20.0, true));
    CHECK(g.bufferingTimer() == 20.0);
    CHECK(!g.update(true, true, true, false, 10.5, 100.0, true));
    CHECK(g.timer() == 0.0);
    CHECK(g.bufferingTimer() == 0.0);
    // After resume, buffering starts again from zero.
    CHECK(!g.update(true, true, false, false, 10.5, 5.0, true));
    CHECK(g.bufferingTimer() == 5.0);
    CHECK(g.timer() == 0.0);

    // The first frame while buffering only records the position.
    g.reset();
    CHECK(!g.update(true, true, false, false, 10.0, 15.0, true));
    CHECK(g.bufferingTimer() == 0.0);
    CHECK(!g.update(true, true, false, false, 10.0, 15.0, true));
    CHECK(g.bufferingTimer() == 15.0);
}

static void testModeFlicker() {
    std::printf("[test] mode flicker\n");
    // A stream that freezes for 7.5 s, reports buffering for one short step, then freezes
    // again must not reset the stall timer. Each mode change used to clear the other
    // timer, so this pattern could avoid failover forever.
    StallGuard g;
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    for (int i = 0; i < 15; ++i) CHECK(!g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 7.5);
    CHECK(!g.update(true, true, false, false, 10.0, 0.5, true));
    CHECK(g.timer() == 7.5);  // kept while buffering
    CHECK(g.bufferingTimer() == 0.5);
    // Freezing again reaches the 8 s stall limit right away.
    CHECK(g.update(true, true, false, false, 10.0, 0.5));
    CHECK(g.timer() == 8.0);
    CHECK(g.bufferingTimer() == 0.5);  // still kept while playing

    // Repeated short buffering reports never clear the stall timer: it reaches 8 s of
    // no-progress playing time in the second cycle.
    g.reset();
    CHECK(!g.update(true, true, false, false, 10.0, 1.0));
    bool tripped = false;
    double playSec = 0.0;
    for (int cycle = 0; cycle < 10 && !tripped; ++cycle) {
        for (int i = 0; i < 15 && !tripped; ++i) {
            playSec += 0.5;
            tripped = g.update(true, true, false, false, 10.0, 0.5);
        }
        if (tripped) break;
        CHECK(!g.update(true, true, false, false, 10.0, 0.5, true));
    }
    CHECK(tripped);
    CHECK(playSec == 8.0);

    // The other direction works too: a long cache wait, one brief playing step, then
    // buffering again still reaches the 45 s buffering limit.
    g.reset();
    CHECK(!g.update(true, true, false, false, 20.0, 1.0));
    for (int i = 0; i < 44; ++i) CHECK(!g.update(true, true, false, false, 20.0, 1.0, true));
    CHECK(g.bufferingTimer() == 44.0);
    CHECK(!g.update(true, true, false, false, 20.0, 0.5));
    CHECK(g.bufferingTimer() == 44.0);
    CHECK(g.timer() == 0.5);
    CHECK(g.update(true, true, false, false, 20.0, 1.0, true));
    CHECK(g.bufferingTimer() == 45.0);
    CHECK(g.timer() == 0.5);
}

static void testFailoverStart() {
    std::printf("[test] failover start position\n");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // The live stall position wins over an older saved point.
    CHECK(stallFailoverStart(90.0, 60.0) == 90.0);
    CHECK(stallFailoverStart(120.0, 100.5) == 120.0);
    // A live position under the 30 s save rule is still used (saved point is 0).
    CHECK(stallFailoverStart(15.0, 0.0) == 15.0);
    // A live position earlier than the saved point (viewer seeked back) wins.
    CHECK(stallFailoverStart(40.0, 300.0) == 40.0);
    // A live position near the end is kept, so the next source finishes the episode.
    CHECK(stallFailoverStart(1399.5, 0.0) == 1399.5);
    // A missing or bad live position falls back to the saved point.
    CHECK(stallFailoverStart(0.0, 100.0) == 100.0);
    CHECK(stallFailoverStart(-5.0, 100.0) == 100.0);
    CHECK(stallFailoverStart(nan, 100.0) == 100.0);
    // A bad saved point falls back to 0.
    CHECK(stallFailoverStart(0.0, 0.0) == 0.0);
    CHECK(stallFailoverStart(0.0, -1.0) == 0.0);
    CHECK(stallFailoverStart(nan, nan) == 0.0);
}

static void testFailoverBudget() {
    std::printf("[test] stall failover budget\n");
    CHECK(kMaxStallFailovers == 4);
    StallFailoverBudget b;
    CHECK(b.switches() == 0);
    CHECK(!b.exhausted());
    // A load error or audio mismatch does not use the budget.
    for (int i = 0; i < 10; ++i) CHECK(b.takeSwitch(FailCause::Failed));
    CHECK(b.takeSwitch(FailCause::AudioMismatch));
    CHECK(b.switches() == 0);
    CHECK(!b.exhausted());
    // Stalls and long buffering use the budget.
    CHECK(b.takeSwitch(FailCause::Stalled));
    CHECK(b.switches() == 1);
    CHECK(b.takeSwitch(FailCause::BufferedTooLong));
    CHECK(b.switches() == 2);
    CHECK(!b.exhausted());
    CHECK(b.takeSwitch(FailCause::Stalled));
    CHECK(b.takeSwitch(FailCause::BufferedTooLong));
    CHECK(b.switches() == 4);
    CHECK(b.exhausted());
    // Over budget: a stall or buffering must stop the run instead of switching again.
    CHECK(!b.takeSwitch(FailCause::Stalled));
    CHECK(!b.takeSwitch(FailCause::BufferedTooLong));
    CHECK(b.switches() == 4);
    // A load error is still allowed after the stall budget is used up.
    CHECK(b.takeSwitch(FailCause::Failed));
    CHECK(b.takeSwitch(FailCause::AudioMismatch));
    CHECK(b.switches() == 4);
    // A manual pick or a new episode resets the budget.
    b.reset();
    CHECK(b.switches() == 0);
    CHECK(!b.exhausted());
    CHECK(b.takeSwitch(FailCause::Stalled));
    CHECK(b.switches() == 1);
}

static void testBudgetProgressReset() {
    std::printf("[test] failover budget progress reset\n");
    CHECK(StallFailoverBudget::kResetPlaySec == 60.0);
    StallFailoverBudget b;
    // Two stall switches in one session.
    CHECK(b.takeSwitch(FailCause::Stalled));
    CHECK(b.takeSwitch(FailCause::BufferedTooLong));
    CHECK(b.switches() == 2);
    // A stream that plays with progress for 60 s clears the budget.
    double pos = 0.0;
    b.noteProgress(pos, 1.0);  // first sample only records the position
    CHECK(b.progressSec() == 0.0);
    for (int i = 0; i < 59; ++i) {
        pos += 0.5;
        b.noteProgress(pos, 1.0);
    }
    CHECK(b.progressSec() == 59.0);
    CHECK(b.switches() == 2);
    pos += 0.5;
    b.noteProgress(pos, 1.0);
    CHECK(b.progressSec() == 0.0);
    CHECK(b.switches() == 0);
    CHECK(!b.exhausted());
    // The next stall after the reset counts from 1 again.
    CHECK(b.takeSwitch(FailCause::Stalled));
    CHECK(b.switches() == 1);

    // A frozen, paused or buffering stream (no forward progress) adds no time, however
    // long it stays at the same position; a seek back adds none either.
    b.reset();
    CHECK(b.takeSwitch(FailCause::Stalled));
    CHECK(b.takeSwitch(FailCause::Stalled));
    b.noteProgress(50.0, 1.0);
    for (int i = 0; i < 120; ++i) b.noteProgress(50.0, 1.0);
    CHECK(b.progressSec() == 0.0);
    b.noteProgress(20.0, 1.0);  // seek back
    CHECK(b.progressSec() == 0.0);
    b.noteProgress(20.5, 1.0);
    CHECK(b.progressSec() == 1.0);
    CHECK(b.switches() == 2);
    // Bad input is ignored.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    b.noteProgress(nan, 1.0);
    b.noteProgress(21.0, 0.0);
    b.noteProgress(21.0, -1.0);
    CHECK(b.progressSec() == 1.0);

    // Streams that play only a little before they stall do not reset the budget: the
    // switches still add up and stop at the limit.
    b.reset();
    for (int n = 0; n < kMaxStallFailovers; ++n) {
        double p = 100.0;
        b.noteProgress(p, 1.0);  // first sample of the new stream
        for (int i = 0; i < 10; ++i) {
            p += 0.5;
            b.noteProgress(p, 1.0);
        }
        CHECK(b.switches() == n);
        CHECK(b.progressSec() == 10.0);
        CHECK(b.takeSwitch(FailCause::Stalled));
        CHECK(b.progressSec() == 0.0);
    }
    CHECK(b.switches() == kMaxStallFailovers);
    CHECK(b.exhausted());
    // A short stretch of progress does not clear the used-up budget.
    double p = 100.0;
    b.noteProgress(p, 1.0);
    for (int i = 0; i < 20; ++i) {
        p += 0.5;
        b.noteProgress(p, 1.0);
    }
    CHECK(b.progressSec() == 20.0);
    CHECK(b.exhausted());
    CHECK(!b.takeSwitch(FailCause::Stalled));
}

static void testMainFailoverCounter() {
    std::printf("[test] main failover counter\n");
    CHECK(kMaxMainFailovers == 3);
    CHECK(MainFailoverCounter::kResetPlaySec == 60.0);
    MainFailoverCounter c;
    CHECK(c.switches() == 0);
    CHECK(!c.exhausted());
    // At most 3 automatic switches; the next one is refused and not counted.
    CHECK(c.takeSwitch());
    CHECK(c.takeSwitch());
    CHECK(c.takeSwitch());
    CHECK(c.switches() == 3);
    CHECK(c.exhausted());
    CHECK(!c.takeSwitch());
    CHECK(c.switches() == 3);

    // A stream that plays with progress for 60 s clears the count.
    double pos = 0.0;
    c.noteProgress(pos, 1.0);  // first sample only records the position
    CHECK(c.progressSec() == 0.0);
    for (int i = 0; i < 59; ++i) {
        pos += 0.5;
        c.noteProgress(pos, 1.0);
    }
    CHECK(c.progressSec() == 59.0);
    CHECK(c.switches() == 3);
    pos += 0.5;
    c.noteProgress(pos, 1.0);
    CHECK(c.progressSec() == 0.0);
    CHECK(c.switches() == 0);
    CHECK(!c.exhausted());
    // The next switch counts from 1 again.
    CHECK(c.takeSwitch());
    CHECK(c.switches() == 1);

    // A frozen or backward stream adds no progress.
    c.reset();
    CHECK(c.takeSwitch());
    CHECK(c.takeSwitch());
    CHECK(c.switches() == 2);
    c.noteProgress(50.0, 1.0);
    for (int i = 0; i < 120; ++i) c.noteProgress(50.0, 1.0);
    CHECK(c.progressSec() == 0.0);
    c.noteProgress(20.0, 1.0);  // seek back
    CHECK(c.progressSec() == 0.0);
    c.noteProgress(20.5, 1.0);
    CHECK(c.progressSec() == 1.0);
    CHECK(c.switches() == 2);
    // A switch starts the progress count again.
    CHECK(c.takeSwitch());
    CHECK(c.switches() == 3);
    CHECK(c.progressSec() == 0.0);
    CHECK(c.exhausted());
    // A short stretch of progress does not clear the used-up count.
    double p = 100.0;
    c.noteProgress(p, 1.0);  // first sample of the new stream
    for (int i = 0; i < 20; ++i) {
        p += 0.5;
        c.noteProgress(p, 1.0);
    }
    CHECK(c.progressSec() == 20.0);
    CHECK(c.exhausted());
    CHECK(!c.takeSwitch());
    // Bad input is ignored.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    c.noteProgress(nan, 1.0);
    c.noteProgress(500.0, 0.0);
    c.noteProgress(500.0, -1.0);
    CHECK(c.progressSec() == 20.0);
    // reset() clears everything (a manual pick).
    c.reset();
    CHECK(c.switches() == 0);
    CHECK(c.progressSec() == 0.0);
    CHECK(!c.exhausted());
}

int main() {
    testTimeout();
    testProgress();
    testTinyProgress();
    testPause();
    testSeek();
    testEof();
    testInactive();
    testBuffering();
    testModeFlicker();
    testFailoverStart();
    testFailoverBudget();
    testBudgetProgressReset();
    testMainFailoverCounter();
    std::printf("test_stallguard: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
