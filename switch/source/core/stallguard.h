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
    // Seconds of cache buffering (mpv paused for cache) without progress before the
    // stream counts as failed. Slow Wi-Fi gets this long, not the 8 s stall timeout.
    // The timer keeps its value when the stream plays again, and progress takes it down.
    static constexpr double kBufferingTimeoutSec = 45.0;
    // Position change (seconds) above this counts as a progress sample.
    static constexpr double kMinProgressSec = 0.01;
    // A forward step counts as real playback up to this share of the elapsed time: it
    // takes delta / kMinProgressRate seconds off the timer. Normal playback (about 1 s
    // per 1 s) keeps the timer at zero, slow playback (0.3x) still counts, and a stream
    // that only creeps (0.02 s every 7 s) still reaches the timeout.
    static constexpr double kMinProgressRate = 0.25;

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
    // timers. Playing time adds to the timer; a forward position step subtracts
    // delta / kMinProgressRate from it (never below zero), so normal playback keeps the
    // timer near zero while tiny progress steps cannot hold off the timeout. A backward
    // seek clears the timers. Only the active timer adds time, but a mode change keeps
    // the other timer's value: a brief buffering report cannot reset the 8 s stall timer,
    // and a brief playing step cannot reset the 45 s buffering timer. Real progress takes
    // credit off both timers. While buffering, time adds to the longer buffering timer
    // instead, and the stream fails only when that limit is reached.
    bool update(bool loaded, bool hasVideo, bool paused, bool eof, double pos, double dt,
                bool buffering = false);

    double timer() const { return timer_; }
    double bufferingTimer() const { return bufferingTimer_; }

private:
    double timer_ = 0.0;           // seconds without playback progress (not buffering)
    double bufferingTimer_ = 0.0;  // seconds waiting for the network cache (kept on mode change)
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

// Vidiio (main build) automatic source failover counter: at most kMaxMainFailovers
// automatic switches to the next working direct source in one failure session, for load
// errors, stalls and long buffering combined. A stream that plays with progress for
// kResetPlaySec clears the count, so switches far apart in a long movie do not add up.
constexpr int kMaxMainFailovers = 3;

class MainFailoverCounter {
public:
    // Seconds of playback progress by one stream that clear the switch count.
    static constexpr double kResetPlaySec = 60.0;

    void reset();

    // Count one automatic switch and return true. When the cap is used up, count nothing
    // and return false.
    bool takeSwitch();

    // Feed playback progress once per player-loop step (pos and dt in seconds). Time adds
    // up only while the position moves forward (above StallGuard::kMinProgressSec), so a
    // paused, frozen or buffering stream adds nothing. After kResetPlaySec of progress by
    // one stream, the switch count goes back to zero. A switch or reset() starts the
    // progress count again.
    void noteProgress(double pos, double dt);

    int switches() const { return switches_; }
    bool exhausted() const { return switches_ >= kMaxMainFailovers; }
    double progressSec() const { return progressSec_; }

private:
    int switches_ = 0;         // automatic switches since the last manual pick / reset
    double progressSec_ = 0.0; // progress time of the current stream
    double lastPos_ = -1.0;    // last position sample, < 0 = none yet
};
