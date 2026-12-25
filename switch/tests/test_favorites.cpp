// Host unit tests for the Switch favorites ("My List") store (switch/source/core/favorites.*).
#include <cstdio>
#include <string>
#include <vector>

#include "core/favorites.h"
#include "core/log.h"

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

#define CHECK_EQ_INT(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const long long a_ = (long long)(actual);                                \
        const long long e_ = (long long)(expected);                              \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  got %lld expected %lld\n", __FILE__, __LINE__, \
                        a_, e_);                                                 \
        }                                                                        \
    } while (0)

static const char* kPath = "build_host/favorites_test.json";
static const char* kTmp = "build_host/favorites_test.json.tmp";
static const char* kCorrupt = "build_host/favorites_corrupt.json";
static const char* kMissing = "build_host/favorites_missing.json";

static void cleanFiles() {
    std::remove(kPath);
    std::remove(kTmp);
    std::remove(kCorrupt);
    std::remove(kMissing);
}

static bool writeText(const std::string& path, const std::string& text) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t n = std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return n == text.size();
}

static std::string readText(const std::string& path) {
    std::string out;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

static FavoriteEntry makeFav(const std::string& id, const std::string& name, const std::string& type) {
    FavoriteEntry e;
    e.id = id;
    e.type = type;
    e.name = name;
    e.poster = "https://img.example/" + id + ".jpg";
    e.releaseInfo = "2025";
    e.imdbRating = "8.1";
    e.description = "A story.";
    return e;
}

int main() {
    cleanFiles();

    // Add, update and remove in memory.
    {
        FavoriteStore s;
        CHECK(!s.load(kMissing));
        CHECK_EQ_INT(s.size(), 0);
        CHECK(!s.add(FavoriteEntry(), 100));  // empty id is ignored
        CHECK(s.add(makeFav("tt1", "First", "movie"), 100));
        CHECK(s.add(makeFav("tt2", "Second", "series"), 200));
        CHECK(s.add(makeFav("tt3", "Third", "movie"), 300));
        CHECK_EQ_INT(s.size(), 3);
        CHECK(s.has("tt2"));
        CHECK(!s.has("tt9"));
        CHECK_EQ_STR(s.get("tt2")->name, "Second");
        CHECK(s.get("tt9") == nullptr);

        // recent(): newest first.
        std::vector<FavoriteEntry> r = s.recent();
        CHECK_EQ_INT(r.size(), 3);
        if (r.size() == 3) {
            CHECK_EQ_STR(r[0].id, "tt3");
            CHECK_EQ_STR(r[1].id, "tt2");
            CHECK_EQ_STR(r[2].id, "tt1");
        }

        // Adding an existing id updates it and moves it to the top; no duplicate.
        FavoriteEntry again = makeFav("tt1", "First Updated", "movie");
        again.imdbRating = "9.0";
        CHECK(s.add(again, 400));
        CHECK_EQ_INT(s.size(), 3);
        CHECK_EQ_STR(s.get("tt1")->name, "First Updated");
        CHECK_EQ_STR(s.get("tt1")->imdbRating, "9.0");
        CHECK_EQ_INT(s.get("tt1")->addedAt, 400);
        r = s.recent();
        CHECK_EQ_STR(r[0].id, "tt1");

        CHECK(s.remove("tt2"));
        CHECK(!s.remove("tt2"));
        CHECK_EQ_INT(s.size(), 2);
        CHECK(!s.has("tt2"));

        // Save and load round trip.
        CHECK(s.save(kPath));
        FavoriteStore loaded;
        CHECK(loaded.load(kPath));
        CHECK_EQ_INT(loaded.size(), 2);
        CHECK_EQ_STR(loaded.get("tt1")->name, "First Updated");
        CHECK_EQ_STR(loaded.get("tt1")->type, "movie");
        CHECK_EQ_STR(loaded.get("tt1")->poster, "https://img.example/tt1.jpg");
        CHECK_EQ_STR(loaded.get("tt1")->releaseInfo, "2025");
        CHECK_EQ_STR(loaded.get("tt1")->imdbRating, "9.0");
        CHECK_EQ_STR(loaded.get("tt1")->description, "A story.");
        CHECK_EQ_INT(loaded.get("tt3")->addedAt, 300);
        std::vector<FavoriteEntry> lr = loaded.recent();
        CHECK_EQ_STR(lr[0].id, "tt1");
        CHECK_EQ_STR(lr[1].id, "tt3");
    }

    // Duplicate ids in a hand-edited file: the newest copy wins.
    {
        const std::string text =
            "{\"version\":1,\"entries\":["
            "{\"id\":\"tt1\",\"type\":\"movie\",\"name\":\"Old\",\"addedAt\":10},"
            "{\"id\":\"tt2\",\"type\":\"series\",\"name\":\"Keep\",\"addedAt\":20},"
            "{\"id\":\"tt1\",\"type\":\"movie\",\"name\":\"New\",\"addedAt\":30},"
            "{\"name\":\"No id\"},"
            "\"junk\""
            "]}";
        CHECK(writeText(kPath, text));
        FavoriteStore s;
        CHECK(s.load(kPath));
        CHECK_EQ_INT(s.size(), 2);
        CHECK_EQ_STR(s.get("tt1")->name, "New");
        CHECK_EQ_STR(s.recent()[0].id, "tt1");
        CHECK_EQ_STR(s.recent()[1].id, "tt2");
    }

    // Bad and missing files leave the store empty.
    {
        FavoriteStore s;
        CHECK(!s.load(kMissing));
        CHECK_EQ_INT(s.size(), 0);
        CHECK(writeText(kCorrupt, "{not json"));
        CHECK(!s.load(kCorrupt));
        CHECK_EQ_INT(s.size(), 0);
        CHECK(writeText(kCorrupt, "{\"version\":1}"));
        CHECK(!s.load(kCorrupt));
        CHECK_EQ_INT(s.size(), 0);
    }

    // Saving to an empty path fails; a fresh store saves an empty list.
    {
        FavoriteStore s;
        CHECK(!s.save(""));
        CHECK(s.save(kPath));
        const std::string text = readText(kPath);
        CHECK(text.find("\"entries\":[]") != std::string::npos);
        CHECK(text.find("\"version\":1") != std::string::npos);
        FavoriteStore loaded;
        CHECK(loaded.load(kPath));
        CHECK_EQ_INT(loaded.size(), 0);
    }

    cleanFiles();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
