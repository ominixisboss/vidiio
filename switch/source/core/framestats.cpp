// Frame-time statistics for the Switch UI frame-time log line.
#include "framestats.h"

#include <cmath>
#include <cstdio>

void FrameStats::addFrame(double frameMs) {
    if (!std::isfinite(frameMs) || !(frameMs > 0.0)) return;
    if (frameMs > kMaxFrameMs) frameMs = kMaxFrameMs;
    windowMs_ += frameMs;
    sumMs_ += frameMs;
    if (frameMs > worstMs_) worstMs_ = frameMs;
    ++frames_;
    if (frameMs > kSlowFrameMs) ++slowFrames_;
}

bool FrameStats::due() const {
    return frames_ > 0 && windowMs_ >= kWindowMs;
}

std::string FrameStats::takeReport(const std::string& screen) {
    if (frames_ <= 0) return std::string();
    const double seconds = windowMs_ / 1000.0;
    const double avgMs = sumMs_ / static_cast<double>(frames_);
    const double fps = windowMs_ > 0.0 ? static_cast<double>(frames_) * 1000.0 / windowMs_ : 0.0;
    char buf[200];
    std::snprintf(buf, sizeof(buf),
                  "frames: %.1f s, %lld frames, avg %.1f ms (%.0f fps), worst %.1f ms, %lld slow (over %.0f ms)",
                  seconds, frames_, avgMs, fps, worstMs_, slowFrames_, kSlowFrameMs);
    std::string out(buf);
    if (!screen.empty()) out += ", screen " + screen;
    reset();
    return out;
}

void FrameStats::reset() {
    windowMs_ = 0.0;
    sumMs_ = 0.0;
    worstMs_ = 0.0;
    frames_ = 0;
    slowFrames_ = 0;
}
