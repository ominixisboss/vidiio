// libmpv wrapper for the Switch: software render API + Switch audio output (ao_hos).
// The header (player.h) declares no data members, so per-instance state lives in a
// side table looked up by the Player pointer.

#include "player.h"

#include "core/log.h"

#include <mpv/client.h>
#include <mpv/render.h>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {

struct PlayerImpl {
    mpv_handle* mpv = nullptr;
    mpv_render_context* ctx = nullptr;
    int width = 0;
    int height = 0;
    int outWidth = 0;
    int outHeight = 0;
    int scaleStage = 0;      // 0 = full size, 1 = 80 %, 2 = 67 % when the Switch is too slow
    int slowFrames = 0;
    double renderMs = -1.0;  // smoothed time of mpv's software render + scale
    std::vector<uint8_t> buffer;
    bool haveFrame = false;
    bool eof = false;
    std::string lastError;
    // Diagnostics
    bool logFileInfo = false;
    bool loggedFirstFrame = false;
    bool loggedEofStats = false;
    bool loggedRenderError = false;
    bool loggedAudioCheck = false;
    bool loggedAudioReconfig = false;
    int lastVolume = -1;
    int externalSubId = -1;  // mpv track id of the external subtitle we added
    int animeLanguageMode = -1;  // Vidiio Anime: -1 default, 0 dubbed, 1 subbed, 2 both
    double pendingSeekOnLoad = -1.0;  // resume seek if mpv rejected the "start" option
    double resumeCheckTarget = -1.0;  // resume wanted; verify the first frame starts there
    // Stall watchdog: a stream can load with a video track and still show no frame (for
    // example a codec the NVTEGRA decoder cannot output). Retry once with hwdec=no.
    std::string loadUrl;
    std::vector<Header> loadHeaders;
    bool hasLoad = false;
    bool fileLoaded = false;  // MPV_EVENT_FILE_LOADED seen for the current load
    bool noVideoAtLoad = false;  // track-list right after load had no video track
    std::chrono::steady_clock::time_point loadedAt{};
    int stallRetries = 0;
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

// libass on the Switch is built without fontconfig, so it has no system fonts and draws
// no subtitle text until a font is given to it. Put the bundled UI font (Roboto) in a
// folder on the SD card once and hand that folder to mpv via --sub-fonts-dir.
constexpr const char* kSubFontsDir = "sdmc:/switch/vidiio/fonts";
constexpr const char* kSubFontPath = "sdmc:/switch/vidiio/fonts/font.ttf";
constexpr const char* kBundledFontPath = "romfs:/font.ttf";

// Copy the bundled font to the SD card when it is missing or has another size.
// Returns true when kSubFontPath exists afterwards.
bool ensureSubFont() {
    FILE* dstCheck = std::fopen(kSubFontPath, "rb");
    long existingSize = -1;
    if (dstCheck) {
        std::fseek(dstCheck, 0, SEEK_END);
        existingSize = std::ftell(dstCheck);
        std::fclose(dstCheck);
    }
    FILE* src = std::fopen(kBundledFontPath, "rb");
    if (!src) return existingSize > 0;
    std::fseek(src, 0, SEEK_END);
    const long size = std::ftell(src);
    std::fseek(src, 0, SEEK_SET);
    if (size <= 0) {
        std::fclose(src);
        return existingSize > 0;
    }
    if (existingSize == size) {
        std::fclose(src);
        return true;
    }
    std::string data(static_cast<size_t>(size), '\0');
    const size_t got = std::fread(&data[0], 1, data.size(), src);
    std::fclose(src);
    if (got != data.size()) return existingSize > 0;
    mkdir("sdmc:/switch/vidiio", 0777);
    mkdir(kSubFontsDir, 0777);
    FILE* dst = std::fopen(kSubFontPath, "wb");
    if (!dst) return existingSize > 0;
    const size_t written = std::fwrite(data.data(), 1, data.size(), dst);
    std::fclose(dst);
    return written == data.size();
}

// The embedded torrent server on 127.0.0.1 sends bytes only when a whole piece is
// verified, so a big piece can wait longer than a normal web host.
bool isLocalTorrentUrl(const std::string& url) {
    return url.compare(0, 17, "http://127.0.0.1:") == 0;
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

// True when the loaded file has a real video track (cover art pictures do not count).
bool hasVideoTrack(mpv_handle* mpv) {
    if (!mpv) return false;
    mpv_node node;
    std::memset(&node, 0, sizeof(node));
    if (mpv_get_property(mpv, "track-list", MPV_FORMAT_NODE, &node) < 0) return false;
    bool found = false;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num && !found; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list) continue;
            bool isVideo = false;
            bool isAlbumArt = false;
            for (int k = 0; k < item.u.list->num; ++k) {
                const char* key = item.u.list->keys[k];
                const mpv_node& val = item.u.list->values[k];
                if (!key) continue;
                if (std::strcmp(key, "type") == 0 && val.format == MPV_FORMAT_STRING && val.u.string) {
                    isVideo = std::strcmp(val.u.string, "video") == 0;
                } else if (std::strcmp(key, "albumart") == 0 && val.format == MPV_FORMAT_FLAG) {
                    isAlbumArt = val.u.flag != 0;
                }
            }
            if (isVideo && !isAlbumArt) found = true;
        }
    }
    mpv_free_node_contents(&node);
    return found;
}

