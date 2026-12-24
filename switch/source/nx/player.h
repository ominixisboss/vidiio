// libmpv wrapper for the Switch: software render API + Switch audio output (ao_hos).
#pragma once

#include "core/models.h"
#include <cstdint>
#include <string>
#include <vector>

class Player {
public:
    Player();
    ~Player();

    // Create mpv, apply Switch options (vo=libmpv, hwdec=auto, cache, timeouts, user agent),
    // create the software render context for width x height output frames.
    bool init(int width, int height);
    void shutdown();

    // Start playback of a direct URL with the source's HTTP headers (User-Agent, Referer...).
    // startSeconds > 0 starts playback at that position (resume).
    bool load(const std::string& url, const std::vector<Header>& headers, double startSeconds = 0.0);
    void stop();

    // Call once per frame. Renders the current video frame into the internal buffer.
    // On success sets outPixels (SDL_PIXELFORMAT_ARGB8888 compatible pixels), outStride
    // (bytes per row), outWidth and outHeight, and returns true. Returns false when no frame
    // is ready. The output size can drop below the init size when software scaling is too
    // slow for the Switch; the caller stretches the picture to the full screen.
    bool renderFrame(const uint8_t** outPixels, int* outStride, int* outWidth, int* outHeight);

    void togglePause();
    void setPaused(bool paused);
    void seekRelative(double seconds);
    void seekAbsolute(double seconds);
    void setVolume(int volume);  // 0..100

    // Subtitles: select an external subtitle URL (replaces the previous external track), or
    // turn every subtitle off. mpv downloads the file itself (http/https supported).
    bool addSubtitle(const std::string& url, const std::string& title, const std::string& lang);
    void disableSubtitles();

    bool isPaused() const;
    double position() const;  // seconds
    double duration() const;  // seconds, 0 while unknown
    bool isEof() const;       // playback reached the end
    bool isIdle() const;      // nothing loaded
    // True when a stream is loaded and audio goes to mpv's "null" output (no sound device).
    bool audioUnavailable() const;
    std::string lastError() const;
};
