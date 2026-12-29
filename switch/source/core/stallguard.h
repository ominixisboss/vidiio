// Stall detection for a playing stream (Vidiio Anime auto-play and failover).
//
// A stream that has loaded, drawn video frames and plays but makes no playback progress
// for kTimeoutSec counts as failed. Plain data: no SDL, no libnx, no libcurl.
// Not thread-safe: use it from one thread (the player loop).
#pragma once

class StallGuard {
public:
    // Seconds without playback progress before the stream counts as stalled.
    static constexpr double kTimeoutSec = 8.0;
    // Position change (seconds) above this counts as playback progress.
    static constexpr double kMinProgressSec = 0.01;

    // Drop the current progress sample: start fresh after a seek or a new stream.
    void reset();

    // Feed one player-loop step. Returns true when the stream is stalled.
    //  loaded   : the stream file is loaded
    //  hasVideo : the player has drawn a video frame
    //  paused   : playback is paused
    //  eof      : playback reached the end of the file
    //  pos      : playback position in seconds
    //  dt       : seconds since the last call
    // Paused, EOF, unloaded and picture-less streams never count as stalled and clear the
    // timer. Playback progress (a position change above kMinProgressSec) clears it too.
    bool update(bool loaded, bool hasVideo, bool paused, bool eof, double pos, double dt);

    double timer() const { return timer_; }

private:
    double timer_ = 0.0;     // seconds without playback progress
    double lastPos_ = -1.0;  // position seen on the last progress frame, < 0 = none yet
};

// Start position for the next source after a stall: the live stall position when it is
// usable (finite, > 0), otherwise savedResume. Unlike a saved resume point, a live
// position under 30 s is kept, and one near the end is kept too: the viewer was already
// watching from there.
double stallFailoverStart(double stallPos, double savedResume);
