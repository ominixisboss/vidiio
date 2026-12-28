// Frame-time statistics for the Switch UI: collects frame durations and every window
// (5 seconds) builds one log line with the average frame rate, the worst frame and the
// slow-frame count. Pure C++17: no SDL, no libnx. Unit-tested on the host.
#pragma once

#include <string>

class FrameStats {
public:
    static constexpr double kWindowMs = 5000.0;    // frame time summed in one report window
    static constexpr double kSlowFrameMs = 33.0;   // a frame over this is slow (below about 30 fps)
    static constexpr double kMaxFrameMs = 1000.0;  // larger samples count as this (sleep or stall)

    // Add one frame duration in milliseconds. Zero, negative and non-finite values are ignored.
    void addFrame(double frameMs);

    // True when the window is full and a report is ready.
    bool due() const;

    // One line: "frames: 5.0 s, 495 frames, avg 10.1 ms (99 fps), worst 60.0 ms, 1 slow
    // (over 33 ms), screen Home". An empty screen leaves out the ", screen ..." part.
    // The counters restart at once.
    std::string takeReport(const std::string& screen);

    // Clear the counters without a report.
    void reset();

private:
    double windowMs_ = 0.0;
    double sumMs_ = 0.0;
    double worstMs_ = 0.0;
    long long frames_ = 0;
    long long slowFrames_ = 0;
};
