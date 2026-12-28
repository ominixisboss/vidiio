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
     {229, 9, 20}, {255, 138, 0}, {255, 255, 255},
     {8, 8, 8}, {18, 18, 18}, {24, 24, 27}, {32, 32, 34}, {20, 20, 22}, {12, 12, 13}, {32, 32, 34}},
    {"BLUE", "Ocean Blue",
     {33, 150, 243}, {0, 229, 255}, {255, 255, 255},
     {6, 10, 18}, {14, 20, 32}, {20, 30, 52}, {28, 42, 66}, {15, 23, 38}, {9, 14, 24}, {28, 42, 66}},
    {"GREEN", "Forest Green",
     {76, 175, 80}, {174, 234, 0}, {255, 255, 255},
     {6, 14, 9}, {14, 26, 17}, {20, 36, 24}, {28, 50, 32}, {15, 28, 19}, {8, 18, 11}, {28, 50, 32}},
    {"PURPLE", "Royal Purple",
     {156, 39, 176}, {255, 64, 129}, {255, 255, 255},
     {12, 7, 20}, {22, 14, 34}, {30, 20, 46}, {42, 28, 62}, {24, 16, 38}, {16, 10, 26}, {42, 28, 62}},
    {"ORANGE", "Amber Orange",
     {255, 152, 0}, {255, 214, 0}, {16, 12, 8},
     {16, 11, 5}, {28, 20, 10}, {38, 28, 15}, {54, 38, 18}, {30, 22, 12}, {20, 14, 7}, {54, 38, 18}},
    {"TEAL", "Deep Teal",
     {0, 150, 136}, {64, 196, 255}, {255, 255, 255},
     {5, 16, 18}, {11, 28, 31}, {16, 40, 44}, {22, 54, 58}, {12, 31, 35}, {7, 20, 22}, {22, 54, 58}},
    {"PINK", "Rose Pink",
     {236, 64, 122}, {255, 171, 64}, {255, 255, 255},
     {18, 8, 16}, {30, 14, 26}, {40, 20, 34}, {56, 28, 48}, {32, 16, 29}, {22, 10, 19}, {56, 28, 48}},
    {"INDIGO", "Indigo Night",
     {92, 107, 192}, {171, 71, 188}, {255, 255, 255},
     {8, 10, 22}, {16, 20, 42}, {22, 28, 56}, {30, 38, 74}, {17, 22, 46}, {11, 14, 28}, {30, 38, 74}},
    {"GOLD", "Black & Gold",
     {212, 175, 55}, {255, 224, 130}, {14, 11, 4},
     {7, 6, 4}, {20, 17, 10}, {30, 25, 14}, {42, 35, 20}, {22, 18, 11}, {12, 10, 6}, {42, 35, 20}},
    {"MONO", "Mono",
     {245, 245, 245}, {176, 176, 176}, {10, 10, 10},
     {0, 0, 0}, {14, 14, 14}, {24, 24, 24}, {34, 34, 34}, {18, 18, 18}, {8, 8, 8}, {34, 34, 34}},
    // Switch-only themes for the Vidiio Anime NRO (not offered by the main Vidiio app).
    {"STRAW", "Straw Hat",
     {244, 180, 36}, {255, 94, 58}, {20, 14, 2},
     {6, 9, 18}, {12, 18, 34}, {17, 26, 48}, {24, 36, 64}, {14, 21, 40}, {8, 12, 24}, {24, 36, 64}},
    {"GRANDLINE", "Grand Line",
     {0, 196, 220}, {0, 110, 255}, {2, 18, 22},
     {3, 13, 20}, {8, 24, 34}, {12, 34, 48}, {17, 47, 66}, {10, 28, 40}, {5, 17, 26}, {17, 47, 66}},
    {"GEAR5", "Gear Five",
     {255, 232, 130}, {255, 255, 255}, {18, 14, 4},
     {12, 12, 14}, {22, 22, 26}, {32, 32, 37}, {46, 46, 52}, {26, 26, 30}, {14, 14, 17}, {46, 46, 52}},
    {"SUNNY", "Sunny",
     {255, 94, 58}, {255, 196, 0}, {18, 10, 8},
     {5, 14, 16}, {10, 24, 28}, {15, 35, 41}, {21, 49, 57}, {12, 29, 34}, {7, 18, 21}, {21, 49, 57}},
    // Bright streaming-service palettes: Funimation (purple to pink on deep violet) and
    // HiDive (orange to gold on navy).
    {"FUNIMATION", "Funimation",
     {168, 85, 247}, {255, 64, 160}, {255, 255, 255},
     {14, 8, 30}, {24, 14, 48}, {32, 19, 62}, {46, 27, 84}, {27, 16, 52}, {10, 6, 22}, {46, 27, 84}},
    {"HIDIVE", "HiDive",
     {255, 122, 0}, {255, 202, 40}, {26, 12, 2},
     {6, 12, 28}, {12, 22, 48}, {17, 30, 62}, {25, 42, 84}, {14, 25, 54}, {4, 9, 22}, {25, 42, 84}},
};

constexpr int kStandardThemeCount = 10;  // the Android-matching list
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

int themeStandardCount() { return kStandardThemeCount; }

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

int loadThemeIndex(const std::string& path, int fallback) {
    const int fb = (fallback >= 0 && fallback < kThemeCount) ? fallback : 0;
    if (path.empty()) return fb;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return fb;
    char buf[64];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    std::string text(buf, n);
    const size_t nl = text.find_first_of("\r\n");
    if (nl != std::string::npos) text.resize(nl);
    const int idx = themeIndexById(text);
    return idx >= 0 ? idx : fb;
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
