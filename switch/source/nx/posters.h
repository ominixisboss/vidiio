// Async poster (thumbnail) cache for the Switch UI: downloads, decodes, scales and
// caches film/series posters from the catalogue on a worker thread.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct SDL_Renderer;
struct SDL_Texture;

namespace posterutil {

// FNV-1a 64-bit hash of a string.
inline uint64_t fnv1a64(const std::string& text) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : text) {
        h ^= static_cast<uint64_t>(c);
        h *= 0x100000001b3ULL;
    }
    return h;
}

// Lowercase 16-digit hex form of a 64-bit value.
inline std::string hexHash(uint64_t value) {
    static const char* hex = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<size_t>(i)] = hex[value & 0xF];
        value >>= 4;
    }
    return out;
}

// True for http:// and https:// URLs (the scheme is matched case-insensitively).
inline bool isHttpUrl(const std::string& url) {
    auto starts = [&url](const char* prefix) {
        size_t i = 0;
        for (; prefix[i] != '\0'; ++i) {
            if (i >= url.size()) return false;
            char a = url[i];
            char b = prefix[i];
            if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
            if (a != b) return false;
        }
        // A scheme alone ("https://") is not a usable URL.
        return url.size() > i;
    };
    return starts("http://") || starts("https://");
}

// Folder inside the app's data folder (sdmc:/switch/vidiio/) for the on-card poster copies.
constexpr const char* kCacheDir = "sdmc:/switch/vidiio/posters";

// File name for the on-card copy of a decoded poster, and its full SD path.
inline std::string cacheFileName(const std::string& url) {
    return "vidiio_poster_" + hexHash(fnv1a64(url)) + ".bin";
}
inline std::string cachePath(const std::string& url) {
    return std::string(kCacheDir) + "/" + cacheFileName(url);
}

// Key for one sized SDL texture in the in-memory LRU.
inline std::string textureKey(const std::string& url, int w, int h, bool cover = false) {
    return url + "|" + std::to_string(w) + "x" + std::to_string(h) + (cover ? "|cover" : "");
}

// How many posters to prefetch past the visible cards: a few cards ahead on a Home
// rail, and two rows ahead in a poster grid (Browse, Anime, Search, My List).
constexpr int kRailPrefetch = 4;
constexpr int kGridPrefetchRows = 2;

// Item indices [begin, end) to prefetch after a visible range: up to `ahead` items that
// come right after the `shown` items starting at `first`, clamped to `count` items.
// begin == end when the visible range already reaches the end of the list.
inline void prefetchAhead(int first, int shown, int count, int ahead, int& begin, int& end) {
    begin = 0;
    end = 0;
    if (count <= 0 || shown <= 0 || ahead <= 0) return;
    int start = first + shown;
    if (start < 0) start = 0;
    if (start >= count) return;
    int stop = start + ahead;
    if (stop > count) stop = count;
    if (stop <= start) return;
    begin = start;
    end = stop;
}

// On-card cache blob: "VP01" + little-endian u32 width + u32 height + RGBA bytes.
// Posters are shrunk to at most 400x600 before they are stored.
constexpr uint32_t kMaxCacheWidth = 400;
constexpr uint32_t kMaxCacheHeight = 600;

inline void putU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

inline uint32_t getU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline std::vector<uint8_t> encodeCache(int w, int h, const uint8_t* rgba) {
    std::vector<uint8_t> out;
    if (w <= 0 || h <= 0 || !rgba) return out;
    if (static_cast<uint32_t>(w) > kMaxCacheWidth || static_cast<uint32_t>(h) > kMaxCacheHeight) {
        return out;
    }
    const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    out.reserve(12 + bytes);
    out.push_back('V');
    out.push_back('P');
    out.push_back('0');
    out.push_back('1');
    putU32(out, static_cast<uint32_t>(w));
    putU32(out, static_cast<uint32_t>(h));
    out.insert(out.end(), rgba, rgba + bytes);
    return out;
}

inline bool decodeCache(const std::vector<uint8_t>& blob, int& w, int& h, std::vector<uint8_t>& rgba) {
    if (blob.size() < 12) return false;
    if (blob[0] != 'V' || blob[1] != 'P' || blob[2] != '0' || blob[3] != '1') return false;
    const uint32_t ww = getU32(blob.data() + 4);
    const uint32_t hh = getU32(blob.data() + 8);
    if (ww == 0 || hh == 0 || ww > kMaxCacheWidth || hh > kMaxCacheHeight) return false;
    const size_t bytes = static_cast<size_t>(ww) * static_cast<size_t>(hh) * 4u;
    if (blob.size() != 12 + bytes) return false;
    w = static_cast<int>(ww);
    h = static_cast<int>(hh);
    rgba.assign(blob.begin() + 12, blob.end());
    return true;
}