void logStreamInfo(PlayerImpl* impl) {
    if (!impl || !impl->mpv) return;
    impl->logFileInfo = false;
    const std::string ao = getString(impl->mpv, "current-ao");
    const std::string inParams = getString(impl->mpv, "audio-params");
    const std::string outParams = getString(impl->mpv, "audio-out-params");
    applog::info("player", "video: " + getString(impl->mpv, "video-codec") + " " +
                               getString(impl->mpv, "dwidth") + "x" +
                               getString(impl->mpv, "dheight") + " | hwdec: " +
                               getString(impl->mpv, "hwdec-current") + " | audio: " +
                               getString(impl->mpv, "audio-codec") +
                               (inParams.empty() ? std::string() : " (" + inParams + ")") +
                               " | ao: " + (ao.empty() ? std::string("none") : ao) +
                               (outParams.empty() ? std::string() : " | audio out: " + outParams));
    if (ao == "null") {
        applog::warn("player", "audio output is null: no sound device is available "
                              "(applet mode cannot open the audio service)");
    }
}

// mpv track id of the external subtitle whose external-filename is url, or -1.
int findExternalSubId(mpv_handle* mpv, const std::string& url) {
    if (!mpv) return -1;
    mpv_node node;
    std::memset(&node, 0, sizeof(node));
    if (mpv_get_property(mpv, "track-list", MPV_FORMAT_NODE, &node) < 0) return -1;
    int found = -1;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list) continue;
            bool isExternal = false;
            int id = -1;
            std::string type;
            std::string filename;
            for (int k = 0; k < item.u.list->num; ++k) {
                const char* key = item.u.list->keys ? item.u.list->keys[k] : nullptr;
                const mpv_node& v = item.u.list->values[k];
                if (!key) continue;
                if (std::strcmp(key, "external") == 0 && v.format == MPV_FORMAT_FLAG) {
                    isExternal = v.u.flag != 0;
                } else if (std::strcmp(key, "id") == 0 && v.format == MPV_FORMAT_INT64) {
                    id = static_cast<int>(v.u.int64);
                } else if (std::strcmp(key, "type") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    type = v.u.string;
                } else if (std::strcmp(key, "external-filename") == 0 && v.format == MPV_FORMAT_STRING &&
                           v.u.string) {
                    filename = v.u.string;
                }
            }
            if (isExternal && type == "sub" && filename == url) found = id;
        }
    }
    mpv_free_node_contents(&node);
    return found;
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
            impl->fileLoaded = true;
            impl->noVideoAtLoad = !hasVideoTrack(impl->mpv);
            applog::info("player", "file loaded");
            if (impl->pendingSeekOnLoad > 0.0) {
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.2f", impl->pendingSeekOnLoad);
                const char* cmd[] = {"seek", buf, "absolute", nullptr};
                mpv_command(impl->mpv, cmd);
                applog::info("player", std::string("resume seek after load: ") + buf + " s");
                impl->pendingSeekOnLoad = -1.0;
            }
        } else if (ev->event_id == MPV_EVENT_AUDIO_RECONFIG) {
            if (!impl->loggedAudioReconfig) {
                impl->loggedAudioReconfig = true;
                const std::string ao = getString(impl->mpv, "current-ao");
                const std::string outParams = getString(impl->mpv, "audio-out-params");
                applog::info("player", "audio output: ao=" +
                                           (ao.empty() ? std::string("none") : ao) +
                                           (outParams.empty() ? std::string() : " | " + outParams));
            }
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

// Vidiio Anime audio/subtitle defaults, applied before every loadfile. Subbed and Both
// prefer Japanese audio (then English) and let mpv pick the English subtitle; Both also
// takes English audio when the file has no Japanese track. Dubbed prefers English audio
// (then Japanese) and selects no subtitle: sid=no until the viewer picks one in the
// subtitle menu.
void applyAnimeLanguage(PlayerImpl* impl) {
#ifdef VIDIIO_ANIME_EDITION
    if (!impl || !impl->mpv || impl->animeLanguageMode < 0) return;
    const bool dubbed = impl->animeLanguageMode == 0;
    mpv_set_property_string(impl->mpv, "alang", dubbed ? "eng,en,jpn,ja" : "jpn,ja,eng,en");
    mpv_set_property_string(impl->mpv, "slang", "eng,en");
    const int rc = mpv_set_property_string(impl->mpv, "sid", dubbed ? "no" : "auto");
    if (rc < 0) {
        applog::warn("player", std::string("sid option rejected: ") + mpv_error_string(rc));
    }
#else
    (void)impl;
#endif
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

        // Output goes through the render API. Audio: leave --ao unset so mpv autoprobes its
        // audio drivers (ao_hos first on the Switch build, null when no device opens).
        // Do NOT set "ao=auto": in mpv 0.36 --ao is a driver list, "auto" is not a driver,
        // and playback then fails with "Audio output auto not found!".
        setOpt(impl->mpv, "vo", "libmpv");
        setOpt(impl->mpv, "audio-channels", "stereo");
        setOpt(impl->mpv, "alang", "eng,en");
        setOpt(impl->mpv, "slang", "eng,en");
        setOpt(impl->mpv, "audio-display", "no");
        // In applet mode no audio device opens: use the null output so video still plays
        // (silently) instead of failing playback. The player screen shows a no-sound banner.
        setOpt(impl->mpv, "audio-fallback-to-null", "yes");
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
        // Hardware decode: "auto" tries the Switch NVTEGRA decoder (h264/hevc nvtegra from
        // the wiliwili ffmpeg build). "auto-safe" does NOT include nvtegra, so it fell back
        // to software decode and the Switch played everything in slow motion.
        setOpt(impl->mpv, "hwdec", "auto");
        // Software renderer options as used by wiliwili on the Switch: cheap bilinear
        // scaling, no drm prime, four decoder threads, short probe before playback.
        setOpt(impl->mpv, "vd-lavc-dr", "no");
        setOpt(impl->mpv, "vd-lavc-threads", "4");
        setOpt(impl->mpv, "vd-lavc-skiploopfilter", "all");
        setOpt(impl->mpv, "vd-lavc-fast", "yes");
        setOpt(impl->mpv, "sws-scaler", "bilinear");
        setOpt(impl->mpv, "sws-fast", "yes");
        setOpt(impl->mpv, "video-timing-offset", "0");
        // Give the lavf demuxer more than a fraction of a second to recognise a container and
        // its codecs (MKV, AVI, MPEG-TS, FLV, WMV): 0.4 s was too short for some streams.
        setOpt(impl->mpv, "demuxer-lavf-analyzeduration", "1.5");
        setOpt(impl->mpv, "demuxer-lavf-probescore", "24");
        setOpt(impl->mpv, "sub-auto", "no");
        const bool haveSubFont = ensureSubFont();
        if (haveSubFont) {
            setOpt(impl->mpv, "sub-fonts-dir", kSubFontsDir);
            setOpt(impl->mpv, "sub-font", "Roboto");
        }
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
        applog::info("player", "mpv initialized: vo=libmpv ao=autoprobe (hos) hwdec=auto "
                               "alang=eng,en audio-channels=stereo sws=bilinear sws-fast "
                               "vd-threads=4");
        if (haveSubFont) {
            applog::info("player", std::string("subtitle font: ") + kSubFontPath + " (Roboto)");
        } else {
            applog::warn("player", std::string("subtitle font missing: could not copy ") +
                                       kBundledFontPath + " to " + kSubFontPath);
        }
    }

    impl->width = width;
    impl->height = height;
    impl->outWidth = width;
    impl->outHeight = height;
    impl->scaleStage = 0;
    impl->slowFrames = 0;
    impl->renderMs = -1.0;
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

bool Player::load(const std::string& url, const std::vector<Header>& headers, double startSeconds) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv || url.empty()) {
        applog::error("player", "load called before the player was ready");
        return false;
    }

    impl->lastError.clear();
    impl->eof = false;
    impl->haveFrame = false;
    impl->fileLoaded = false;
    impl->noVideoAtLoad = false;
    impl->logFileInfo = false;
    impl->loggedFirstFrame = false;
    impl->loggedEofStats = false;
    impl->loggedRenderError = false;
    impl->loggedAudioCheck = false;
    impl->loggedAudioReconfig = false;
    impl->externalSubId = -1;
    impl->scaleStage = 0;
    impl->slowFrames = 0;
    impl->renderMs = -1.0;
    impl->outWidth = impl->width;
    impl->outHeight = impl->height;

    // mpv reads http-header-fields as a comma-separated list. mpvHeaderFields escapes commas
    // and backslashes inside values, so a browser User-Agent or Accept header (they contain
    // commas) reaches the server as one header and not as broken lines (HTTP 400).
    std::string headerNames;
    for (const Header& h : headers) {
        if (h.name.empty() || h.value.empty()) continue;
        if (!headerNames.empty()) headerNames += ",";
        headerNames += h.name;
    }
    const std::string fields = mpvHeaderFields(headers);
    mpv_set_property_string(impl->mpv, "http-header-fields", fields.empty() ? "" : fields.c_str());
    mpv_set_property_string(impl->mpv, "pause", "no");
    // Give a local torrent stream twice the read timeout of a normal web stream.
    mpv_set_property_string(impl->mpv, "network-timeout", isLocalTorrentUrl(url) ? "60" : "30");

    // Resume: mpv's "start" option applies to the next loaded file. If mpv rejects it, or
    // starts at the beginning anyway (first frame check in renderFrame), seek to the saved
    // point instead.
    impl->pendingSeekOnLoad = -1.0;
    impl->resumeCheckTarget = -1.0;
    // A new URL starts with hardware decoding again; a retry of the same URL keeps its mode.
    if (!impl->hasLoad || impl->loadUrl != url) {
        impl->stallRetries = 0;
        mpv_set_property_string(impl->mpv, "hwdec", "auto");
    }
    impl->loadUrl = url;
    impl->loadHeaders = headers;
    impl->hasLoad = true;
    impl->loadedAt = std::chrono::steady_clock::now();
    char startBuf[32];
    const bool wantResume = startSeconds > 0.0 && startSeconds == startSeconds;
    if (wantResume) {
        std::snprintf(startBuf, sizeof(startBuf), "%.2f", startSeconds);
    } else {
        std::snprintf(startBuf, sizeof(startBuf), "none");
    }
    const int startRc = mpv_set_property_string(impl->mpv, "start", startBuf);
    if (wantResume) {
        if (startRc < 0) {
            impl->pendingSeekOnLoad = startSeconds;
            applog::warn("player", "resume at " + std::string(startBuf) +
                                       " s: start option rejected (" + mpv_error_string(startRc) +
                                       "), will seek after load");
        } else {
            impl->resumeCheckTarget = startSeconds;
            applog::info("player", "resume at " + std::string(startBuf) + " s");
        }
    }

    applog::info("player", "load: " + url + " | headers: " +
                               (headerNames.empty() ? std::string("none") : headerNames));
    // A manual audio pick belongs to the stream it was picked in: each new load starts
    // from automatic selection (alang, set by the app's audio mode) again.
    mpv_set_property_string(impl->mpv, "aid", "auto");
    applyAnimeLanguage(impl);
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
    impl->fileLoaded = false;
    impl->noVideoAtLoad = false;
    impl->lastError.clear();
    impl->externalSubId = -1;
    impl->pendingSeekOnLoad = -1.0;
    impl->resumeCheckTarget = -1.0;
    impl->hasLoad = false;
    impl->loadUrl.clear();
    impl->stallRetries = 0;
    drainEvents(impl);
}

