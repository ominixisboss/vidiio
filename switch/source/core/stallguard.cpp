// Stream stall detection. See stallguard.h.
#include "stallguard.h"

#include <cmath>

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
    if (lastPos_ < 0.0 || std::fabs(pos - lastPos_) > kMinProgressSec) {
        lastPos_ = pos;
        timer_ = 0.0;
        bufferingTimer_ = 0.0;
        return false;
    }
    if (buffering) {
        // mpv waits for network data: playback is not frozen, so weak Wi-Fi does not trip
        // the 8 s stall rule. A cache that never fills still fails after the longer limit.
        timer_ = 0.0;
        bufferingTimer_ += dt;
        return bufferingTimer_ >= kBufferingTimeoutSec;
    }
    bufferingTimer_ = 0.0;
    timer_ += dt;
    return timer_ >= kTimeoutSec;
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
    if (!std::isfinite(pos) || !std::isfinite(dt) || dt <= 0.0) return;
    if (lastPos_ >= 0.0 && pos > lastPos_ + StallGuard::kMinProgressSec) {
        progressSec_ += dt;
    }
    lastPos_ = pos;
    if (progressSec_ >= kResetPlaySec) {
        switches_ = 0;
        progressSec_ = 0.0;
    }
}
