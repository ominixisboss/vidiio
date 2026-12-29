// Stall detection for a playing stream (both Switch editions: main failover and Vidiio
// Anime auto-play and failover).
//
// A stream that has loaded, drawn video frames and plays but makes no playback progress
// for kTimeoutSec counts as failed. Plain data: no SDL, no libnx, no libcurl.
// Not thread-safe: use it from one thread (the player loop).
#pragma once

class StallGuard {
public:
    // Seconds without playback progress before the stream counts as stalled.
    static constexpr double kTimeoutSec = 8.0;
    // Seconds of continuous cache buffering (mpv paused for cache) without progress before
    // the stream counts as failed. Slow Wi-Fi gets this long, not the 8 s stall timeout.
    static constexpr double kBufferingTimeoutSec = 45.0;
    // Position change (seconds) above this counts as playback progress.
    static constexpr double kMinProgressSec = 0.01;

    // Drop the current progress sample: start fresh after a seek or a new stream.
    void reset();

    // Feed one player-loop step. Returns true when the stream stalled or buffered too long.
    //  loaded    : the stream file is loaded
    //  hasVideo  : the player has drawn a video frame
    //  paused    : playback is paused by the viewer
    //  eof       : playback reached the end of the file
    //  pos       : playback position in seconds
    //  dt        : seconds since the last call
    //  buffering : mpv paused playback to wait for network data (cache underrun)
    // Paused, EOF, unloaded and picture-less streams never count as failed and clear both
    // timers. Playback progress (a position change above kMinProgressSec) clears them too.
    // While buffering, the stall timer does not run: buffering time adds to the longer
    // buffering timer instead, and the stream fails only when that limit is reached.
    bool update(bool loaded, bool hasVideo, bool paused, bool eof, double pos, double dt,
                bool buffering = false);

    double timer() const { return timer_; }
    double bufferingTimer() const { return bufferingTimer_; }

private:
    double timer_ = 0.0;           // seconds without playback progress (not buffering)
    double bufferingTimer_ = 0.0;  // seconds waiting for the network cache
    double lastPos_ = -1.0;        // position seen on the last progress frame, < 0 = none yet
};

// Start position for the next source after a stall: the live stall position when it is
// usable (finite, > 0), otherwise savedResume. Unlike a saved resume point, a live
// position under 30 s is kept, and one near the end is kept too: the viewer was already
// watching from there.
double stallFailoverStart(double stallPos, double savedResume);

// Why a Vidiio Anime stream failed in the player, for the switch notice and the budget.
// Only Stalled and BufferedTooLong count against the stall failover budget.
enum class FailCause { Failed, Stalled, BufferedTooLong, AudioMismatch };

// Vidiio Anime stall and buffering failover budget: in one playback session at most this
// many automatic source switches may come from a stalled or long-buffering stream. More
// than that means most links stall, so the app stops with a notice instead of checking
// page after page.
constexpr int kMaxStallFailovers = 4;

// Counts automatic source switches caused by a stalled or long-buffering stream in one
// playback session. A new episode or a manual source pick resets it.
class StallFailoverBudget {
public:
    // Seconds of playback progress by one stream that clear the switch count, so stalls
    // far apart in a long episode do not add up.
    static constexpr double kResetPlaySec = 60.0;

    void reset();

    // Count one automatic switch caused by cause and say if it is allowed. Failed and
    // AudioMismatch are always allowed and do not use the budget. Stalled and
    // BufferedTooLong are allowed while fewer than kMaxStallFailovers such switches were
    // made; after that they return false (stop with a notice, switch no more). Any call
    // starts the progress count again for the stream that follows.
    bool takeSwitch(FailCause cause);

    // Feed playback progress once per player-loop step (pos and dt in seconds). Time adds
    // up only while the position moves forward (above StallGuard::kMinProgressSec), so a
    // paused, frozen or buffering stream adds nothing. After kResetPlaySec of progress by
    // one stream, the switch count goes back to zero. A switch or reset() starts the
    // progress count again, so streams that stall soon after loading still reach the
    // budget.
    void noteProgress(double pos, double dt);

    int switches() const { return switches_; }
    bool exhausted() const { return switches_ >= kMaxStallFailovers; }
    double progressSec() const { return progressSec_; }

private:
    int switches_ = 0;         // stall/buffering switches in this session
    double progressSec_ = 0.0; // progress time of the current stream
    double lastPos_ = -1.0;    // last position sample, < 0 = none yet
};
