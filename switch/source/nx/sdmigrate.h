// Startup SD card layout: every file the app writes lives in sdmc:/switch/vidiio/.
// Older builds wrote them directly into sdmc:/switch/; run() moves them once.
#pragma once

#include <string>

namespace sdmigrate {

// Create sdmc:/switch/vidiio/ and move old files and folders (logs, theme, progress,
// favorites, anime matches/arcs, posters, downloads) from sdmc:/switch/ into it. Files
// already in the data folder are kept and the old copy is removed. Returns what was moved
// ("" when nothing was left in sdmc:/switch/). Safe to call at every start.
std::string run();

}  // namespace sdmigrate
