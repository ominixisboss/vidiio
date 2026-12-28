// Poster cache: a worker thread downloads JPEG/PNG posters with libcurl, decodes them
// with stb_image, shrinks them and keeps a decoded copy on the SD card. The UI thread
// turns decoded images into small SDL textures kept in an LRU.

#include "posters.h"

#include "core/curl_http.h"
#include "core/log.h"

#include <SDL2/SDL.h>
#include <sys/stat.h>
#include <webp/decode.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// JPEG and PNG come from stb_image (keep it small and quiet); WebP uses libwebp because
// the Cinemeta posters on Amazon often come back as WebP.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "core/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace {

// Decode a poster body: WebP, or JPEG/PNG through stb_image. Returns RGBA pixels.
bool decodePosterImage(const std::string& body, int& w, int& h, std::vector<uint8_t>& rgba) {
    if (body.size() >= 12 && body.compare(0, 4, "RIFF") == 0 && body.compare(8, 4, "WEBP") == 0) {
        const uint8_t* data = reinterpret_cast<const uint8_t*>(body.data());
        int iw = 0;
        int ih = 0;
        if (!WebPGetInfo(data, body.size(), &iw, &ih) || iw <= 0 || ih <= 0) return false;
        uint8_t* out = WebPDecodeRGBA(data, body.size(), &iw, &ih);
        if (!out) return false;
        const size_t bytes = static_cast<size_t>(iw) * static_cast<size_t>(ih) * 4u;
        rgba.assign(out, out + bytes);
        WebPFree(out);
        w = iw;
        h = ih;
        return true;
    }
    int sw = 0;
    int sh = 0;
    unsigned char* px = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(body.data()),
                                              static_cast<int>(body.size()), &sw, &sh, nullptr, 4);
    if (!px) return false;
    if (sw <= 0 || sh <= 0) {
        stbi_image_free(px);
        return false;
    }
    const size_t bytes = static_cast<size_t>(sw) * static_cast<size_t>(sh) * 4u;
    rgba.assign(px, px + bytes);
    stbi_image_free(px);
    w = sw;
    h = sh;
    return true;
}

constexpr size_t kMaxQueued = 64;    // pending downloads; the oldest is dropped over this
constexpr size_t kMaxReady = 32;     // decoded images waiting for the UI thread
constexpr size_t kMaxTextures = 160;  // SDL textures kept in the LRU (about 20 MB of cards)
constexpr size_t kMaxDownloadBytes = 3u * 1024u * 1024u;
constexpr int kWorkerCount = 2;      // parallel poster downloads (one slow host cannot stall the rest)
constexpr uint64_t kFadeMs = 220;    // fade-in time of a new poster texture
constexpr size_t kMaxCacheFileBytes = 1024u * 1024u;  // 12 + 400*600*4 = 960012

// The poster folder lives in the app's data folder (sdmc:/switch/vidiio/posters).
// Create it on demand.
void ensureCacheDir() {
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/vidiio", 0777);
    mkdir(posterutil::kCacheDir, 0777);
}

bool readCacheFile(const std::string& path, int& w, int& h, std::vector<uint8_t>& rgba) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<uint8_t> blob;
    uint8_t buf[8192];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) {
        blob.insert(blob.end(), buf, buf + n);
        if (blob.size() > kMaxCacheFileBytes) break;  // corrupt or foreign file
    }
    std::fclose(f);
    if (blob.size() > kMaxCacheFileBytes) return false;
    return posterutil::decodeCache(blob, w, h, rgba);
}

// Copy the centre of an RGBA image so it has the dw:dh aspect ratio (no stretching).
std::vector<uint8_t> cropCover(const std::vector<uint8_t>& src, int sw, int sh, int dw, int dh, int& outW,
                               int& outH) {
    outW = sw;
    outH = sh;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return {};
    int cw = sw;
    int ch = sh;
    if (static_cast<long long>(sw) * dh > static_cast<long long>(sh) * dw) {
        cw = static_cast<int>((static_cast<long long>(sh) * dw) / dh);
        if (cw < 1) cw = 1;
        if (cw > sw) cw = sw;
    } else {
        ch = static_cast<int>((static_cast<long long>(sw) * dh) / dw);
        if (ch < 1) ch = 1;
        if (ch > sh) ch = sh;
    }
    const int x0 = (sw - cw) / 2;
    const int y0 = (sh - ch) / 2;
    std::vector<uint8_t> out(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u);
    for (int y = 0; y < ch; ++y) {
        const size_t srcOff = (static_cast<size_t>(y0 + y) * static_cast<size_t>(sw) + static_cast<size_t>(x0)) * 4u;
        const size_t dstOff = static_cast<size_t>(y) * static_cast<size_t>(cw) * 4u;
        std::memcpy(&out[dstOff], &src[srcOff], static_cast<size_t>(cw) * 4u);
    }
    outW = cw;
    outH = ch;
    return out;
}

