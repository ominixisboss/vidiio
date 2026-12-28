// Host unit tests for the pure helpers of the Switch poster cache (nx/posters.h).
// posters.h only forward-declares the SDL types, so no SDL or libcurl is needed here.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "nx/posters.h"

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

static void testUrlsAndHash() {
    std::printf("[test] url check and hash\n");
    CHECK(posterutil::isHttpUrl("http://a.example/x.jpg"));
    CHECK(posterutil::isHttpUrl("https://images.metahub.space/poster/medium/tt0816692/img"));
    CHECK(posterutil::isHttpUrl("HTTPS://A.EXAMPLE/x.jpg"));
    CHECK(!posterutil::isHttpUrl(""));
    CHECK(!posterutil::isHttpUrl("ftp://a.example/x.jpg"));
    CHECK(!posterutil::isHttpUrl("https:/a.example/x.jpg"));
    CHECK(!posterutil::isHttpUrl("magnet:?xt=urn:btih:abc"));
    CHECK(!posterutil::isHttpUrl("https://"));

    // Known FNV-1a 64-bit vectors.
    CHECK(posterutil::fnv1a64("a") == 0xaf63dc4c8601ec8cULL);
    CHECK(posterutil::fnv1a64("foobar") == 0x85944171f73967e8ULL);
    CHECK(posterutil::fnv1a64("https://a.example/x.jpg") != posterutil::fnv1a64("https://a.example/y.jpg"));

    const std::string name = posterutil::cacheFileName("https://a.example/x.jpg");
    CHECK_EQ_STR(name, "vidiio_poster_" + posterutil::hexHash(posterutil::fnv1a64("https://a.example/x.jpg")) + ".bin");
    CHECK_EQ_INT(name.size(), std::string("vidiio_poster_").size() + 16 + 4);
    CHECK(posterutil::cacheFileName("https://a.example/x.jpg") != posterutil::cacheFileName("https://a.example/y.jpg"));
    CHECK_EQ_STR(posterutil::cachePath("https://a.example/x.jpg"),
                 "sdmc:/switch/vidiio/posters/" + name);
    CHECK_EQ_STR(posterutil::hexHash(0), "0000000000000000");
    CHECK_EQ_STR(posterutil::hexHash(0x0123456789abcdefULL), "0123456789abcdef");
    CHECK_EQ_STR(posterutil::textureKey("https://a.example/x.jpg", 40, 56), "https://a.example/x.jpg|40x56");
    CHECK_EQ_STR(posterutil::textureKey("https://a.example/x.jpg", 40, 56, true), "https://a.example/x.jpg|40x56|cover");
}

static void testCacheBlob() {
    std::printf("[test] cache blob\n");
    const std::vector<uint8_t> src = {255, 0, 0,   255, 0, 255, 0,   255, 0, 0, 255, 128,   10, 20, 30, 40};  // 2x2
    const std::vector<uint8_t> blob = posterutil::encodeCache(2, 2, src.data());
    CHECK_EQ_INT(blob.size(), 12 + 16);
    if (blob.size() == 28) {
        CHECK(blob[0] == 'V' && blob[1] == 'P' && blob[2] == '0' && blob[3] == '1');
        CHECK_EQ_INT(blob[4], 2);  // little-endian width
        CHECK_EQ_INT(blob[8], 2);  // little-endian height
    }

    int w = 0;
    int h = 0;
    std::vector<uint8_t> out;
    CHECK(posterutil::decodeCache(blob, w, h, out));
    CHECK_EQ_INT(w, 2);
    CHECK_EQ_INT(h, 2);
    CHECK(out == src);

    std::vector<uint8_t> bad = blob;
    bad[0] = 'X';
    CHECK(!posterutil::decodeCache(bad, w, h, out));

    std::vector<uint8_t> trunc = blob;
    trunc.pop_back();
    CHECK(!posterutil::decodeCache(trunc, w, h, out));

    std::vector<uint8_t> extra = blob;
    extra.push_back(0);
    CHECK(!posterutil::decodeCache(extra, w, h, out));

    std::vector<uint8_t> zeroDim = blob;
    zeroDim[4] = 0;
    CHECK(!posterutil::decodeCache(zeroDim, w, h, out));

    std::vector<uint8_t> tooWide = blob;
    tooWide[4] = static_cast<uint8_t>(posterutil::kMaxCacheWidth + 1);
    CHECK(!posterutil::decodeCache(tooWide, w, h, out));

    CHECK(!posterutil::decodeCache(std::vector<uint8_t>{}, w, h, out));
    CHECK(!posterutil::decodeCache(std::vector<uint8_t>(8, 0), w, h, out));

    CHECK(posterutil::encodeCache(0, 2, src.data()).empty());
    CHECK(posterutil::encodeCache(2, 2, nullptr).empty());
    CHECK(posterutil::encodeCache(500, 500, src.data()).empty());  // over the stored size cap
    std::vector<uint8_t> maxSized(static_cast<size_t>(posterutil::kMaxCacheWidth) *
                                      static_cast<size_t>(posterutil::kMaxCacheHeight) * 4u,
                                  7);
    CHECK_EQ_INT(posterutil::encodeCache(static_cast<int>(posterutil::kMaxCacheWidth),
                                         static_cast<int>(posterutil::kMaxCacheHeight),
                                         maxSized.data())
                     .size(),
                 12 + maxSized.size());
}