bool Player::renderFrame(const uint8_t** outPixels, int* outStride, int* outWidth, int* outHeight) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv || !impl->ctx || impl->buffer.empty()) return false;
    if (!outPixels || !outStride || !outWidth || !outHeight) return false;

    drainEvents(impl);

    if (impl->logFileInfo && !impl->loggedAudioCheck) {
        const std::string ao = getString(impl->mpv, "current-ao");
        if (!ao.empty()) {
            impl->loggedAudioCheck = true;
            if (ao == "null") {
                applog::warn("player", "no sound: mpv uses the null audio output "
                                       "(no audio device - applet mode cannot open audio)");
            }
        }
    }

    const bool paused = getFlag(impl->mpv, "pause");
    uint64_t flags = mpv_render_context_update(impl->ctx);
    if (flags & MPV_RENDER_UPDATE_FRAME) {
        int size[2] = {impl->width, impl->height};
        if (impl->scaleStage == 1) {
            size[0] = (impl->width * 4 / 5) & ~1;
            size[1] = (impl->height * 4 / 5) & ~1;
        } else if (impl->scaleStage >= 2) {
            size[0] = (impl->width * 2 / 3) & ~1;
            size[1] = (impl->height * 2 / 3) & ~1;
        }
        if (size[0] < 16) size[0] = 16;
        if (size[1] < 16) size[1] = 16;
        size_t stride = static_cast<size_t>(size[0]) * 4u;
        void* pixels = impl->buffer.data();
        char format[] = "bgr0";  // bytes B,G,R,X -> SDL_PIXELFORMAT_ARGB8888 on little-endian
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_SW_SIZE, size},
            {MPV_RENDER_PARAM_SW_FORMAT, format},
            {MPV_RENDER_PARAM_SW_STRIDE, &stride},
            {MPV_RENDER_PARAM_SW_POINTER, pixels},
            {MPV_RENDER_PARAM_INVALID, nullptr},
        };
        const auto t0 = std::chrono::steady_clock::now();
        const int rrc = mpv_render_context_render(impl->ctx, params);
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (rrc >= 0) {
            impl->haveFrame = true;
            impl->outWidth = size[0];
            impl->outHeight = size[1];
            if (!impl->loggedFirstFrame) {
                impl->loggedFirstFrame = true;
                char msg[128];
                std::snprintf(msg, sizeof(msg), "first video frame rendered: %dx%d (%.1f ms)",
                              size[0], size[1], ms);
                applog::info("player", msg);
            }
            // Lower the video buffer when software scaling cannot hold 60 fps.
            if (impl->renderMs < 0.0) impl->renderMs = ms;
            else impl->renderMs = impl->renderMs * 0.9 + ms * 0.1;
            if (!paused && impl->scaleStage < 2 && impl->renderMs > 14.0) {
                if (++impl->slowFrames >= 60) {
                    ++impl->scaleStage;
                    impl->slowFrames = 0;
                    impl->renderMs = -1.0;
                    int nw = impl->width, nh = impl->height;
                    if (impl->scaleStage == 1) {
                        nw = (impl->width * 4 / 5) & ~1;
                        nh = (impl->height * 4 / 5) & ~1;
                    } else {
                        nw = (impl->width * 2 / 3) & ~1;
                        nh = (impl->height * 2 / 3) & ~1;
                    }
                    char msg[160];
                    std::snprintf(msg, sizeof(msg),
                                  "slow software render (%.1f ms/frame): video buffer lowered to %dx%d",
                                  ms, nw, nh);
                    applog::warn("player", msg);
                }
            } else if (!paused && impl->slowFrames > 0) {
                --impl->slowFrames;
            }
        } else if (!impl->loggedRenderError) {
            impl->loggedRenderError = true;
            applog::error("player", std::string("frame render failed: ") +
                                       mpv_error_string(rrc) + " (code " + std::to_string(rrc) + ")");
        }
    }

    // Resume check: mpv's "start" option should begin the file at the saved point. When the
    // first frame appears near the beginning instead (the option was ignored, for example
    // when loadfile replaced a stream that was still loaded), seek to the saved point once.
    if (impl->resumeCheckTarget > 0.0 && impl->haveFrame) {
        const double target = impl->resumeCheckTarget;
        const double at = getDouble(impl->mpv, "time-pos");
        impl->resumeCheckTarget = -1.0;
        if (at + 5.0 < target) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", target);
            const char* cmd[] = {"seek", buf, "absolute", nullptr};
            mpv_command(impl->mpv, cmd);
            applog::warn("player", "resume at " + std::string(buf) + " s: mpv started at " +
                                       std::to_string(at) + " s, seeking now");
        } else {
            applog::info("player", "resume applied at " + std::to_string(at) + " s");
        }
    }

    // A file with no video track (audio-only stream, radio, music file) never draws a frame,
    // and the stall watchdog below only handles files that do have a video track, so it would
    // sit on a black screen forever. Give tracks a few seconds to appear (HLS playlists), then
    // fail with a clear message so the app can switch to the next source.
    if (impl->noVideoAtLoad && !impl->haveFrame && impl->lastError.empty() && !impl->eof &&
        !paused && impl->hasLoad) {
        const double waitedNoVideo =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - impl->loadedAt).count();
        if (waitedNoVideo > 5.0 && !hasVideoTrack(impl->mpv)) {
            impl->lastError = "No video in this stream.";
            applog::error("player", "file loaded with no video track (audio codec " +
                                       getString(impl->mpv, "audio-codec") + "): giving up");
        }
    }

    // Stall watchdog: file loaded with a video track, but still no frame drawn.
    if (!impl->haveFrame && impl->lastError.empty() && !impl->eof && !paused && impl->hasLoad) {
        const double waited =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - impl->loadedAt).count();
        // Software decode can be slow (high-bitrate HEVC/AV1 on a loaded CPU) and a local
        // torrent stream first has to fetch a whole piece, so the retry gets the longest
        // grace period and a torrent stream gets more time than a direct link.
        const bool localTorrent = isLocalTorrentUrl(impl->loadUrl);
        const double limit = impl->stallRetries >= 1 ? 60.0 : (localTorrent ? 45.0 : 15.0);
        if (waited > limit && (impl->logFileInfo || getDouble(impl->mpv, "duration") > 0.0)) {
            if (impl->stallRetries < 1 && hasVideoTrack(impl->mpv)) {
                const std::string hw = getString(impl->mpv, "hwdec-current");
                char msg[200];
                std::snprintf(msg, sizeof(msg),
                              "no video frame after %.0f s (hwdec %s): retrying with software decode",
                              waited, hw.empty() ? "none" : hw.c_str());
                applog::warn("player", msg);
                double pos = getDouble(impl->mpv, "time-pos");
                // No frame yet: keep the resume point of this load for the software retry.
                if (pos <= 0.0 && impl->resumeCheckTarget > 0.0) pos = impl->resumeCheckTarget;
                if (pos <= 0.0 && impl->pendingSeekOnLoad > 0.0) pos = impl->pendingSeekOnLoad;
                const std::string url = impl->loadUrl;
                const std::vector<Header> headers = impl->loadHeaders;
                mpv_set_property_string(impl->mpv, "hwdec", "no");
                ++impl->stallRetries;
                if (url.empty() || !load(url, headers, pos > 0.0 ? pos : 0.0)) {
                    impl->lastError = "Could not restart the stream in software decode mode.";
                }
            } else if (impl->stallRetries >= 1 && hasVideoTrack(impl->mpv)) {
                impl->lastError = "No video could be decoded. The codec may be unsupported.";
                applog::error("player", "no video frame after software decode retry: giving up (" +
                                           getString(impl->mpv, "video-codec") + ")");
            }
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
    *outStride = impl->outWidth * 4;
    *outWidth = impl->outWidth;
    *outHeight = impl->outHeight;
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

void Player::seekAbsolute(double seconds) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    if (seconds < 0.0) seconds = 0.0;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", seconds);
    const char* cmd[] = {"seek", buf, "absolute", nullptr};
    mpv_command(impl->mpv, cmd);
    applog::info("player", std::string("seek to ") + buf + " s");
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

bool Player::addSubtitle(const std::string& url, const std::string& title, const std::string& lang) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv || url.empty()) return false;
    // Replace the external track we added before, so the track list stays small and the
    // previous subtitle file is not downloaded again.
    if (impl->externalSubId >= 0) {
        const std::string idStr = std::to_string(impl->externalSubId);
        const char* rm[] = {"sub-remove", idStr.c_str(), nullptr};
        mpv_command(impl->mpv, rm);
        impl->externalSubId = -1;
    }
    const std::string safeTitle = title.empty() ? std::string("Subtitle") : title;
    const std::string safeLang = lang.empty() ? std::string("und") : lang;
    const char* cmd[] = {"sub-add", url.c_str(), "select", safeTitle.c_str(), safeLang.c_str(), nullptr};
    const int rc = mpv_command(impl->mpv, cmd);
    if (rc < 0) {
        applog::warn("player", std::string("sub-add failed: ") + mpv_error_string(rc) +
                                   " | title: " + safeTitle);
        return false;
    }
    impl->externalSubId = findExternalSubId(impl->mpv, url);
    applog::info("player", "subtitle selected: " + safeTitle + " (" + safeLang + ")");
    return true;
}

