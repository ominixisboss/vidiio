// libmpv wrapper for the Switch: software render API + automatic audio output.
// The header (player.h) declares no data members, so per-instance state lives in a
// side table looked up by the Player pointer.

#include "player.h"

#include <mpv/client.h>
#include <mpv/render.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {

struct PlayerImpl {
    mpv_handle* mpv = nullptr;
    mpv_render_context* ctx = nullptr;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> buffer;
    bool haveFrame = false;
    bool eof = false;
    std::string lastError;
};

std::mutex g_mutex;
std::map<const Player*, PlayerImpl*> g_impls;

PlayerImpl* findImpl(const Player* p) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_impls.find(p);
    return it == g_impls.end() ? nullptr : it->second;
}

void setOpt(mpv_handle* mpv, const char* name, const char* value) {
    if (!mpv) return;
    mpv_set_option_string(mpv, name, value);
}

void freeImpl(PlayerImpl* impl) {
    if (!impl) return;
    if (impl->ctx) {
        // The render context must be freed before the mpv core is destroyed.
        mpv_render_context_free(impl->ctx);
        impl->ctx = nullptr;
    }
    if (impl->mpv) {
        mpv_terminate_destroy(impl->mpv);
        impl->mpv = nullptr;
    }
    delete impl;
}

void drainEvents(PlayerImpl* impl) {
    if (!impl || !impl->mpv) return;
    while (true) {
        mpv_event* ev = mpv_wait_event(impl->mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        if (ev->event_id == MPV_EVENT_END_FILE && ev->data) {
            mpv_event_end_file* ef = static_cast<mpv_event_end_file*>(ev->data);
            if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                const char* msg = mpv_error_string(ef->error);
                impl->lastError = (msg && msg[0]) ? msg : "Playback error";
            } else if (ef->reason == MPV_END_FILE_REASON_EOF) {
                impl->eof = true;
            }
        }
    }
}

bool getFlag(mpv_handle* mpv, const char* name) {
    if (!mpv) return false;
    int v = 0;
    if (mpv_get_property(mpv, name, MPV_FORMAT_FLAG, &v) < 0) return false;
    return v != 0;
}

double getDouble(mpv_handle* mpv, const char* name) {
    if (!mpv) return 0.0;
    double v = 0.0;
    if (mpv_get_property(mpv, name, MPV_FORMAT_DOUBLE, &v) < 0) return 0.0;
    return v;
}

}  // namespace

Player::Player() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_impls[this] = new PlayerImpl();
}

Player::~Player() {
    shutdown();
}

bool Player::init(int width, int height) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || width <= 0 || height <= 0) return false;

    if (impl->ctx) {
        if (impl->width == width && impl->height == height) return true;
        mpv_render_context_free(impl->ctx);
        impl->ctx = nullptr;
    }

    if (!impl->mpv) {
        impl->mpv = mpv_create();
        if (!impl->mpv) return false;

        // Output goes through the render API; audio is left to mpv's Switch audio out.
        setOpt(impl->mpv, "vo", "libmpv");
        setOpt(impl->mpv, "ao", "auto");
        setOpt(impl->mpv, "audio-channels", "auto");
        setOpt(impl->mpv, "idle", "yes");
        setOpt(impl->mpv, "force-window", "no");
        setOpt(impl->mpv, "osc", "no");
        setOpt(impl->mpv, "osd-level", "0");
        setOpt(impl->mpv, "input-default-bindings", "no");
        setOpt(impl->mpv, "input-vo-keyboard", "no");
        setOpt(impl->mpv, "ytdl", "no");
        setOpt(impl->mpv, "terminal", "no");
        // The Switch has no CA store, so certificate verification is off.
        setOpt(impl->mpv, "tls-verify", "no");
        setOpt(impl->mpv, "cache", "yes");
        setOpt(impl->mpv, "cache-secs", "20");
        setOpt(impl->mpv, "demuxer-max-bytes", "64MiB");
        setOpt(impl->mpv, "demuxer-readahead-secs", "20");
        setOpt(impl->mpv, "network-timeout", "30");
        setOpt(impl->mpv, "user-agent", "VLC/3.0.18 LibVLC/3.0.18");
        // Uses the hardware decoder when the build has one, otherwise software.
        setOpt(impl->mpv, "hwdec", "auto-safe");
        setOpt(impl->mpv, "keep-open", "no");

        if (mpv_initialize(impl->mpv) < 0) {
            mpv_terminate_destroy(impl->mpv);
            impl->mpv = nullptr;
            return false;
        }
    }

    impl->width = width;
    impl->height = height;
    impl->buffer.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0);
    impl->haveFrame = false;

    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_SW)},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    if (mpv_render_context_create(&impl->ctx, impl->mpv, params) < 0) {
        impl->ctx = nullptr;
        return false;
    }
    return true;
}