void writeCacheFile(const std::string& path, int w, int h, const std::vector<uint8_t>& rgba) {
    const std::vector<uint8_t> blob = posterutil::encodeCache(w, h, rgba.data());
    if (blob.empty()) return;
    ensureCacheDir();
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;  // SD card missing or read-only: the in-memory copy still works
    std::fwrite(blob.data(), 1, blob.size(), f);
    std::fclose(f);
}

}  // namespace

SDL_Texture* makeImageTexture(SDL_Renderer* renderer, const unsigned char* data, size_t size, int w, int h,
                              int cornerRadius) {
    if (!renderer || !data || size == 0 || w <= 0 || h <= 0) return nullptr;
    int sw = 0;
    int sh = 0;
    std::vector<uint8_t> rgba;
    const std::string body(reinterpret_cast<const char*>(data), size);
    if (!decodePosterImage(body, sw, sh, rgba)) return nullptr;
    std::vector<uint8_t> scaled = posterutil::resizeRgba(rgba, sw, sh, w, h);
    if (scaled.empty()) return nullptr;
    if (cornerRadius > 0) {
        // Rounded corners: 4x4 sub-samples per pixel give a soft alpha edge.
        const int r = std::min(std::min(cornerRadius, w / 2), h / 2);
        const float rf = static_cast<float>(r);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int inside = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        const float px = static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) * 0.25f;
                        const float py = static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) * 0.25f;
                        float dx = 0.0f;
                        float dy = 0.0f;
                        if (px < rf) dx = rf - px;
                        else if (px > static_cast<float>(w) - rf) dx = px - (static_cast<float>(w) - rf);
                        if (py < rf) dy = rf - py;
                        else if (py > static_cast<float>(h) - rf) dy = py - (static_cast<float>(h) - rf);
                        if (dx * dx + dy * dy <= rf * rf) ++inside;
                    }
                }
                uint8_t* p = &scaled[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u];
                p[3] = static_cast<uint8_t>((p[3] * inside + 8) / 16);
            }
        }
    }
    SDL_Texture* tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!tex) return nullptr;
    SDL_UpdateTexture(tex, nullptr, scaled.data(), w * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    return tex;
}

struct PosterCache::Impl {
    struct Image {
        int w = 0;
        int h = 0;
        std::vector<uint8_t> rgba;
        uint64_t stamp = 0;
    };
    struct Tex {
        SDL_Texture* tex = nullptr;
        uint64_t used = 0;
        uint64_t bornMs = 0;  // when the first fade-in started (0 = draw at once)
    };

    SDL_Renderer* renderer = nullptr;
    CurlHttpClient http;

    // Shared between the workers and the UI thread.
    std::vector<std::thread> workers;
    std::mutex m;
    std::condition_variable cv;
    bool stopping = false;
    std::deque<std::string> queue;  // URLs waiting for the worker
    std::set<std::string> queued;   // URLs in queue or being processed
    std::set<std::string> done;     // URLs decoded at least once (reload from cache)
    std::set<std::string> failed;   // URLs that failed for good this run
    std::map<std::string, Image> ready;
    uint64_t stamp = 0;

    // UI thread only (guarded by m where the worker does not touch it).
    std::map<std::string, Tex> textures;
    uint64_t tick = 0;
    std::set<std::string> textureFailed;
    std::set<std::string> faded;  // texture keys that already played their fade-in
    bool loggedStart = false;

    void enqueue(const std::string& url, bool allowReload);
    void workerLoop();
    void process(const std::string& url);
    void publish(const std::string& url, Image&& img);
    void fail(const std::string& url, const std::string& why);
    void evictTextures();
    void destroyTextures();
};

void PosterCache::Impl::enqueue(const std::string& url, bool allowReload) {
    if (url.empty() || !posterutil::isHttpUrl(url)) return;
    if (workers.empty()) return;

    std::lock_guard<std::mutex> lk(m);
    if (stopping) return;
    if (queued.count(url) || failed.count(url) || ready.count(url)) return;
    if (!allowReload && done.count(url)) return;

    while (queue.size() >= kMaxQueued) {
        queued.erase(queue.front());
        queue.pop_front();
    }
    queue.push_back(url);
    queued.insert(url);
    cv.notify_one();
}

void PosterCache::Impl::workerLoop() {
    for (;;) {
        std::string url;
        {
            std::unique_lock<std::mutex> lk(m);
            cv.wait(lk, [this]() { return stopping || !queue.empty(); });
            if (stopping) break;
            url = queue.front();
            queue.pop_front();
        }
        process(url);
        {
            std::lock_guard<std::mutex> lk(m);
            queued.erase(url);
        }
    }
}

