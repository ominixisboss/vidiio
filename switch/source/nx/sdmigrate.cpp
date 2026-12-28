// Moves Vidiio's SD card files into the sdmc:/switch/vidiio/ data folder.
// Switch-only: libnx fsdev paths and POSIX file calls.
#include "sdmigrate.h"

#include "core/edition.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <vector>

namespace sdmigrate {
namespace {

constexpr const char* kSwitchDir = "sdmc:/switch";

// Files an older build wrote directly into sdmc:/switch/: old name -> name in the data folder.
struct FileMove {
    const char* from;
    const char* to;
};
constexpr FileMove kOldFiles[] = {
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

bool pathExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

bool isDirectory(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

// Copy one file byte for byte (fallback when a rename fails). Leaves no half copy behind.
bool copyFile(const std::string& from, const std::string& to) {
    std::FILE* src = std::fopen(from.c_str(), "rb");
    if (!src) return false;
    std::FILE* dst = std::fopen(to.c_str(), "wb");
    if (!dst) {
        std::fclose(src);
        return false;
    }
    bool ok = true;
    char buf[64 * 1024];
    for (;;) {
        const size_t n = std::fread(buf, 1, sizeof(buf), src);
        if (n > 0 && std::fwrite(buf, 1, n, dst) != n) {
            ok = false;
            break;
        }
        if (n < sizeof(buf)) {
            if (std::ferror(src)) ok = false;
            break;
        }
    }
    if (std::fflush(dst) != 0) ok = false;
    if (std::fclose(dst) != 0) ok = false;
    std::fclose(src);
    if (!ok) std::remove(to.c_str());
    return ok;
}

// Move one file into the data folder. A file already at the target wins and the old copy
// is removed. Returns true when an old file was moved or cleaned up.
bool moveFile(const std::string& from, const std::string& to) {
    if (!pathExists(from)) return false;
    if (pathExists(to)) {
        std::remove(from.c_str());
        return true;
    }
    if (std::rename(from.c_str(), to.c_str()) == 0) return true;
    // Some setups refuse a rename across folders: copy, then remove the old file.
    if (copyFile(from, to)) {
        std::remove(from.c_str());
        return true;
    }
    return false;
}

// Move the files of an old folder into a folder of the data folder (posters, downloads).
// A folder rename is tried first; that is instant on the SD card. Returns true when
// something was moved.
bool moveFolder(const std::string& from, const std::string& to) {
    if (!isDirectory(from)) return false;
    if (!pathExists(to) && std::rename(from.c_str(), to.c_str()) == 0) return true;
    if (!isDirectory(to)) mkdir(to.c_str(), 0777);
    bool moved = false;
    DIR* dir = opendir(from.c_str());
    if (dir) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            const std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            const std::string src = from + "/" + name;
            const std::string dst = to + "/" + name;
            if (isDirectory(src)) continue;  // both old folders hold files only
            if (pathExists(dst)) {
                std::remove(src.c_str());
                moved = true;
            } else if (moveFile(src, dst)) {
                moved = true;
            }
        }
        closedir(dir);
    }
    rmdir(from.c_str());  // only removes the folder when every file moved out
    return moved;
}

// Remove temporary subtitle files (vidiio_sub_a.srt, ...) old builds left in sdmc:/switch/.
int removeOldSubtitleFiles() {
    DIR* dir = opendir(kSwitchDir);
    if (!dir) return 0;
    std::vector<std::string> names;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        const std::string name = ent->d_name;
        if (name.compare(0, 11, "vidiio_sub_") == 0) names.push_back(name);
    }
    closedir(dir);
    int removed = 0;
    for (const std::string& name : names) {
        const std::string path = std::string(kSwitchDir) + "/" + name;
        if (!isDirectory(path) && std::remove(path.c_str()) == 0) ++removed;
    }
    return removed;
}

}  // namespace

std::string run() {
    mkdir(kSwitchDir, 0777);
    const std::string dataDir = kDataDir;
    if (!isDirectory(dataDir)) mkdir(dataDir.c_str(), 0777);

    int moved = 0;
    for (const FileMove& f : kOldFiles) {
        if (moveFile(std::string(kSwitchDir) + "/" + f.from, dataDir + "/" + f.to)) ++moved;
    }
    if (moveFolder(std::string(kSwitchDir) + "/vidiio_posters", dataDir + "/posters")) ++moved;
    if (moveFolder(std::string(kSwitchDir) + "/vidiio_downloads", dataDir + "/downloads")) ++moved;
    moved += removeOldSubtitleFiles();

    if (moved == 0) return std::string();
    return "moved " + std::to_string(moved) + " old SD card item(s) into " + dataDir;
}

}  // namespace sdmigrate
