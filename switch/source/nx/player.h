// libmpv wrapper for the Switch: software render API + Switch audio output (ao_hos).
#pragma once

#include "core/animeprefs.h"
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

    // One subtitle track of the loaded file: embedded in the stream, or an external file
    // added with addSubtitle().
    struct SubtitleTrackInfo {
        int id = -1;            // mpv track id
        std::string lang;       // language tag as the file stores it ("eng", "hin", ...)
        std::string title;      // track title, e.g. "SDH"
        std::string codec;      // "subrip", "ass", ...
        bool external = false;  // true for a file added with addSubtitle()
        bool selected = false;  // mpv shows this track now
    };
    // Subtitle tracks of the loaded stream (embedded tracks and external files), in mpv
    // order. Empty before a file is loaded.
    std::vector<SubtitleTrackInfo> subtitleTracks() const;
    // Select a subtitle track by its mpv track id. id < 0 turns subtitles off.
    bool selectSubtitle(int id);

    // One audio track of the loaded stream (mpv track-list).
    struct AudioTrackInfo {
        int id = -1;
        std::string lang;   // "jpn", "eng", "und", ... (may be empty)
        std::string title;  // track title, e.g. "English 5.1"
        bool selected = false;
    };
    // Audio tracks of the loaded stream, in mpv order. Empty before a file is loaded.
    std::vector<AudioTrackInfo> audioTracks() const;
    // Select an audio track by its mpv track id. id < 0 returns to automatic selection
    // (mpv picks from alang, so the app's audio mode decides). A manual pick applies to
    // the current stream only: the next load() resets it to automatic.
    bool selectAudio(int id);

    // Vidiio Anime: Subbed = Japanese audio first with English subtitles picked as usual;
    // Dubbed = English audio first with no subtitle picked on load; Both = Japanese audio
    // first, then English, with English subtitles picked as usual. Stays in effect for
    // every later load(); call it before load().
    void setAnimeLanguageMode(AnimeAudio audio);

    bool isPaused() const;
    // True when mpv paused playback to wait for network data (cache underrun, for example
    // on slow Wi-Fi). The stream is buffering, not frozen.
    bool isBuffering() const;
    double position() const;  // seconds
    double duration() const;  // seconds, 0 while unknown
    bool isEof() const;       // playback reached the end
    bool isIdle() const;      // nothing loaded
    bool isFileLoaded() const;   // mpv has opened the current file (track list is known)
    bool hasVideoFrame() const;  // mpv has drawn a video frame for the current stream
    // True when a stream is loaded and audio goes to mpv's "null" output (no sound device).
    bool audioUnavailable() const;
    std::string lastError() const;
};