// Area-average resize of an RGBA buffer to dw x dh (also works when upscaling).
inline std::vector<uint8_t> resizeRgba(const std::vector<uint8_t>& src, int sw, int sh, int dw, int dh) {
    std::vector<uint8_t> out;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return out;
    if (src.size() != static_cast<size_t>(sw) * static_cast<size_t>(sh) * 4u) return out;
    out.assign(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4u, 0);

    for (int dy = 0; dy < dh; ++dy) {
        int y0 = static_cast<int>((static_cast<long long>(dy) * sh) / dh);
        int y1 = static_cast<int>((static_cast<long long>(dy + 1) * sh) / dh);
        if (y1 <= y0) y1 = y0 + 1;
        if (y0 >= sh) y0 = sh - 1;
        if (y1 > sh) y1 = sh;

        for (int dx = 0; dx < dw; ++dx) {
            int x0 = static_cast<int>((static_cast<long long>(dx) * sw) / dw);
            int x1 = static_cast<int>((static_cast<long long>(dx + 1) * sw) / dw);
            if (x1 <= x0) x1 = x0 + 1;
            if (x0 >= sw) x0 = sw - 1;
            if (x1 > sw) x1 = sw;

            uint64_t r = 0, g = 0, b = 0, a = 0;
            uint32_t count = 0;
            for (int sy = y0; sy < y1; ++sy) {
                const uint8_t* px =
                    &src[(static_cast<size_t>(sy) * static_cast<size_t>(sw) + static_cast<size_t>(x0)) * 4u];
                for (int sx = x0; sx < x1; ++sx) {
                    r += px[0];
                    g += px[1];
                    b += px[2];
                    a += px[3];
                    px += 4;
                    ++count;
                }
            }
            if (count == 0) continue;
            uint8_t* dst =
                &out[(static_cast<size_t>(dy) * static_cast<size_t>(dw) + static_cast<size_t>(dx)) * 4u];
            dst[0] = static_cast<uint8_t>((r + count / 2) / count);
            dst[1] = static_cast<uint8_t>((g + count / 2) / count);
            dst[2] = static_cast<uint8_t>((b + count / 2) / count);
            dst[3] = static_cast<uint8_t>((a + count / 2) / count);
        }
    }
    return out;
}

}  // namespace posterutil

// Decode an image from memory (JPEG or PNG, the same decoders the poster cache uses),
// scale it to w x h and make a static SDL texture with alpha blending. cornerRadius > 0
// rounds the corners with an alpha mask (pixels outside the rounded rect become
// transparent), so the image sits cleanly on any background. The caller owns the texture
// (SDL_DestroyTexture). Returns nullptr when the image cannot be decoded or the texture
// cannot be created.
SDL_Texture* makeImageTexture(SDL_Renderer* renderer, const unsigned char* data, size_t size, int w, int h,
                              int cornerRadius = 0);

// Non-blocking poster cache. One worker thread downloads and decodes images; the UI
// thread asks texture() for a ready w x h texture and never waits on the network.
// All methods must be called from the UI (main) thread.
class PosterCache {
public:
    PosterCache();
    ~PosterCache();

    PosterCache(const PosterCache&) = delete;
    PosterCache& operator=(const PosterCache&) = delete;

    // Attach the UI renderer and start the worker. Safe to call once.
    void init(SDL_Renderer* renderer);
    // Join the worker and destroy every cached SDL texture. Safe to call more than once.
    void shutdown();

    // Prefetch url in the background. Ignores empty, non-http and already-handled URLs.
    void request(const std::string& url);

    // Returns a ready w x h texture for url, or nullptr while the image loads.
    // With cover = true the image fills w x h and the middle is cropped (no stretching).
    // Queues the download itself when nobody called request() yet. The texture stays
    // owned by the cache: do not destroy it; it is reused every frame and released when
    // the least recently used one is evicted or on shutdown(). Many textures are kept
    // (see kMaxTextures in posters.cpp), so scrolling back reuses them.
    SDL_Texture* texture(const std::string& url, int w, int h, bool cover = false);

    // Draw url at x, y, w, h. A texture fades in over about 0.22 s the first time it is
    // shown, so a poster appears smoothly instead of popping in. When the same poster and
    // size is shown again later (still cached, or reloaded after eviction) it draws at
    // once without a second fade. Returns the texture, or nullptr while the image is still
    // loading (the caller can draw a placeholder).
    SDL_Texture* draw(const std::string& url, int x, int y, int w, int h, bool cover = false);

    // Call once per frame; drops the least recently used textures over the cap.
    void poll();

private:
    struct Impl;
    Impl* impl_;
};
