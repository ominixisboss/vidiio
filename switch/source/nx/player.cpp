// libmpv wrapper for the Switch: software render API + automatic audio output.
// The header (player.h) declares no data members, so per-instance state lives in a
// side table looked up by the Player pointer.

#include "player.h"

#include "core/log.h"

#include <mpv/client.h>
#include <mpv/render.h>

#include <cstdint>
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
    // Diagnostics
    bool logFileInfo = false;
    bool loggedFirstFrame = false;
    bool loggedEofStats = false;
    bool loggedRenderError = false;
    int lastVolume = -1;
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
    if (impl->ctx || impl->mpv) applog::info("player", "shutting down mpv");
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

std::string getString(mpv_handle* mpv, const char* name) {
    if (!mpv) return std::string();
    char* value = mpv_get_property_string(mpv, name);
    if (!value) return std::string();
    std::string out = value;
    mpv_free(value);
    return out;
}

long long getInt64(mpv_handle* mpv, const char* name) {
    if (!mpv) return -1;
    int64_t v = -1;
    if (mpv_get_property(mpv, name, MPV_FORMAT_INT64, &v) < 0) return -1;
    return static_cast<long long>(v);
}

void logStreamInfo(PlayerImpl* impl) {
    if (!impl || !impl->mpv) return;
    impl->logFileInfo = false;
    applog::info("player", "video: " + getString(impl->mpv, "video-codec") + " " +
                               getString(impl->mpv, "dwidth") + "x" +
                               getString(impl->mpv, "dheight") + " | audio: " +
                               getString(impl->mpv, "audio-codec") + " | ao: " +
                               getString(impl->mpv, "current-ao") + " | hwdec: " +
                               getString(impl->mpv, "hwdec-current"));
}

void drainEvents(PlayerImpl* impl) {
    if (!impl || !impl->mpv) return;
    while (true) {
        mpv_event* ev = mpv_wait_event(impl->mpv, 0);
        if (!ev || ev->event_id == MPV_EVENT_NONE) break;
        if (ev->event_id == MPV_EVENT_LOG_MESSAGE && ev->data) {
            const mpv_event_log_message* msg = static_cast<mpv_event_log_message*>(ev->data);
            std::string text = msg->text ? msg->text : "";
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
            if (text.empty()) continue;
            const char* prefix = (msg->prefix && msg->prefix[0]) ? msg->prefix : "mpv";
            const std::string tag = std::string("mpv/") + prefix;
            if (msg->log_level <= MPV_LOG_LEVEL_ERROR) {
                applog::error(tag.c_str(), text);
            } else if (msg->log_level == MPV_LOG_LEVEL_WARN) {
                applog::warn(tag.c_str(), text);
            } else {
                applog::info(tag.c_str(), text);
            }
        } else if (ev->event_id == MPV_EVENT_START_FILE) {
            applog::info("player", "opening stream");
        } else if (ev->event_id == MPV_EVENT_FILE_LOADED) {
            impl->logFileInfo = true;
            applog::info("player", "file loaded");
        } else if (ev->event_id == MPV_EVENT_END_FILE && ev->data) {
            mpv_event_end_file* ef = static_cast<mpv_event_end_file*>(ev->data);
            if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                const char* msg = mpv_error_string(ef->error);
                impl->lastError = (msg && msg[0]) ? msg : "Playback error";
                applog::error("player", "playback error: " + impl->lastError + " (code " +
                                           std::to_string(ef->error) + ")");
            } else if (ef->reason == MPV_END_FILE_REASON_EOF) {
                impl->eof = true;
                applog::info("player", "end of file");
            } else if (ef->reason != MPV_END_FILE_REASON_STOP &&
                       ef->reason != MPV_END_FILE_REASON_QUIT) {
                applog::warn("player", "unexpected end of file, reason " +
                                            std::to_string(static_cast<int>(ef->reason)));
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
        if (!impl->mpv) {
            applog::error("player", "mpv_create failed");
            return false;
        }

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

        // Capture mpv warnings and errors (audio out, decoder, network, TLS) in the log.
        mpv_request_log_messages(impl->mpv, "info");

        const int initRc = mpv_initialize(impl->mpv);
        if (initRc < 0) {
            applog::error("player", std::string("mpv_initialize failed: ") +
                                       mpv_error_string(initRc) + " (code " +
                                       std::to_string(initRc) + ")");
            mpv_terminate_destroy(impl->mpv);
            impl->mpv = nullptr;
            return false;
        }
        applog::info("player", "mpv initialized: vo=libmpv ao=auto hwdec=auto-safe cache=20s");
    }

    impl->width = width;
    impl->height = height;
    impl->buffer.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 0);
    impl->haveFrame = false;

    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_SW)},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    const int renderRc = mpv_render_context_create(&impl->ctx, impl->mpv, params);
    if (renderRc < 0) {
        applog::error("player", std::string("render context failed: ") +
                                   mpv_error_string(renderRc) + " (code " +
                                   std::to_string(renderRc) + ")");
        impl->ctx = nullptr;
        return false;
    }
    applog::info("player", "software render context ready: " + std::to_string(width) + "x" +
                               std::to_string(height));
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
    if (!impl || !impl->mpv || url.empty()) {
        applog::error("player", "load called before the player was ready");
        return false;
    }

    impl->lastError.clear();
    impl->eof = false;
    impl->haveFrame = false;
    impl->logFileInfo = false;
    impl->loggedFirstFrame = false;
    impl->loggedEofStats = false;
    impl->loggedRenderError = false;

    std::string fields;
    std::string headerNames;
    for (const Header& h : headers) {
        if (h.name.empty() || h.value.empty()) continue;
        if (!fields.empty()) {
            fields += ",";
            headerNames += ",";
        }
        fields += h.name;
        fields += ": ";
        fields += h.value;
        headerNames += h.name;
    }
    mpv_set_property_string(impl->mpv, "http-header-fields", fields.empty() ? "" : fields.c_str());
    mpv_set_property_string(impl->mpv, "pause", "no");

    applog::info("player", "load: " + url + " | headers: " +
                               (headerNames.empty() ? std::string("none") : headerNames));
    const char* cmd[] = {"loadfile", url.c_str(), "replace", nullptr};
    const int rc = mpv_command(impl->mpv, cmd);
    if (rc < 0) {
        applog::error("player", std::string("loadfile failed: ") + mpv_error_string(rc) +
                                   " (code " + std::to_string(rc) + ")");
        return false;
    }
    return true;
}

