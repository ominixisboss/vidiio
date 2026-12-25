// Colour themes for the Switch UI: the palette table and a small settings file.
#include "theme.h"

#include "strutil.h"

#include <cstdio>
#include <string>

namespace {

// Same order as the Android ColorTheme enum. Red is the default and matches the original
// Switch palette (near-black background, dark surfaces, Vidiio red accent).
constexpr Theme kThemes[] = {
    {"RED", "Red",
     {229, 9, 20}, {255, 255, 255},
     {8, 8, 8}, {18, 18, 18}, {24, 24, 27}, {32, 32, 34}, {20, 20, 22}, {12, 12, 13}, {32, 32, 34}},
    {"BLUE", "Ocean Blue",
     {33, 150, 243}, {255, 255, 255},
     {6, 10, 18}, {14, 20, 32}, {20, 30, 52}, {28, 42, 66}, {15, 23, 38}, {9, 14, 24}, {28, 42, 66}},
    {"GREEN", "Forest Green",
     {76, 175, 80}, {255, 255, 255},
     {6, 14, 9}, {14, 26, 17}, {20, 36, 24}, {28, 50, 32}, {15, 28, 19}, {8, 18, 11}, {28, 50, 32}},
    {"PURPLE", "Royal Purple",
     {156, 39, 176}, {255, 255, 255},
     {12, 7, 20}, {22, 14, 34}, {30, 20, 46}, {42, 28, 62}, {24, 16, 38}, {16, 10, 26}, {42, 28, 62}},
    {"ORANGE", "Amber Orange",
     {255, 152, 0}, {16, 12, 8},
     {16, 11, 5}, {28, 20, 10}, {38, 28, 15}, {54, 38, 18}, {30, 22, 12}, {20, 14, 7}, {54, 38, 18}},
    {"TEAL", "Deep Teal",
     {0, 150, 136}, {255, 255, 255},
     {5, 16, 18}, {11, 28, 31}, {16, 40, 44}, {22, 54, 58}, {12, 31, 35}, {7, 20, 22}, {22, 54, 58}},
    {"PINK", "Rose Pink",
     {236, 64, 122}, {255, 255, 255},
     {18, 8, 16}, {30, 14, 26}, {40, 20, 34}, {56, 28, 48}, {32, 16, 29}, {22, 10, 19}, {56, 28, 48}},
    {"INDIGO", "Indigo Night",
     {92, 107, 192}, {255, 255, 255},
     {8, 10, 22}, {16, 20, 42}, {22, 28, 56}, {30, 38, 74}, {17, 22, 46}, {11, 14, 28}, {30, 38, 74}},
    {"GOLD", "Black & Gold",
     {212, 175, 55}, {14, 11, 4},
     {7, 6, 4}, {20, 17, 10}, {30, 25, 14}, {42, 35, 20}, {22, 18, 11}, {12, 10, 6}, {42, 35, 20}},
    {"MONO", "Mono",
     {245, 245, 245}, {10, 10, 10},
     {0, 0, 0}, {14, 14, 14}, {24, 24, 24}, {34, 34, 34}, {18, 18, 18}, {8, 8, 8}, {34, 34, 34}},
};

constexpr int kThemeCount = static_cast<int>(sizeof(kThemes) / sizeof(kThemes[0]));

bool writeWholeFile(const std::string& path, const std::string& data) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(data.data(), 1, data.size(), f);
    const bool closed = std::fclose(f) == 0;
    return written == data.size() && closed;
}

}  // namespace

int themeCount() { return kThemeCount; }

const Theme& themeAt(int index) {
    if (index < 0 || index >= kThemeCount) index = 0;
    return kThemes[index];
}

int themeIndexById(const std::string& id) {
    const std::string want = strutil::toLower(strutil::trim(id));
    if (want.empty()) return -1;
    for (int i = 0; i < kThemeCount; ++i) {
        if (want == strutil::toLower(kThemes[i].id)) return i;
    }
    return -1;
}

const char* themeIdAt(int index) { return themeAt(index).id; }

int loadThemeIndex(const std::string& path) {
    if (path.empty()) return 0;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return 0;
    char buf[64];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    std::string text(buf, n);
    const size_t nl = text.find_first_of("\r\n");
    if (nl != std::string::npos) text.resize(nl);
    const int idx = themeIndexById(text);
    return idx >= 0 ? idx : 0;
}

bool saveThemeIndex(const std::string& path, int index) {
    if (path.empty()) return false;
    const std::string data = std::string(themeAt(index).id) + "\n";
    const std::string tmp = path + ".tmp";
    if (!writeWholeFile(tmp, data)) {
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // POSIX rename() replaces the target, but the Switch SD filesystem and the Windows
        // CRT rename() refuse to rename onto an existing file: remove the old file first.
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) return true;
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}
