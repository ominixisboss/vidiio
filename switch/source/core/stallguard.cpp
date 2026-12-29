// Stream stall detection. See stallguard.h.
#include "stallguard.h"

#include <cmath>

void StallGuard::reset() {
    timer_ = 0.0;
    lastPos_ = -1.0;
}

bool StallGuard::update(bool loaded, bool hasVideo, bool paused, bool eof, double pos, double dt) {
    if (!loaded || !hasVideo || eof) {
        timer_ = 0.0;
        lastPos_ = -1.0;
        return false;
    }
    if (paused) {
        timer_ = 0.0;
        lastPos_ = pos;
        return false;
    }
    if (lastPos_ < 0.0 || std::fabs(pos - lastPos_) > kMinProgressSec) {
        lastPos_ = pos;
        timer_ = 0.0;
        return false;
    }
    timer_ += dt;
    return timer_ >= kTimeoutSec;
}

double stallFailoverStart(double stallPos, double savedResume) {
    const double saved = (std::isfinite(savedResume) && savedResume > 0.0) ? savedResume : 0.0;
    if (!std::isfinite(stallPos) || stallPos <= 0.0) return saved;
    return stallPos;
}