void Player::stop() {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    applog::info("player", "stop requested");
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
        const int rrc = mpv_render_context_render(impl->ctx, params);
        if (rrc >= 0) {
            impl->haveFrame = true;
            if (!impl->loggedFirstFrame) {
                impl->loggedFirstFrame = true;
                applog::info("player", "first video frame rendered");
            }
        } else if (!impl->loggedRenderError) {
            impl->loggedRenderError = true;
            applog::error("player", std::string("frame render failed: ") +
                                       mpv_error_string(rrc) + " (code " + std::to_string(rrc) + ")");
        }
    }

    if (impl->logFileInfo && impl->haveFrame) logStreamInfo(impl);
    if (impl->eof && !impl->loggedEofStats) {
        impl->loggedEofStats = true;
        if (impl->logFileInfo) logStreamInfo(impl);
        applog::info("player", "stats: dropped frames " +
                                   std::to_string(getInt64(impl->mpv, "frame-drop-count")) +
                                   ", decoder drops " +
                                   std::to_string(getInt64(impl->mpv, "decoder-frame-drop-count")));
    }

    if (!impl->haveFrame) return false;
    *outPixels = impl->buffer.data();
    *outStride = impl->width * 4;
    return true;
}

void Player::togglePause() {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    const bool paused = !isPaused();
    setPaused(paused);
    applog::info("player", paused ? "paused" : "resumed");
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
    applog::info("player", std::string("seek ") + buf + " s");
}

void Player::setVolume(int volume) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    double v = static_cast<double>(volume);
    mpv_set_property(impl->mpv, "volume", MPV_FORMAT_DOUBLE, &v);
    if (impl->lastVolume >= 0 && impl->lastVolume != volume) {
        applog::info("player", "volume " + std::to_string(volume));
    }
    impl->lastVolume = volume;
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
