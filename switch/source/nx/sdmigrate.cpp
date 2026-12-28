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

}  // namespace

std::string run() {
    mkdir(kSwitchDir, 0777);
    const std::string dataDir = kDataDir;
    if (!isDirectory(dataDir)) mkdir(dataDir.c_str(), 0777);

    int moved = 0;
    // Old folders first, so old poster files land in the moved posters folder.
    if (moveFolder(std::string(kSwitchDir) + "/vidiio_posters", dataDir + "/posters")) ++moved;
    if (moveFolder(std::string(kSwitchDir) + "/vidiio_downloads", dataDir + "/downloads")) ++moved;

    // Collect the names first: moving files changes the folder while it is read.
    std::vector<std::string> leftovers;
    DIR* dir = opendir(kSwitchDir);
    if (dir) {
        struct dirent* ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            const std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            leftovers.push_back(name);
        }
        closedir(dir);
    }

    const std::string postersDir = dataDir + "/posters";
    bool postersDirReady = false;
    for (const std::string& name : leftovers) {
        const std::string path = std::string(kSwitchDir) + "/" + name;
        if (isDirectory(path)) continue;  // the data folder and other apps' folders stay
        if (const char* target = legacy::knownTarget(name)) {
            if (moveFile(path, dataDir + "/" + target)) ++moved;
            continue;
        }
        if (legacy::isOldPoster(name)) {
            if (!postersDirReady) {
                if (!isDirectory(postersDir)) mkdir(postersDir.c_str(), 0777);
                postersDirReady = true;
            }
            if (moveFile(path, postersDir + "/" + name)) ++moved;
            continue;
        }
        if (legacy::isSubtitleTemp(name)) {
            if (std::remove(path.c_str()) == 0) ++moved;
            continue;
        }
        // Any other leftover Vidiio or Vidiio Anime file goes into the data folder.
        // The NROs are skipped by isVidiioFile, so the homebrew menu can launch them.
        if (legacy::isVidiioFile(name) && moveFile(path, dataDir + "/" + name)) ++moved;
    }

    if (moved == 0) return std::string();
    return "moved " + std::to_string(moved) + " old SD card item(s) into " + dataDir;
}

}  // namespace sdmigrate
