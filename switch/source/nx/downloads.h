// Switch download engine: one worker thread streams a link with libcurl into
// sdmc:/switch/vidiio_downloads/ and keeps an index so downloads survive restarts.
// Switch-only: this file uses libcurl, pthreads and POSIX file calls.
#pragma once

#include "../core/downloads.h"

#include <string>
#include <vector>

namespace vidiio::downloads {

// "sdmc:/switch/vidiio_downloads/" (always ends with a slash).
const char* storageDir();

// Load the index, create the folder and start the worker. Call once at startup.
// Safe to call again after shutdown().
void init();

// Pause the active download, stop the worker and save the index. Call at exit.
void shutdown();

// Add a direct http(s) link to the queue and return its id. Returns "" for a link that
// is not http(s) or when init() was not called. HLS (.m3u8) links are accepted here
// and fail fast in the worker with "HLS streams cannot be downloaded".
std::string enqueue(const std::string& title,
                    const std::string& url,
                    const std::vector<Header>& headers = {},
                    const std::string& quality = "");

// Thread-safe copy of all entries for the UI. The active download has live byte counts.
std::vector<DownloadEntry> snapshot();

// Abort the active download and keep its partial file. Queued -> Paused.
bool pause(const std::string& id);

// Paused / Failed / Cancelled -> Queued (the worker resumes from the partial file).
bool resume(const std::string& id);

// Abort and mark Cancelled, deleting the partial file. Done entries cannot be cancelled.
bool cancel(const std::string& id);

// Same as resume(); for a Failed entry it starts the download again.
bool retry(const std::string& id);

// Cancel if active, delete the file (partial or finished) and erase the entry.
bool removeFile(const std::string& id);

}  // namespace vidiio::downloads