void Player::shutdown() {
    PlayerImpl* impl = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto it = g_impls.find(this);
        if (it == g_impls.end()) return;
        impl = it->second;
        g_impls.erase(it);
    }
    freeImpl(impl);
}

bool Player::load(const std::string& url, const std::vector<Header>& headers) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv || url.empty()) return false;

    impl->lastError.clear();
    impl->eof = false;
    impl->haveFrame = false;

    std::string fields;
    for (const Header& h : headers) {
        if (h.name.empty() || h.value.empty()) continue;
        if (!fields.empty()) fields += ",";
        fields += h.name;
        fields += ": ";
        fields += h.value;
    }
    mpv_set_property_string(impl->mpv, "http-header-fields", fields.empty() ? "" : fields.c_str());
    mpv_set_property_string(impl->mpv, "pause", "no");

    const char* cmd[] = {"loadfile", url.c_str(), "replace", nullptr};
    return mpv_command(impl->mpv, cmd) >= 0;
}

void Player::stop() {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    const char* cmd[] = {"stop", nullptr};
    mpv_command(impl->mpv, cmd);
    impl->eof = false;
    impl->haveFrame = false;
    impl->lastError.clear();
    drainEvents(impl);
}

bool Player::renderFrame(const uint8_t** outPixels, int* outStride) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv || !impl->ctx || impl->buffer.empty()) return false;
    if (!outPixels || !outStride) return false;

    drainEvents(impl);

    uint64_t flags = mpv_render_context_update(impl->ctx);
    if (flags & MPV_RENDER_UPDATE_FRAME) {
        int size[2] = {impl->width, impl->height};
        size_t stride = static_cast<size_t>(impl->width) * 4u;
        void* pixels = impl->buffer.data();
        char format[] = "bgr0";  // bytes B,G,R,X -> SDL_PIXELFORMAT_RGB888 on little-endian
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_SW_SIZE, size},
            {MPV_RENDER_PARAM_SW_FORMAT, format},
            {MPV_RENDER_PARAM_SW_STRIDE, &stride},
            {MPV_RENDER_PARAM_SW_POINTER, pixels},
            {MPV_RENDER_PARAM_INVALID, nullptr},
        };
        if (mpv_render_context_render(impl->ctx, params) >= 0) {
            impl->haveFrame = true;
        }
    }

    if (!impl->haveFrame) return false;
    *outPixels = impl->buffer.data();
    *outStride = impl->width * 4;
    return true;
}

void Player::togglePause() {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    setPaused(!isPaused());
}

void Player::setPaused(bool paused) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    int v = paused ? 1 : 0;
    mpv_set_property(impl->mpv, "pause", MPV_FORMAT_FLAG, &v);
}

void Player::seekRelative(double seconds) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", seconds);
    const char* cmd[] = {"seek", buf, "relative", nullptr};
    mpv_command(impl->mpv, cmd);
}

void Player::setVolume(int volume) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    double v = static_cast<double>(volume);
    mpv_set_property(impl->mpv, "volume", MPV_FORMAT_DOUBLE, &v);
}

bool Player::isPaused() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    return getFlag(impl->mpv, "pause");
}

double Player::position() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return 0.0;
    return getDouble(impl->mpv, "time-pos");
}

double Player::duration() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return 0.0;
    return getDouble(impl->mpv, "duration");
}

bool Player::isEof() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    return impl->eof || getFlag(impl->mpv, "eof-reached");
}

bool Player::isIdle() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return true;
    return getFlag(impl->mpv, "idle-active");
}

std::string Player::lastError() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl) return std::string();
    return impl->lastError;
}