void PosterCache::Impl::process(const std::string& url) {
    const std::string path = posterutil::cachePath(url);
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;
    if (readCacheFile(path, w, h, rgba)) {
        Image cached;
        cached.w = w;
        cached.h = h;
        cached.rgba = std::move(rgba);
        publish(url, std::move(cached));
        return;
    }

    const HttpResponse r = http.get(url, {}, 10000, kMaxDownloadBytes);
    if (r.code < 200 || r.code >= 300 || r.body.empty()) {
        fail(url, "download failed: " + describeHttp(r) + " " + url);
        return;
    }

    int sw = 0;
    int sh = 0;
    std::vector<uint8_t> pixels;
    if (!decodePosterImage(r.body, sw, sh, pixels)) {
        fail(url, "decode failed: broken or unsupported image " + url);
        return;
    }

    // Shrink large posters so memory use and the SD cache stay bounded.
    const int maxW = static_cast<int>(posterutil::kMaxCacheWidth);
    const int maxH = static_cast<int>(posterutil::kMaxCacheHeight);
    if (sw > maxW || sh > maxH) {
        int nw = sw;
        int nh = sh;
        if (static_cast<long long>(sw) * maxH > static_cast<long long>(sh) * maxW) {
            nw = maxW;
            nh = std::max(1, sh * maxW / sw);
        } else {
            nh = maxH;
            nw = std::max(1, sw * maxH / sh);
        }
        if (nw > maxW) nw = maxW;
        if (nh > maxH) nh = maxH;
        pixels = posterutil::resizeRgba(pixels, sw, sh, nw, nh);
        if (pixels.empty()) {
            fail(url, "resize failed " + url);
            return;
        }
        sw = nw;
        sh = nh;
    }

    writeCacheFile(path, sw, sh, pixels);
    applog::info("poster", "ready " + std::to_string(sw) + "x" + std::to_string(sh) + " " +
                               applog::urlHost(url));
    Image img;
    img.w = sw;
    img.h = sh;
    img.rgba = std::move(pixels);
    publish(url, std::move(img));
}

void PosterCache::Impl::publish(const std::string& url, Image&& img) {
    std::lock_guard<std::mutex> lk(m);
    img.stamp = ++stamp;
    done.insert(url);
    ready[url] = std::move(img);
    // Drop the oldest decoded images when too many are waiting for the UI thread.
    while (ready.size() > kMaxReady) {
        auto oldest = ready.begin();
        for (auto it = ready.begin(); it != ready.end(); ++it) {
            if (it->second.stamp < oldest->second.stamp) oldest = it;
        }
        ready.erase(oldest);
    }
}

void PosterCache::Impl::fail(const std::string& url, const std::string& why) {
    {
        std::lock_guard<std::mutex> lk(m);
        failed.insert(url);
    }
    applog::warn("poster", why);
}

void PosterCache::Impl::evictTextures() {
    std::vector<SDL_Texture*> garbage;
    {
        std::lock_guard<std::mutex> lk(m);
        while (textures.size() > kMaxTextures) {
            auto oldest = textures.begin();
            for (auto it = textures.begin(); it != textures.end(); ++it) {
                if (it->second.used < oldest->second.used) oldest = it;
            }
            if (oldest->second.tex) garbage.push_back(oldest->second.tex);
            textures.erase(oldest);
        }
    }
    for (SDL_Texture* t : garbage) SDL_DestroyTexture(t);
}

void PosterCache::Impl::destroyTextures() {
    std::vector<SDL_Texture*> garbage;
    {
        std::lock_guard<std::mutex> lk(m);
        for (auto& kv : textures) {
            if (kv.second.tex) garbage.push_back(kv.second.tex);
        }
        textures.clear();
    }
    for (SDL_Texture* t : garbage) SDL_DestroyTexture(t);
}

PosterCache::PosterCache() : impl_(new Impl()) {}

PosterCache::~PosterCache() {
    shutdown();
    delete impl_;
    impl_ = nullptr;
}

void PosterCache::init(SDL_Renderer* renderer) {
    if (!impl_ || !renderer) return;
    impl_->renderer = renderer;
    if (impl_->workers.empty()) {
        {
            std::lock_guard<std::mutex> lk(impl_->m);
            impl_->stopping = false;
        }
        for (int i = 0; i < kWorkerCount; ++i) {
            impl_->workers.emplace_back(&Impl::workerLoop, impl_);
        }
        if (!impl_->loggedStart) {
            impl_->loggedStart = true;
            applog::info("poster", "cache started (" + std::to_string(kWorkerCount) + " workers)");
        }
    }
}