void Player::disableSubtitles() {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return;
    mpv_set_property_string(impl->mpv, "sid", "no");
    applog::info("player", "subtitles off");
}

std::vector<Player::SubtitleTrackInfo> Player::subtitleTracks() const {
    std::vector<SubtitleTrackInfo> out;
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return out;
    mpv_node node;
    std::memset(&node, 0, sizeof(node));
    if (mpv_get_property(impl->mpv, "track-list", MPV_FORMAT_NODE, &node) < 0) return out;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list) continue;
            SubtitleTrackInfo t;
            std::string type;
            for (int k = 0; k < item.u.list->num; ++k) {
                const char* key = item.u.list->keys ? item.u.list->keys[k] : nullptr;
                const mpv_node& v = item.u.list->values[k];
                if (!key) continue;
                if (std::strcmp(key, "type") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    type = v.u.string;
                } else if (std::strcmp(key, "id") == 0 && v.format == MPV_FORMAT_INT64) {
                    t.id = static_cast<int>(v.u.int64);
                } else if (std::strcmp(key, "lang") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    t.lang = v.u.string;
                } else if (std::strcmp(key, "title") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    t.title = v.u.string;
                } else if (std::strcmp(key, "codec") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    t.codec = v.u.string;
                } else if (std::strcmp(key, "external") == 0 && v.format == MPV_FORMAT_FLAG) {
                    t.external = v.u.flag != 0;
                } else if (std::strcmp(key, "selected") == 0 && v.format == MPV_FORMAT_FLAG) {
                    t.selected = v.u.flag != 0;
                }
            }
            if (type == "sub" && t.id >= 0) out.push_back(std::move(t));
        }
    }
    mpv_free_node_contents(&node);
    return out;
}

