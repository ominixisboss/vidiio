// libmpv wrapper for the Switch: software render API + automatic audio output.
// Owned by the app/player agent.
#pragma once

#include "core/models.h"
#include <cstdint>
#include <string>
#include <vector>

class Player {
public:
    Player();
    ~Player();

    // Create mpv, apply Switch options (vo=libmpv, cache, timeouts, user agent), create the
    // software render context for width x height output frames.
    bool init(int width, int height);
    void shutdown();

    // Start playback of a direct URL with the source's HTTP headers (User-Agent, Referer...).
    bool load(const std::string& url, const std::vector<Header>& headers);
    void stop();

    // Call once per frame. Renders the current video frame into the internal buffer.
    // On success sets outPixels (SDL_PIXELFORMAT_RGB888 compatible pixels, width x height),
    // outStride (bytes per row) and returns true. Returns false when no frame is ready.
    bool renderFrame(const uint8_t** outPixels, int* outStride);

    void togglePause();
    void setPaused(bool paused);
    void seekRelative(double seconds);
    void setVolume(int volume);  // 0..100

    bool isPaused() const;
    double position() const;  // seconds
    double duration() const;  // seconds, 0 while unknown
    bool isEof() const;       // playback reached the end
    bool isIdle() const;      // nothing loaded
    std::string lastError() const;
};
