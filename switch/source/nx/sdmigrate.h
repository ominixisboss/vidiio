// Startup SD card layout: every file the app writes lives in sdmc:/switch/vidiio/.
// Older builds wrote them directly into sdmc:/switch/; run() moves them once.
#pragma once

#include <cstddef>
#include <string>

namespace sdmigrate {

// Name rules for leftover files directly in sdmc:/switch/ (the homebrew folder). They are
// inline so the host tests can check them without the Switch headers.
namespace legacy {

// Case-insensitive prefix/suffix checks (the SD card filesystem ignores case).
inline bool startsWithNoCase(const std::string& text, const char* prefix) {
    std::size_t i = 0;
    for (; prefix[i] != '\0'; ++i) {
        if (i >= text.size()) return false;
        char a = text[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline bool endsWithNoCase(const std::string& text, const char* suffix) {
    const std::string s(suffix);
    if (text.size() < s.size()) return false;
    return startsWithNoCase(text.substr(text.size() - s.size()), suffix);
}

// The two app NROs stay in sdmc:/switch/ so the homebrew menu can launch them.
inline bool isNro(const std::string& name) {
    return endsWithNoCase(name, ".nro");
}

// Temporary subtitle files (vidiio_sub_a.srt, ...) old builds left in sdmc:/switch/.
inline bool isSubtitleTemp(const std::string& name) {
    return startsWithNoCase(name, "vidiio_sub_");
}

// Old poster cache files written directly into sdmc:/switch/ before the posters folder
// existed (vidiio_poster_<16 hex>.bin). They move into posters/.
inline bool isOldPoster(const std::string& name) {
    return startsWithNoCase(name, "vidiio_poster_") && endsWithNoCase(name, ".bin");
}

// Any other file that belongs to Vidiio or Vidiio Anime and is still in sdmc:/switch/.
// The NROs stay, and temporary subtitle files are removed instead of moved.
inline bool isVidiioFile(const std::string& name) {
    if (name.empty() || isNro(name) || isSubtitleTemp(name)) return false;
    return startsWithNoCase(name, "vidiio");
}

// Data folder name for a file an older build wrote directly into sdmc:/switch/, or
// nullptr for other names.
inline const char* knownTarget(const std::string& name) {
    struct Pair {
        const char* from;
        const char* to;
    };
    static const Pair kPairs[] = {
        {"vidiio.prev.log", "vidiio.prev.log"},
        {"vidiio.log", "vidiio.log"},
        {"vidiio-anime.prev.log", "vidiio-anime.prev.log"},
        {"vidiio-anime.log", "vidiio-anime.log"},
        {"vidiio_theme.txt", "theme.txt"},
        {"vidiio_anime_theme.txt", "anime_theme.txt"},
        {"vidiio_progress.json", "progress.json"},
        {"vidiio_favorites.json", "favorites.json"},
        {"vidiio_anime_matches.json", "anime_matches.json"},
        {"vidiio_anime_arcs.json", "anime_arcs.json"},
    };
    for (const Pair& p : kPairs) {
        // Same length and equal without case: the SD card ignores case.
        if (std::string(p.from).size() == name.size() && startsWithNoCase(name, p.from)) return p.to;
    }
    return nullptr;
}

}  // namespace legacy

// Create sdmc:/switch/vidiio/ and move old files and folders (logs, theme, progress,
// favorites, anime matches/arcs, posters, downloads) from sdmc:/switch/ into it. Old
// poster cache files (vidiio_poster_*.bin) go into posters/, temporary subtitle files are
// removed, and any other leftover file whose name starts with "vidiio" (except the two
// NROs) moves into the data folder. Files already in the data folder are kept and the old
// copy is removed. Returns what was moved ("" when nothing was left in sdmc:/switch/).
// Safe to call at every start.
std::string run();

}  // namespace sdmigrate