bool Player::selectSubtitle(int id) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    if (id < 0) {
        disableSubtitles();
        return true;
    }
    const std::string sid = std::to_string(id);
    const int rc = mpv_set_property_string(impl->mpv, "sid", sid.c_str());
    if (rc < 0) {
        applog::warn("player", "subtitle select failed: " + std::string(mpv_error_string(rc)) +
                                   " (track " + sid + ")");
        return false;
    }
    applog::info("player", "subtitle track selected: " + sid);
    return true;
}

bool Player::isPaused() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    return getFlag(impl->mpv, "pause");
}

bool Player::isBuffering() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    // mpv pauses playback itself when the network cache runs out (cache-pause is on by
    // default). The viewer pause flag stays off, so this is cache wait only.
    return getFlag(impl->mpv, "paused-for-cache");
}

void Player::setAnimeLanguageMode(AnimeAudio audio) {
#ifdef VIDIIO_ANIME_EDITION
    PlayerImpl* impl = findImpl(this);
    if (!impl) return;
    const int mode = audio == AnimeAudio::Dubbed ? 0 : (audio == AnimeAudio::Both ? 2 : 1);
    if (impl->animeLanguageMode == mode) return;
    impl->animeLanguageMode = mode;
    const char* how = audio == AnimeAudio::Dubbed
                          ? "English audio first, subtitles off"
                          : (audio == AnimeAudio::Both
                                 ? "Japanese audio first, then English; English subtitles"
                                 : "Japanese audio first, English subtitles");
    applog::info("player", std::string("anime language mode: ") + animeAudioLabel(audio) +
                               " (" + how + ")");
#else
    (void)audio;
#endif
}

