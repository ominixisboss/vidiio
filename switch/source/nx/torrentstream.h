// Embedded BitTorrent video streaming for the Switch build.
//
// TorrentStream starts a worker thread that joins trackers (HTTP/HTTPS announce and BEP 15
// UDP), talks the peer wire
// protocol (BEP 3), fetches torrent metadata with ut_metadata (BEP 9) when the link is a
// magnet, downloads the selected video file piece by piece (SHA-1 checked) into a bounded
// RAM cache and serves it to mpv from a tiny HTTP Range server on 127.0.0.1.
//
// Usage from app.cpp:
//   std::string err;
//   if (!TorrentStream::instance().start(magnetOrTorrentUrl, fileIndex, err)) { error = err; }
//   // wait (poll, ~50-100 ms) until streamUrl() is not empty (it appears when the file is
//   // known and the local server is listening), then give streamUrl() to the player.
//   TorrentStream::instance().stop();  // when leaving the player
#pragma once

#include <memory>
#include <string>
#include <vector>

class TorrentStream {
public:
    static TorrentStream& instance();

    // Accepts a magnet URI, a 40-hex infohash, or an http(s) URL to a .torrent file.
    // preferredFileIndex is the file the addon chose inside the torrent (Stremio fileIdx),
    // or -1 to pick the best video file automatically.
    // Non-blocking: starts a worker thread. Returns false + err for invalid input or start failure.
    bool start(const std::string& magnetOrTorrentUrl, int preferredFileIndex, std::string& err);
    void stop();
    bool active() const;

    // "http://127.0.0.1:<port>/stream" once the local server is listening and the video
    // file is known; empty before that.
    std::string streamUrl() const;

    struct FileEntry {
        int index = 0;
        std::string path;
        long long size = 0;
        bool isVideo = false;
    };

    struct Status {
        std::string name;
        // "Starting", "Fetching metadata", "Connecting peers", "Buffering", "Streaming",
        // "Stalled", "Error", "Stopped"
        std::string phase;
        int peers = 0;
        int seeds = 0;
        int progressPct = 0;
        double speedKBps = 0.0;
        long long totalBytes = 0;
        long long downloadedBytes = 0;
        int fileIndex = -1;
        int fileCount = 0;
        std::string error;
    };

    Status status() const;
    std::vector<FileEntry> files() const;

    // Switch the video file being streamed. Active HTTP streams are closed so the player
    // can reconnect (mpv picks up the new source when restarted). Returns false for a bad index.
    bool selectFile(int index);

private:
    TorrentStream();
    ~TorrentStream();
    TorrentStream(const TorrentStream&) = delete;
    TorrentStream& operator=(const TorrentStream&) = delete;

    struct Impl;
    std::unique_ptr<Impl> impl_;
};