static void testPrefetchAhead() {
    std::printf("[test] prefetch range\n");
    int b = -1, e = -1;
    // Home rail: window of 8 cards, 4 cards ahead.
    posterutil::prefetchAhead(0, 8, 20, posterutil::kRailPrefetch, b, e);
    CHECK_EQ_INT(b, 8);
    CHECK_EQ_INT(e, 12);
    // Near the end: stops at the list size.
    posterutil::prefetchAhead(10, 8, 20, 4, b, e);
    CHECK_EQ_INT(b, 18);
    CHECK_EQ_INT(e, 20);
    // At the end: nothing to prefetch.
    posterutil::prefetchAhead(12, 8, 20, 4, b, e);
    CHECK_EQ_INT(b, 0);
    CHECK_EQ_INT(e, 0);
    // Browse grid of 6 columns: next two rows after the visible row 3.
    posterutil::prefetchAhead(3 * 6, 6, 40, posterutil::kGridPrefetchRows * 6, b, e);
    CHECK_EQ_INT(b, 24);
    CHECK_EQ_INT(e, 36);
    // Row before a partial last row: only the two remaining cards of the list.
    posterutil::prefetchAhead(5 * 6, 6, 38, 12, b, e);
    CHECK_EQ_INT(b, 36);
    CHECK_EQ_INT(e, 38);
    // Last grid row: no next row, so nothing to prefetch.
    posterutil::prefetchAhead(6 * 6, 6, 38, 12, b, e);
    CHECK_EQ_INT(b, 0);
    CHECK_EQ_INT(e, 0);
    // A negative start clamps to the first card.
    posterutil::prefetchAhead(-3, 2, 10, 4, b, e);
    CHECK_EQ_INT(b, 0);
    CHECK_EQ_INT(e, 4);
    // Missing list, window or look-ahead: empty range.
    posterutil::prefetchAhead(0, 0, 20, 4, b, e);
    CHECK_EQ_INT(b, 0);
    CHECK_EQ_INT(e, 0);
    posterutil::prefetchAhead(0, 8, 0, 4, b, e);
    CHECK_EQ_INT(b, 0);
    CHECK_EQ_INT(e, 0);
    posterutil::prefetchAhead(0, 8, 20, 0, b, e);
    CHECK_EQ_INT(b, 0);
    CHECK_EQ_INT(e, 0);
    CHECK_EQ_INT(posterutil::kRailPrefetch, 4);
    CHECK_EQ_INT(posterutil::kGridPrefetchRows, 2);
}

static void testResize() {
    std::printf("[test] resize\n");
    // RGBA: red, green, blue(128 a), dark
    const std::vector<uint8_t> src = {255, 0, 0, 255,   0, 255, 0, 255,   0, 0, 255, 128,   10, 20, 30, 40};
    const std::vector<uint8_t> one = posterutil::resizeRgba(src, 2, 2, 1, 1);
    CHECK_EQ_INT(one.size(), 4);
    if (one.size() == 4) {
        // Averages with rounding: r = (255+10+2)/4 = 66, g = (255+20+2)/4 = 69,
        // b = (255+30+2)/4 = 71, a = (255+255+128+40+2)/4 = 170.
        CHECK_EQ_INT(one[0], 66);
        CHECK_EQ_INT(one[1], 69);
        CHECK_EQ_INT(one[2], 71);
        CHECK_EQ_INT(one[3], 170);
    }

    // Upscale 1x1 -> 2x2 copies the pixel everywhere.
    const std::vector<uint8_t> px = {1, 2, 3, 4};
    const std::vector<uint8_t> up = posterutil::resizeRgba(px, 1, 1, 2, 2);
    CHECK_EQ_INT(up.size(), 16);
    if (up.size() == 16) {
        for (int i = 0; i < 4; ++i) {
            CHECK(up[i * 4 + 0] == 1 && up[i * 4 + 1] == 2 && up[i * 4 + 2] == 3 && up[i * 4 + 3] == 4);
        }
    }

    // Same size keeps the pixels.
    CHECK(posterutil::resizeRgba(src, 2, 2, 2, 2) == src);

    // Invalid arguments give an empty buffer.
    CHECK(posterutil::resizeRgba(src, 2, 2, 0, 2).empty());
    CHECK(posterutil::resizeRgba(src, 2, 2, 2, -1).empty());
    CHECK(posterutil::resizeRgba(src, 0, 2, 2, 2).empty());
    CHECK(posterutil::resizeRgba(std::vector<uint8_t>(3, 0), 2, 2, 1, 1).empty());

    // Wide downscale: 4x1 -> 2x1 averages pairs.
    const std::vector<uint8_t> row = {0, 10, 20, 30,   40, 50, 60, 70,   80, 90, 100, 110,   120, 130, 140, 150};
    const std::vector<uint8_t> half = posterutil::resizeRgba(row, 4, 1, 2, 1);
    CHECK_EQ_INT(half.size(), 8);
    if (half.size() == 8) {
        CHECK_EQ_INT(half[0], 20);
        CHECK_EQ_INT(half[1], 30);
        CHECK_EQ_INT(half[4], 100);
        CHECK_EQ_INT(half[5], 110);
        CHECK_EQ_INT(half[7], 130);
    }
}

int main() {
    testUrlsAndHash();
    testCacheBlob();
    testPrefetchAhead();
    testResize();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