std::vector<Player::AudioTrackInfo> Player::audioTracks() const {
    std::vector<AudioTrackInfo> out;
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return out;
    mpv_node node;
    std::memset(&node, 0, sizeof(node));
    if (mpv_get_property(impl->mpv, "track-list", MPV_FORMAT_NODE, &node) < 0) return out;
    if (node.format == MPV_FORMAT_NODE_ARRAY && node.u.list) {
        for (int i = 0; i < node.u.list->num; ++i) {
            const mpv_node& item = node.u.list->values[i];
            if (item.format != MPV_FORMAT_NODE_MAP || !item.u.list) continue;
            AudioTrackInfo t;
            std::string type;
            for (int k = 0; k < item.u.list->num; ++k) {
                const char* key = item.u.list->keys ? item.u.list->keys[k] : nullptr;
                const mpv_node& v = item.u.list->values[k];
                if (!key) continue;
                if (std::strcmp(key, "type") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    type = v.u.string;
                } else if (std::strcmp(key, "id") == 0 && v.format == MPV_FORMAT_INT64) {
                    t.id = static_cast<int>(v.u.int64);
                } else if (std::strcmp(key, "lang") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    t.lang = v.u.string;
                } else if (std::strcmp(key, "title") == 0 && v.format == MPV_FORMAT_STRING && v.u.string) {
                    t.title = v.u.string;
                } else if (std::strcmp(key, "selected") == 0 && v.format == MPV_FORMAT_FLAG) {
                    t.selected = v.u.flag != 0;
                }
            }
            if (type == "audio" && t.id >= 0) out.push_back(std::move(t));
        }
    }
    mpv_free_node_contents(&node);
    return out;
}

bool Player::selectAudio(int id) {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    const std::string aid = id < 0 ? std::string("auto") : std::to_string(id);
    const int rc = mpv_set_property_string(impl->mpv, "aid", aid.c_str());
    if (rc < 0) {
        applog::warn("player", "audio track select failed: " + std::string(mpv_error_string(rc)) +
                                   " (track " + aid + ")");
        return false;
    }
    applog::info("player", id < 0 ? std::string("audio track: auto")
                                  : "audio track selected: " + aid);
    return true;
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

bool Player::isFileLoaded() const {
    PlayerImpl* impl = findImpl(this);
    return impl && impl->fileLoaded;
}

bool Player::hasVideoFrame() const {
    PlayerImpl* impl = findImpl(this);
    return impl && impl->haveFrame;
}

bool Player::audioUnavailable() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl || !impl->mpv) return false;
    if (getFlag(impl->mpv, "idle-active")) return false;
    return getString(impl->mpv, "current-ao") == "null";
}

std::string Player::lastError() const {
    PlayerImpl* impl = findImpl(this);
    if (!impl) return std::string();
    return impl->lastError;
}