void PosterCache::shutdown() {
    if (!impl_) return;
    Impl* im = impl_;
    {
        std::lock_guard<std::mutex> lk(im->m);
        im->stopping = true;
    }
    im->cv.notify_all();
    for (auto& t : im->workers) {
        if (t.joinable()) t.join();
    }
    im->workers.clear();

    im->destroyTextures();
    std::lock_guard<std::mutex> lk(im->m);
    im->queue.clear();
    im->queued.clear();
    im->ready.clear();
    im->done.clear();
    im->failed.clear();
    im->textureFailed.clear();
    im->faded.clear();
    im->renderer = nullptr;
}

void PosterCache::request(const std::string& url) {
    if (!impl_) return;
    impl_->enqueue(url, false);
}

SDL_Texture* PosterCache::texture(const std::string& url, int w, int h, bool cover) {
    if (!impl_ || !impl_->renderer || url.empty() || w <= 0 || h <= 0) return nullptr;
    if (!posterutil::isHttpUrl(url)) return nullptr;

    Impl* im = impl_;
    const std::string key = posterutil::textureKey(url, w, h, cover);

    int sw = 0;
    int sh = 0;
    std::vector<uint8_t> pixels;
    bool needReload = false;
    {
        std::lock_guard<std::mutex> lk(im->m);
        auto tit = im->textures.find(key);
        if (tit != im->textures.end()) {
            tit->second.used = ++im->tick;
            return tit->second.tex;
        }
        auto rit = im->ready.find(url);
        if (rit != im->ready.end()) {
            sw = rit->second.w;
            sh = rit->second.h;
            pixels = std::move(rit->second.rgba);
            im->ready.erase(rit);
        } else {
            // Decoded before but uploaded texture was evicted: reload from the SD cache.
            needReload = im->done.count(url) > 0;
        }
    }
    if (pixels.empty()) {
        im->enqueue(url, needReload);
        return nullptr;
    }

    if (cover) {
        int cw = 0;
        int ch = 0;
        std::vector<uint8_t> cropped = cropCover(pixels, sw, sh, w, h, cw, ch);
        if (!cropped.empty()) {
            pixels = std::move(cropped);
            sw = cw;
            sh = ch;
        }
    }
    const std::vector<uint8_t> scaled = posterutil::resizeRgba(pixels, sw, sh, w, h);
    if (scaled.empty()) return nullptr;

    SDL_Texture* tex =
        SDL_CreateTexture(im->renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (!tex) {
        bool first = false;
        {
            std::lock_guard<std::mutex> lk(im->m);
            first = im->textureFailed.insert(url).second;
        }
        if (first) applog::warn("poster", std::string("texture create failed: ") + SDL_GetError());
        return nullptr;
    }
    SDL_UpdateTexture(tex, nullptr, scaled.data(), w * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

    {
        std::lock_guard<std::mutex> lk(im->m);
        auto tit = im->textures.find(key);
        if (tit != im->textures.end()) {
            // Same URL and size was already uploaded on another path.
            SDL_DestroyTexture(tex);
            tit->second.used = ++im->tick;
            return tit->second.tex;
        }
        Impl::Tex entry;
        entry.tex = tex;
        entry.used = ++im->tick;
        // Fade only the first time this poster at this size is shown. A texture made
        // again after eviction keeps bornMs = 0, so scrolling back does not flash it.
        if (im->faded.insert(key).second) entry.bornMs = SDL_GetTicks();
        im->textures[key] = entry;
    }
    im->evictTextures();
    return tex;
}

SDL_Texture* PosterCache::draw(const std::string& url, int x, int y, int w, int h, bool cover) {
    SDL_Texture* tex = texture(url, w, h, cover);
    if (!tex || !impl_) return tex;
    // Fade a texture in only on its first show: alpha grows from 0 to 255 over kFadeMs.
    // Later draws (and textures remade after eviction) have bornMs = 0 and draw at once.
    const std::string key = posterutil::textureKey(url, w, h, cover);
    uint64_t born = 0;
    {
        std::lock_guard<std::mutex> lk(impl_->m);
        auto it = impl_->textures.find(key);
        if (it != impl_->textures.end()) born = it->second.bornMs;
    }
    Uint8 alpha = 255;
    if (born > 0) {
        const uint64_t now = SDL_GetTicks();
        const uint64_t age = now > born ? now - born : 0;
        if (age < kFadeMs) alpha = static_cast<Uint8>(age * 255 / kFadeMs);
    }
    if (alpha < 255) SDL_SetTextureAlphaMod(tex, alpha);
    SDL_Rect dst{x, y, w, h};
    SDL_RenderCopy(impl_->renderer, tex, nullptr, &dst);
    if (alpha < 255) SDL_SetTextureAlphaMod(tex, 255);
    return tex;
}

void PosterCache::poll() {
    if (!impl_) return;
    impl_->evictTextures();
}
