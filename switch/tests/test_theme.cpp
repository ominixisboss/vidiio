// Host tests for the Switch colour themes and their settings file.
#include "core/theme.h"

#include <cstdio>
#include <cstring>
#include <string>

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++g_checks;                                                          \
        if (!(cond)) {                                                       \
            ++g_failures;                                                    \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

#define CHECK_EQ_STR(a, b)                                                   \
    do {                                                                     \
        ++g_checks;                                                          \
        const std::string va = (a);                                          \
        const std::string vb = (b);                                          \
        if (va != vb) {                                                      \
            ++g_failures;                                                    \
            std::printf("FAIL %s:%d  \"%s\" != \"%s\"\n", __FILE__, __LINE__, \
                        va.c_str(), vb.c_str());                             \
        }                                                                    \
    } while (0)

#define CHECK_EQ_INT(a, b)                                                   \
    do {                                                                     \
        ++g_checks;                                                          \
        const int va = static_cast<int>(a);                                  \
        const int vb = static_cast<int>(b);                                  \
        if (va != vb) {                                                      \
            ++g_failures;                                                    \
            std::printf("FAIL %s:%d  %d != %d\n", __FILE__, __LINE__, va, vb); \
        }                                                                    \
    } while (0)

static void testThemeTable() {
    std::printf("[test] theme table\n");
    // The main Vidiio app offers the 10 Android-matching themes; the table adds 6 Switch-only
    // themes for the Vidiio Anime NRO.
    CHECK_EQ_INT(themeStandardCount(), 10);
    CHECK_EQ_INT(themeCount(), 16);
    // Default theme is the original Vidiio red.
    CHECK_EQ_STR(themeAt(0).id, "RED");
    CHECK_EQ_STR(themeAt(0).name, "Red");
    CHECK_EQ_INT(themeAt(0).accent.r, 229);
    CHECK_EQ_INT(themeAt(0).accent.g, 9);
    CHECK_EQ_INT(themeAt(0).accent.b, 20);
    CHECK_EQ_INT(themeAt(0).onAccent.r, 255);
    CHECK_EQ_INT(themeAt(0).bg.r, 8);
    // Out-of-range indexes fall back to the default theme.
    CHECK_EQ_STR(themeAt(-1).id, "RED");
    CHECK_EQ_STR(themeAt(999).id, "RED");

    // Every theme has a unique id and name, and every colour is fully opaque.
    for (int i = 0; i < themeCount(); ++i) {
        const Theme& t = themeAt(i);
        CHECK(t.id != nullptr && t.id[0] != '\0');
        CHECK(t.name != nullptr && t.name[0] != '\0');
        // Accent and background must differ so focus rings are always visible.
        CHECK(t.accent.r != t.bg.r || t.accent.g != t.bg.g || t.accent.b != t.bg.b);
        // The second accent must differ from the first so gradients are visible.
        CHECK(t.accent.r != t.accent2.r || t.accent.g != t.accent2.g || t.accent.b != t.accent2.b);
        // Accent text must differ from the accent fill.
        CHECK(t.onAccent.r != t.accent.r || t.onAccent.g != t.accent.g || t.onAccent.b != t.accent.b);
        // Surfaces get lighter in the right order: bg < row < panelHi.
        CHECK(t.bg.r + t.bg.g + t.bg.b < t.row.r + t.row.g + t.row.b);
        CHECK(t.row.r + t.row.g + t.row.b < t.panelHi.r + t.panelHi.g + t.panelHi.b);
        for (int j = i + 1; j < themeCount(); ++j) {
            CHECK(strcmp(t.id, themeAt(j).id) != 0);
            CHECK(strcmp(t.name, themeAt(j).name) != 0);
        }
    }

    // Contrast: onAccent is light on dark accents and dark on light accents.
    CHECK_EQ_INT(themeAt(themeIndexById("BLUE")).onAccent.r, 255);
    CHECK(themeAt(themeIndexById("GOLD")).onAccent.r < 64);
    CHECK(themeAt(themeIndexById("ORANGE")).onAccent.r < 64);
    CHECK(themeAt(themeIndexById("MONO")).onAccent.r < 64);

    // Switch-only themes for the Vidiio Anime NRO come after the 10 standard themes.
    CHECK_EQ_STR(themeIdAt(10), "STRAW");
    CHECK_EQ_STR(themeAt(10).name, "Straw Hat");
    CHECK_EQ_STR(themeIdAt(11), "GRANDLINE");
    CHECK_EQ_STR(themeAt(11).name, "Grand Line");
    CHECK_EQ_STR(themeIdAt(12), "GEAR5");
    CHECK_EQ_STR(themeAt(12).name, "Gear Five");
    CHECK_EQ_STR(themeIdAt(13), "SUNNY");
    CHECK_EQ_STR(themeAt(13).name, "Sunny");
    CHECK(themeAt(10).onAccent.r < 64);
    CHECK(themeAt(11).onAccent.r < 64);
    CHECK(themeAt(12).onAccent.r < 64);
    CHECK(themeAt(13).onAccent.r < 64);

    // Bright Funimation and HiDive themes for the Vidiio Anime NRO.
    CHECK_EQ_STR(themeIdAt(14), "FUNIMATION");
    CHECK_EQ_STR(themeAt(14).name, "Funimation");
    CHECK_EQ_INT(themeAt(14).accent.r, 168);
    CHECK_EQ_INT(themeAt(14).accent2.r, 255);
    CHECK_EQ_INT(themeAt(14).onAccent.r, 255);
    CHECK_EQ_STR(themeIdAt(15), "HIDIVE");
    CHECK_EQ_STR(themeAt(15).name, "HiDive");
    CHECK_EQ_INT(themeAt(15).accent.r, 255);
    CHECK_EQ_INT(themeAt(15).accent2.b, 40);
    CHECK(themeAt(15).onAccent.r < 64);
}

static void testThemeLookup() {
    std::printf("[test] theme lookup\n");
    CHECK_EQ_INT(themeIndexById("RED"), 0);
    CHECK_EQ_INT(themeIndexById("blue"), 1);
    CHECK_EQ_INT(themeIndexById("  Teal \r\n"), 5);
    CHECK_EQ_INT(themeIndexById("PURPLE"), 3);
    CHECK_EQ_INT(themeIndexById("GOLD"), 8);
    CHECK_EQ_INT(themeIndexById("mono"), 9);
    CHECK_EQ_INT(themeIndexById("STRAW"), 10);
    CHECK_EQ_INT(themeIndexById("grandline"), 11);
    CHECK_EQ_INT(themeIndexById("Gear5"), 12);
    CHECK_EQ_INT(themeIndexById("sunny"), 13);
    CHECK_EQ_INT(themeIndexById("Funimation"), 14);
    CHECK_EQ_INT(themeIndexById("hidive"), 15);
    CHECK_EQ_INT(themeIndexById(""), -1);
    CHECK_EQ_INT(themeIndexById("not a theme"), -1);
    CHECK_EQ_STR(themeIdAt(1), "BLUE");
    CHECK_EQ_STR(themeIdAt(-5), "RED");
    for (int i = 0; i < themeCount(); ++i) {
        CHECK_EQ_INT(themeIndexById(themeIdAt(i)), i);
    }
}

static void testThemeFile() {
    std::printf("[test] theme file\n");
    const std::string path = "build_host/theme_test.txt";
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());

    // Missing file: default theme.
    // Missing file: default theme, or the fallback asked for (Vidiio Anime uses STRAW = 10).
    CHECK_EQ_INT(loadThemeIndex(path), 0);
    CHECK_EQ_INT(loadThemeIndex(""), 0);
    CHECK_EQ_INT(loadThemeIndex(path, 10), 10);
    CHECK_EQ_INT(loadThemeIndex("", 10), 10);
    CHECK_EQ_INT(loadThemeIndex(path, -3), 0);
    CHECK_EQ_INT(loadThemeIndex(path, 999), 0);
    CHECK(!saveThemeIndex("", 2));

    // Save and load every theme.
    for (int i = 0; i < themeCount(); ++i) {
        CHECK(saveThemeIndex(path, i));
        CHECK_EQ_INT(loadThemeIndex(path), i);
        std::FILE* leftover = std::fopen((path + ".tmp").c_str(), "rb");
        CHECK(leftover == nullptr);  // the temp file was renamed away
        if (leftover) std::fclose(leftover);
    }

    // Saved file is plain text: the id plus a newline.
    CHECK(saveThemeIndex(path, 5));
    std::FILE* f = std::fopen(path.c_str(), "rb");
    CHECK(f != nullptr);
    if (f) {
        char buf[32] = {0};
        const size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
        std::fclose(f);
        CHECK_EQ_STR(std::string(buf, n), "TEAL\n");
    }

    // Unknown or messy content falls back to the default theme.
    auto writeText = [](const std::string& p, const std::string& text) {
        std::FILE* w = std::fopen(p.c_str(), "wb");
        if (w) {
            std::fwrite(text.data(), 1, text.size(), w);
            std::fclose(w);
        }
    };
    writeText(path, "rainbow\n");
    CHECK_EQ_INT(loadThemeIndex(path), 0);
    CHECK_EQ_INT(loadThemeIndex(path, 10), 10);
    writeText(path, "");
    CHECK_EQ_INT(loadThemeIndex(path), 0);
    writeText(path, "  indigo  \r\nextra\n");
    CHECK_EQ_INT(loadThemeIndex(path), 7);
    // Switch-only theme ids round-trip like the standard ones.
    writeText(path, "sunny\n");
    CHECK_EQ_INT(loadThemeIndex(path), 13);
    writeText(path, "hidive\n");
    CHECK_EQ_INT(loadThemeIndex(path), 15);

    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
}

int main() {
    testThemeTable();
    testThemeLookup();
    testThemeFile();
    std::printf("test_theme: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
