// Host unit tests for the SD card migration name rules (nx/sdmigrate.h).
// sdmigrate.h has no Switch or SDL headers, so the rules run on a PC.
#include <cstdio>
#include <string>

#include "nx/sdmigrate.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                       \
    do {                                                                  \
        ++g_checks;                                                       \
        if (!(cond)) {                                                    \
            ++g_failures;                                                 \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                 \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                      \
    do {                                                                    \
        ++g_checks;                                                         \
        const std::string a_ = (actual);                                    \
        const std::string e_ = (expected);                                  \
        if (a_ != e_) {                                                     \
            ++g_failures;                                                   \
            std::printf("FAIL %s:%d  got [%s] expected [%s]\n", __FILE__,   \
                        __LINE__, a_.c_str(), e_.c_str());                  \
        }                                                                   \
    } while (0)

static std::string targetOf(const char* name) {
    const char* t = sdmigrate::legacy::knownTarget(name);
    return t ? std::string(t) : std::string("<none>");
}

static void testNameHelpers() {
    std::printf("[test] SD card migration name helpers\n");
    CHECK(sdmigrate::legacy::startsWithNoCase("vidiio.log", "vidiio"));
    CHECK(sdmigrate::legacy::startsWithNoCase("VIDIIO_old.txt", "vidiio"));
    CHECK(!sdmigrate::legacy::startsWithNoCase("vidiio", "vidiio_sub_"));
    CHECK(!sdmigrate::legacy::startsWithNoCase("", "v"));
    CHECK(sdmigrate::legacy::endsWithNoCase("vidiio.NRO", ".nro"));
    CHECK(!sdmigrate::legacy::endsWithNoCase("vidiio.log", ".nro"));
    CHECK(!sdmigrate::legacy::endsWithNoCase("nro", ".nro"));
}

static void testNrosAndSubtitleTemps() {
    std::printf("[test] NROs stay and old subtitle temp files are removed\n");
    // The two app files stay in sdmc:/switch/ so the homebrew menu can launch them.
    CHECK(sdmigrate::legacy::isNro("vidiio.nro"));
    CHECK(sdmigrate::legacy::isNro("vidiio-anime.nro"));
    CHECK(sdmigrate::legacy::isNro("VIDIIO.NRO"));
    CHECK(!sdmigrate::legacy::isNro("vidiio.log"));
    // Temporary subtitle files from older builds are deleted, not moved.
    CHECK(sdmigrate::legacy::isSubtitleTemp("vidiio_sub_a.srt"));
    CHECK(sdmigrate::legacy::isSubtitleTemp("vidiio_sub_b.ass"));
    CHECK(!sdmigrate::legacy::isSubtitleTemp("vidiio_subtitle.srt"));
    CHECK(!sdmigrate::legacy::isSubtitleTemp("subtitle_a.srt"));
}

static void testOldPosterFiles() {
    std::printf("[test] old poster cache files move into posters/\n");
    CHECK(sdmigrate::legacy::isOldPoster("vidiio_poster_0123456789abcdef.bin"));
    CHECK(sdmigrate::legacy::isOldPoster("vidiio_poster_abc.BIN"));
    CHECK(!sdmigrate::legacy::isOldPoster("vidiio_poster_0123456789abcdef.bin.tmp"));
    CHECK(!sdmigrate::legacy::isOldPoster("vidiio_poster_0123456789abcdef.jpg"));
    CHECK(!sdmigrate::legacy::isOldPoster("vidiio_posters"));
    CHECK(!sdmigrate::legacy::isOldPoster("other_poster_0123456789abcdef.bin"));
}

static void testVidiioLeftovers() {
    std::printf("[test] leftover Vidiio and Vidiio Anime files move into the data folder\n");
    CHECK(sdmigrate::legacy::isVidiioFile("vidiio.log"));
    CHECK(sdmigrate::legacy::isVidiioFile("vidiio-anime.log"));
    CHECK(sdmigrate::legacy::isVidiioFile("vidiio-anime.prev.log"));
    CHECK(sdmigrate::legacy::isVidiioFile("vidiio_theme.txt"));
    CHECK(sdmigrate::legacy::isVidiioFile("vidiio_anime_arcs.json"));
    CHECK(sdmigrate::legacy::isVidiioFile("vidiio_poster_0123456789abcdef.bin"));
    CHECK(sdmigrate::legacy::isVidiioFile("VIDIIO_old.txt"));
    // The apps stay, subtitle temp files are removed, and other files are not touched.
    CHECK(!sdmigrate::legacy::isVidiioFile("vidiio.nro"));
    CHECK(!sdmigrate::legacy::isVidiioFile("vidiio-anime.nro"));
    CHECK(!sdmigrate::legacy::isVidiioFile("vidiio_sub_a.srt"));
    CHECK(!sdmigrate::legacy::isVidiioFile("hbmenu.nro"));
    CHECK(!sdmigrate::legacy::isVidiioFile("backup_vidiio.txt"));
    CHECK(!sdmigrate::legacy::isVidiioFile(""));
}

static void testKnownTargets() {
    std::printf("[test] known old file names and their names in the data folder\n");
    CHECK_EQ_STR(targetOf("vidiio.log"), "vidiio.log");
    CHECK_EQ_STR(targetOf("vidiio.prev.log"), "vidiio.prev.log");
    CHECK_EQ_STR(targetOf("vidiio-anime.log"), "vidiio-anime.log");
    CHECK_EQ_STR(targetOf("vidiio-anime.prev.log"), "vidiio-anime.prev.log");
    CHECK_EQ_STR(targetOf("vidiio_theme.txt"), "theme.txt");
    CHECK_EQ_STR(targetOf("vidiio_anime_theme.txt"), "anime_theme.txt");
    CHECK_EQ_STR(targetOf("vidiio_progress.json"), "progress.json");
    CHECK_EQ_STR(targetOf("vidiio_favorites.json"), "favorites.json");
    CHECK_EQ_STR(targetOf("vidiio_anime_matches.json"), "anime_matches.json");
    CHECK_EQ_STR(targetOf("vidiio_anime_arcs.json"), "anime_arcs.json");
    // Case does not matter on the SD card.
    CHECK_EQ_STR(targetOf("VIDIIO_THEME.TXT"), "theme.txt");
    // Other names have no fixed target.
    CHECK_EQ_STR(targetOf("vidiio.nro"), "<none>");
    CHECK_EQ_STR(targetOf("vidiio-anime.nro"), "<none>");
    CHECK_EQ_STR(targetOf("vidiio_poster_0123456789abcdef.bin"), "<none>");
    CHECK_EQ_STR(targetOf("vidiio_sub_a.srt"), "<none>");
    CHECK_EQ_STR(targetOf("hbmenu.nro"), "<none>");
    CHECK_EQ_STR(targetOf(""), "<none>");
}

int main() {
    testNameHelpers();
    testNrosAndSubtitleTemps();
    testOldPosterFiles();
    testVidiioLeftovers();
    testKnownTargets();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
