// Stream stall detection. See stallguard.h.
#include "stallguard.h"

#include <cmath>

namespace {

// Shared progress reset rule for the failover counters: only forward position progress
// adds time, and resetSec of it clears the switch count.
void trackProgress(double pos, double dt, double resetSec, double& progressSec, double& lastPos,
                   int& switches) {
    if (!std::isfinite(pos) || !std::isfinite(dt) || dt <= 0.0) return;
    if (lastPos >= 0.0 && pos > lastPos + StallGuard::kMinProgressSec) {
        progressSec += dt;
    }
    lastPos = pos;
    if (progressSec >= resetSec) {
        switches = 0;
        progressSec = 0.0;
    }
}

}  // namespace

void StallGuard::reset() {
    timer_ = 0.0;
    bufferingTimer_ = 0.0;
    lastPos_ = -1.0;
}

bool StallGuard::update(bool loaded, bool hasVideo, bool paused, bool eof, double pos, double dt,
                        bool buffering) {
    if (!loaded || !hasVideo || eof) {
        timer_ = 0.0;
        bufferingTimer_ = 0.0;
        lastPos_ = -1.0;
        return false;
    }
    if (paused) {
        timer_ = 0.0;
        bufferingTimer_ = 0.0;
        lastPos_ = pos;
        return false;
    }
    if (lastPos_ < 0.0) {
        lastPos_ = pos;
        timer_ = 0.0;
        bufferingTimer_ = 0.0;
        return false;
    }
    const double delta = pos - lastPos_;
    if (delta < -kMinProgressSec) {
        // A backward jump is a seek by the viewer: start fresh from the new position.
        lastPos_ = pos;
        timer_ = 0.0;
        bufferingTimer_ = 0.0;
        return false;
    }
    double credit = 0.0;
    if (delta > kMinProgressSec) {
        lastPos_ = pos;
        // Normal playback earns more credit than the time it took, so the timer stays at
        // zero. Tiny steps (0.02 s every 7 s) earn little and cannot hold off the timeout.
        credit = delta / kMinProgressRate;
    }
    // Only the active timer adds time without progress. Both timers keep their value on a
    // mode change, and progress takes credit off both: a freeze, a brief buffering report,
    // then a freeze again still reaches failover. mpv waiting for network data is not a
    // frozen stream, so weak Wi-Fi gets the longer buffering limit instead of the 8 s one.
    double& active = buffering ? bufferingTimer_ : timer_;
    double& other = buffering ? timer_ : bufferingTimer_;
    active += dt - credit;
    other -= credit;
    if (active < 0.0) active = 0.0;
    if (other < 0.0) other = 0.0;
    return active >= (buffering ? kBufferingTimeoutSec : kTimeoutSec);
}

double stallFailoverStart(double stallPos, double savedResume) {
    const double saved = (std::isfinite(savedResume) && savedResume > 0.0) ? savedResume : 0.0;
    if (!std::isfinite(stallPos) || stallPos <= 0.0) return saved;
    return stallPos;
}

void StallFailoverBudget::reset() {
    switches_ = 0;
    progressSec_ = 0.0;
    lastPos_ = -1.0;
}

bool StallFailoverBudget::takeSwitch(FailCause cause) {
    progressSec_ = 0.0;
    lastPos_ = -1.0;
    if (cause == FailCause::Failed || cause == FailCause::AudioMismatch) return true;
    if (switches_ >= kMaxStallFailovers) return false;
    ++switches_;
    return true;
}

void StallFailoverBudget::noteProgress(double pos, double dt) {
    trackProgress(pos, dt, kResetPlaySec, progressSec_, lastPos_, switches_);
}

void MainFailoverCounter::reset() {
    switches_ = 0;
    progressSec_ = 0.0;
    lastPos_ = -1.0;
}

bool MainFailoverCounter::takeSwitch() {
    if (switches_ >= kMaxMainFailovers) return false;
    ++switches_;
    progressSec_ = 0.0;
    lastPos_ = -1.0;
    return true;
}

void MainFailoverCounter::noteProgress(double pos, double dt) {
    trackProgress(pos, dt, kResetPlaySec, progressSec_, lastPos_, switches_);
}
