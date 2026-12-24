// Vidiio for Nintendo Switch: screens, input, background jobs and drawing.

#include "app.h"

#include "keyboard.h"
#include "player.h"
#include "ui.h"

#include "core/addons.h"
#include "core/cinemeta.h"
#include "core/curl_http.h"
#include "core/log.h"
#include "core/strutil.h"
#include "core/verifier.h"

#include <SDL2/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr int kScreenW = 1280;
constexpr int kScreenH = 720;
constexpr int kHeaderH = 72;
constexpr int kFooterY = 654;
constexpr int kFooterH = 66;

constexpr int kRowsHome = 8;
constexpr int kRowsSearch = 8;
constexpr int kRowsEpisodes = 8;
constexpr int kRowsAddons = 8;
constexpr int kRowsSources = 7;

constexpr float kRepeatDelay = 0.35f;
constexpr float kRepeatRate = 0.09f;

enum class Screen { Boot, Home, Search, Detail, Addons, Sources, Player };

struct ManifestsState {
    std::mutex m;
    std::vector<AddonManifest> manifests;
    std::atomic<bool> done{false};
};

struct CatalogState {
    std::mutex m;
    bool loading = true;
    std::string error;
    std::vector<MediaItem> items;
};

struct SearchState {
    std::mutex m;
    bool loading = true;
    std::string query;
    std::string error;
    std::vector<MediaItem> items;
};

struct DetailState {
    std::mutex m;
    bool loading = true;
    std::string error;
    std::vector<Episode> episodes;
};

struct AddonEntry {
    AddonManifest manifest;
    bool enabled = true;
};

struct SourcesState {
    enum Stage { Fetching = 0, Verifying = 1, Done = 2 };
    std::mutex m;
    Stage stage = Fetching;
    std::string error;
    int progressDone = 0;
    int progressTotal = 0;
    std::vector<StreamSource> sources;
};

std::string fmtTime(double secs) {
    if (secs < 0.0 || !std::isfinite(secs)) secs = 0.0;
    int t = static_cast<int>(secs);
    int h = t / 3600;
    int m = (t % 3600) / 60;
    int s = t % 60;
    char buf[32];
    if (h > 0) {
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    } else {
        std::snprintf(buf, sizeof(buf), "%d:%02d", m, s);
    }
    return std::string(buf);
}

const char* screenName(Screen s) {
    switch (s) {
        case Screen::Boot: return "Boot";
        case Screen::Home: return "Home";
        case Screen::Search: return "Search";
        case Screen::Detail: return "Detail";
        case Screen::Addons: return "Addons";
        case Screen::Sources: return "Sources";
        case Screen::Player: return "Player";
    }
    return "?";
}

}  // namespace

struct App::Impl {
    SDL_Renderer* renderer = nullptr;
    SDL_Window* window = nullptr;

    CurlHttpClient http;
    Ui ui;
    Player player;
    SDL_Texture* videoTex = nullptr;
    bool playerReady = false;
    bool shutDown = false;

    // Controller
    SDL_GameController* pad = nullptr;
    bool padWarned = false;
    std::array<bool, 32> prevBtn{};
    int lastDirX = 0;
    int lastDirY = 0;
    float holdY = 0.0f;
    float holdX = 0.0f;

    // Navigation
    Screen screen = Screen::Boot;
    Screen detailReturn = Screen::Home;
    Screen sourcesReturn = Screen::Home;

    // Background tasks
    struct Task {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> finished;
    };
    std::vector<Task> tasks;

    // Data
    std::shared_ptr<ManifestsState> manifestsState;
    std::vector<AddonEntry> addons;

    std::shared_ptr<CatalogState> homeStates[2];
    int homeTab = 0;
    int homeSel[2] = {0, 0};
    int homeScroll[2] = {0, 0};

    std::shared_ptr<SearchState> searchState;
    int searchSel = 0;
    int searchScroll = 0;

    MediaItem detailItem;
    std::shared_ptr<DetailState> detailState;
    int detailSel = 0;
    int detailScroll = 0;

    int addonsSel = 0;
    int addonsScroll = 0;

    std::string sourceType;
    std::string sourceId;
    std::string sourceTitle;
    std::shared_ptr<SourcesState> sourcesState;
    int sourcesSel = 0;
    int sourcesScroll = 0;

    std::string playerTitle;
    std::string playerSub;
    std::string playerError;
    int volume = 100;
    bool showHud = true;
    float eofTimer = 0.0f;

    // Lifecycle
    bool init();
    void handleEvent(const SDL_Event& ev);
    void update(float dt);
    void render();
    void shutdown();

    // Tasks
    void launch(std::function<void()> fn);
    void reapTasks();
    void joinAll();

    // Background jobs
    void startManifests();
    void startHomeCatalog(int tab);
    void startSearch(const std::string& query);
    void startEpisodes(const std::string& id);
    void startSources(const std::string& type, const std::string& id, const std::string& title);

    // Actions
    void openItem(const MediaItem& item);
    void beginPlay(const StreamSource& src);

    // Input helpers
    void openPad();
    bool pressed(SDL_GameControllerButton b);
    int axisY();
    int axisX();
    void moveSel(int& sel, int& scroll, int count, int delta, int visible);

    // Drawing helpers
    std::string fit(const std::string& s, int maxW, int size, bool bold = false);
    void drawHeader(const std::string& section);
    void drawFooter(const std::string& hints, SDL_Color color = colors::textDim);
    void drawItemRow(const MediaItem& it, bool selected, int y, bool tagType);

    void renderBoot();
    void renderHome();
    void renderSearch();
    void renderDetail();
    void renderAddons();
    void renderSources();
    void renderPlayer();
};

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

bool App::Impl::init() {
    if (!renderer) return false;
    if (!ui.init(renderer)) {
        applog::error("ui", "UI init failed: TTF_Init or font load failed");
        return false;
    }
    applog::info("ui", "UI ready (font loaded)");
    openPad();
    screen = Screen::Boot;
    startManifests();
    return true;
}

void App::Impl::handleEvent(const SDL_Event& ev) {
    if (ev.type == SDL_CONTROLLERDEVICEADDED) {
        applog::info("input", "controller added");
        if (!pad) {
            pad = SDL_GameControllerOpen(ev.cdevice.which);
            if (pad) {
                prevBtn.fill(false);
                const char* name = SDL_GameControllerName(pad);
                applog::info("input", std::string("controller opened: ") + (name ? name : "unknown"));
            }
        }
    } else if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
        if (pad) {
            SDL_Joystick* js = SDL_GameControllerGetJoystick(pad);
            if (js && SDL_JoystickInstanceID(js) == ev.cdevice.which) {
                SDL_GameControllerClose(pad);
                pad = nullptr;
                prevBtn.fill(false);
                applog::info("input", "controller removed");
            }
        }
    }
}

void App::Impl::shutdown() {
    applog::info("app", "shutting down");
    joinAll();
    if (videoTex) {
        SDL_DestroyTexture(videoTex);
        videoTex = nullptr;
    }
    player.shutdown();
    if (pad) {
        SDL_GameControllerClose(pad);
        pad = nullptr;
    }
    ui.shutdown();
}

// ---------------------------------------------------------------------------
// Tasks
// ---------------------------------------------------------------------------

void App::Impl::launch(std::function<void()> fn) {
    auto fin = std::make_shared<std::atomic<bool>>(false);
    Task t;
    t.finished = fin;
    t.thread = std::thread([fn, fin]() {
        fn();
        fin->store(true);
    });
    tasks.push_back(std::move(t));
}

void App::Impl::reapTasks() {
    for (size_t i = 0; i < tasks.size();) {
        if (tasks[i].finished->load()) {
            if (tasks[i].thread.joinable()) tasks[i].thread.join();
            tasks.erase(tasks.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void App::Impl::joinAll() {
    for (Task& t : tasks) {
        if (t.thread.joinable()) t.thread.join();
    }
    tasks.clear();
}

// ---------------------------------------------------------------------------
// Background jobs
// ---------------------------------------------------------------------------

void App::Impl::startManifests() {
    std::shared_ptr<ManifestsState> state = std::make_shared<ManifestsState>();
    manifestsState = state;
    launch([this, state]() {
        std::vector<AddonManifest> ms = loadAddonManifests(http, builtinAddonUrls());
        applog::info("app", "addons loaded: " + std::to_string(ms.size()) + " of " +
                                 std::to_string(builtinAddonUrls().size()));
        {
            std::lock_guard<std::mutex> lk(state->m);
            state->manifests = std::move(ms);
        }
        state->done.store(true);
    });
}

void App::Impl::startHomeCatalog(int tab) {
    std::shared_ptr<CatalogState> state = std::make_shared<CatalogState>();
    homeStates[tab] = state;
    homeSel[tab] = 0;
    homeScroll[tab] = 0;
    const std::string type = tab == 0 ? "movie" : "series";
    launch([this, state, type]() {
        std::vector<MediaItem> items = fetchCatalog(http, type, "top");
        std::lock_guard<std::mutex> lk(state->m);
        state->items = std::move(items);
        if (state->items.empty()) {
            state->error = "Could not load this list.";
            applog::warn("app", "catalog " + type + " failed: no items");
        } else {
            applog::info("app", "catalog " + type + ": " + std::to_string(state->items.size()) +
                                     " items");
        }
        state->loading = false;
    });
}

void App::Impl::startSearch(const std::string& query) {
    std::shared_ptr<SearchState> state = std::make_shared<SearchState>();
    state->query = query;
    searchState = state;
    searchSel = 0;
    searchScroll = 0;
    launch([this, state, query]() {
        applog::info("app", "search: \"" + query + "\"");
        std::vector<MediaItem> movies = fetchCatalog(http, "movie", "top", query);
        std::vector<MediaItem> series = fetchCatalog(http, "series", "top", query);
        const size_t movieCount = movies.size();
        const size_t seriesCount = series.size();
        movies.insert(movies.end(), series.begin(), series.end());
        std::lock_guard<std::mutex> lk(state->m);
        state->items = std::move(movies);
        if (state->items.empty()) state->error = "No results for \"" + query + "\".";
        applog::info("app", "search results: " + std::to_string(movieCount) + " movies, " +
                                 std::to_string(seriesCount) + " series");
        state->loading = false;
    });
}

void App::Impl::startEpisodes(const std::string& id) {
    std::shared_ptr<DetailState> state = std::make_shared<DetailState>();
    detailState = state;
    launch([this, state, id]() {
        std::vector<Episode> eps = fetchEpisodes(http, id);
        std::lock_guard<std::mutex> lk(state->m);
        state->episodes = std::move(eps);
        if (state->episodes.empty()) {
            state->error = "No episodes found for this series.";
            applog::warn("app", "episodes failed for " + id);
        } else {
            applog::info("app", "episodes for " + id + ": " + std::to_string(state->episodes.size()));
        }
        state->loading = false;
    });
}

void App::Impl::startSources(const std::string& type, const std::string& id, const std::string& title) {
    sourceType = type;
    sourceId = id;
    sourceTitle = title;

    std::shared_ptr<SourcesState> state = std::make_shared<SourcesState>();
    sourcesState = state;
    sourcesSel = 0;
    sourcesScroll = 0;

    std::vector<AddonManifest> enabled;
    std::string enabledNames;
    for (const AddonEntry& e : addons) {
        if (!e.enabled) continue;
        enabled.push_back(e.manifest);
        if (!enabledNames.empty()) enabledNames += ", ";
        enabledNames += e.manifest.name;
    }
    applog::info("sources", "request: " + type + " " + id + " \"" + title + "\" | enabled addons (" +
                                std::to_string(enabled.size()) + "): " +
                                (enabledNames.empty() ? std::string("none") : enabledNames));

    launch([this, state, enabled, type, id]() {
        // Stage 1: ask every enabled addon for streams.
        std::vector<StreamSource> streams = fetchStreams(
            http, enabled, type, id, [state](int done, int total) {
                std::lock_guard<std::mutex> lk(state->m);
                state->stage = SourcesState::Fetching;
                state->progressDone = done;
                state->progressTotal = total;
            });
        applog::info("sources", "fetched " + std::to_string(streams.size()) + " sources for " + id);
        if (streams.empty()) applog::warn("sources", "no sources returned by enabled addons");

        for (StreamSource& s : streams) s.health = SourceHealth::checking();
        sortSources(streams);

        {
            std::lock_guard<std::mutex> lk(state->m);
            state->sources = streams;
            state->stage = SourcesState::Verifying;
            state->progressDone = 0;
            state->progressTotal = static_cast<int>(streams.size());
        }

        // Stage 2: verify on a private copy, then publish the sorted result in one step.
        // (The UI reads state->sources under the same mutex, so the worker must not hand
        // it a vector that other workers are still mutating.)
        std::vector<StreamSource> verified = streams;
        verifySources(http, verified, [state](int done, int total) {
            std::lock_guard<std::mutex> lk(state->m);
            state->progressDone = done;
            state->progressTotal = total;
        });

        int working = 0, unverified = 0, dead = 0, torrents = 0;
        for (const StreamSource& s : verified) {
            if (s.isTorrent) ++torrents;
            switch (s.health.status) {
                case SourceStatus::WORKING: ++working; break;
                case SourceStatus::UNKNOWN: ++unverified; break;
                case SourceStatus::DEAD: ++dead; break;
                default: break;
            }
        }
        std::string top;
        if (!verified.empty()) {
            const StreamSource& first = verified.front();
            top = " | top: " + first.serverName + " (" + sourceStatusLabel(first.health.status) +
                  (first.health.note.empty() ? "" : " " + first.health.note) + ")";
        }
        applog::info("sources", "done: total=" + std::to_string(verified.size()) + " working=" +
                                    std::to_string(working) + " unverified=" +
                                    std::to_string(unverified) + " dead=" + std::to_string(dead) +
                                    " torrents=" + std::to_string(torrents) + top);

        std::lock_guard<std::mutex> lk(state->m);
        state->sources = std::move(verified);
        state->stage = SourcesState::Done;
    });
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void App::Impl::openItem(const MediaItem& item) {
    applog::info("app", "open " + item.type + " " + item.id + " \"" + item.name + "\"");
    if (item.type == "series") {
        detailReturn = screen;
        detailItem = item;
        detailSel = 0;
        detailScroll = 0;
        screen = Screen::Detail;
        startEpisodes(item.id);
    } else {
        sourcesReturn = screen;
        screen = Screen::Sources;
        startSources("movie", item.id, item.name);
    }
}

void App::Impl::beginPlay(const StreamSource& src) {
    applog::info("play", "start: " + src.serverName + " | addon=" + src.sourceName + " | quality=" +
                             src.quality + " | host=" + applog::urlHost(src.url) +
                             (src.isM3u8 ? " | HLS" : "") + " | headers=" +
                             std::to_string(src.headers.size()));
    if (!playerReady) {
        playerReady = player.init(kScreenW, kScreenH);
        if (playerReady) player.setVolume(volume);
    }
    playerError.clear();
    if (!playerReady) {
        playerError = "The player could not be started.";
        applog::error("play", "player init failed");
        screen = Screen::Player;
        return;
    }
    playerTitle = src.serverName;
    playerSub = src.sourceName;
    if (!src.quality.empty()) {
        if (!playerSub.empty()) playerSub += " · ";
        playerSub += src.quality;
    }
    showHud = true;
    eofTimer = 0.0f;
    player.load(src.url, src.headers);
    screen = Screen::Player;
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

void App::Impl::openPad() {
    if (pad) return;
    int n = SDL_NumJoysticks();
    for (int i = 0; i < n; ++i) {
        if (SDL_IsGameController(i)) {
            pad = SDL_GameControllerOpen(i);
            if (pad) {
                prevBtn.fill(false);
                const char* name = SDL_GameControllerName(pad);
                applog::info("input", std::string("controller opened: ") + (name ? name : "unknown"));
                break;
            }
        }
    }
    if (!pad && !padWarned) {
        padWarned = true;
        applog::warn("input", "no controller found");
    }
}

bool App::Impl::pressed(SDL_GameControllerButton b) {
    if (b < 0 || static_cast<int>(b) >= static_cast<int>(prevBtn.size())) return false;
    const size_t idx = static_cast<size_t>(b);
    bool down = pad && SDL_GameControllerGetButton(pad, b) == SDL_PRESSED;
    bool was = prevBtn[idx];
    prevBtn[idx] = down;
    return down && !was;
}

int App::Impl::axisY() {
    if (!pad) return 0;
    bool up = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_UP) == SDL_PRESSED;
    bool down = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN) == SDL_PRESSED;
    if (!up && !down) {
        Sint16 a = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (a < -16000) up = true;
        else if (a > 16000) down = true;
    }
    if (down && !up) return 1;
    if (up && !down) return -1;
    return 0;
}

int App::Impl::axisX() {
    if (!pad) return 0;
    bool left = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT) == SDL_PRESSED;
    bool right = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT) == SDL_PRESSED;
    if (!left && !right) {
        Sint16 a = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        if (a < -16000) left = true;
        else if (a > 16000) right = true;
    }
    if (right && !left) return 1;
    if (left && !right) return -1;
    return 0;
}

void App::Impl::moveSel(int& sel, int& scroll, int count, int delta, int visible) {
    if (count <= 0) {
        sel = 0;
        scroll = 0;
        return;
    }
    sel = std::max(0, std::min(count - 1, sel + delta));
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + visible) scroll = sel - visible + 1;
    if (scroll < 0) scroll = 0;
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------

void App::Impl::update(float dt) {
    if (!renderer) return;
    reapTasks();

    if (pad && !SDL_GameControllerGetAttached(pad)) {
        SDL_GameControllerClose(pad);
        pad = nullptr;
        prevBtn.fill(false);
    }
    if (!pad) openPad();

    bool a = pressed(SDL_CONTROLLER_BUTTON_A);
    bool b = pressed(SDL_CONTROLLER_BUTTON_B);
    bool x = pressed(SDL_CONTROLLER_BUTTON_X);
    bool y = pressed(SDL_CONTROLLER_BUTTON_Y);
    bool plus = pressed(SDL_CONTROLLER_BUTTON_START);

    if (a || b || x || y || plus) {
        std::string buttons;
        if (a) buttons += "A";
        if (b) buttons += "B";
        if (x) buttons += "X";
        if (y) buttons += "Y";
        if (plus) buttons += "Plus";
        applog::info("input", std::string("screen=") + screenName(screen) + " button=" + buttons);
    }

    if (plus) {
        SDL_Event q;
        std::memset(&q, 0, sizeof(q));
        q.type = SDL_QUIT;
        SDL_PushEvent(&q);
        return;
    }

    int dirY = axisY();
    int stepY = 0;
    bool freshY = false;
    if (dirY != 0) {
        if (dirY != lastDirY) {
            stepY = dirY;
            freshY = true;
            holdY = kRepeatDelay;
        } else {
            holdY -= dt;
            if (holdY <= 0.0f) {
                stepY = dirY;
                holdY = kRepeatRate;
            }
        }
    }
    lastDirY = dirY;

    int dirX = axisX();
    int stepX = 0;
    bool freshX = false;
    if (dirX != 0 && dirX != lastDirX) {
        stepX = dirX;
        freshX = true;
    }
    lastDirX = dirX;
    if (freshX || freshY) {
        applog::info("input", std::string("screen=") + screenName(screen) + " direction x=" +
                                  std::to_string(freshX ? stepX : 0) + " y=" +
                                  std::to_string(freshY ? stepY : 0));
    }

    switch (screen) {
        case Screen::Boot: {
            if (manifestsState && manifestsState->done.load()) {
                {
                    std::lock_guard<std::mutex> lk(manifestsState->m);
                    for (const AddonManifest& m : manifestsState->manifests) {
                        AddonEntry e;
                        e.manifest = m;
                        e.enabled = true;
                        addons.push_back(e);
                    }
                }
                manifestsState.reset();
                screen = Screen::Home;
                if (!homeStates[homeTab]) startHomeCatalog(homeTab);
            }
            break;
        }

        case Screen::Home: {
            if (stepX != 0) {
                homeTab = 1 - homeTab;
                if (!homeStates[homeTab]) startHomeCatalog(homeTab);
            }
            std::shared_ptr<CatalogState> st = homeStates[homeTab];
            int count = 0;
            bool loading = true;
            std::string error;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                loading = st->loading;
                error = st->error;
                count = static_cast<int>(st->items.size());
            }
            if (st && !loading && !error.empty() && a) {
                homeStates[homeTab].reset();
                startHomeCatalog(homeTab);
                count = 0;
            }
            if (count > 0) {
                moveSel(homeSel[homeTab], homeScroll[homeTab], count, stepY, kRowsHome);
            } else {
                homeSel[homeTab] = 0;
                homeScroll[homeTab] = 0;
            }
            if (a && st && count > 0 && !loading && error.empty()) {
                MediaItem item;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (homeSel[homeTab] >= 0 && homeSel[homeTab] < static_cast<int>(st->items.size())) {
                        item = st->items[homeSel[homeTab]];
                    }
                }
                if (!item.id.empty()) openItem(item);
            }
            if (x) {
                std::string q;
                if (showKeyboard("Search movies and shows", q)) {
                    startSearch(q);
                    screen = Screen::Search;
                }
            }
            if (y) {
                addonsSel = 0;
                addonsScroll = 0;
                screen = Screen::Addons;
            }
            break;
        }

        case Screen::Search: {
            std::shared_ptr<SearchState> st = searchState;
            int count = 0;
            bool loading = true;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                loading = st->loading;
                count = static_cast<int>(st->items.size());
            }
            if (count > 0) {
                moveSel(searchSel, searchScroll, count, stepY, kRowsSearch);
            } else {
                searchSel = 0;
                searchScroll = 0;
            }
            if (a && st && count > 0 && !loading) {
                MediaItem item;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (searchSel >= 0 && searchSel < static_cast<int>(st->items.size())) {
                        item = st->items[searchSel];
                    }
                }
                if (!item.id.empty()) openItem(item);
            }
            if (b) screen = Screen::Home;
            break;
        }

        case Screen::Detail: {
            std::shared_ptr<DetailState> st = detailState;
            int count = 0;
            bool loading = true;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                loading = st->loading;
                count = static_cast<int>(st->episodes.size());
            }
            if (count > 0) {
                moveSel(detailSel, detailScroll, count, stepY, kRowsEpisodes);
            } else {
                detailSel = 0;
                detailScroll = 0;
            }
            if (a && st && count > 0 && !loading) {
                Episode ep;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (detailSel >= 0 && detailSel < static_cast<int>(st->episodes.size())) {
                        ep = st->episodes[detailSel];
                    }
                }
                sourcesReturn = Screen::Detail;
                screen = Screen::Sources;
                startSources("series",
                             detailItem.id + ":" + std::to_string(ep.season) + ":" + std::to_string(ep.episode),
                             detailItem.name);
            }
            if (b) screen = detailReturn;
            break;
        }

        case Screen::Addons: {
            int count = static_cast<int>(addons.size());
            if (count > 0) {
                moveSel(addonsSel, addonsScroll, count, stepY, kRowsAddons);
            } else {
                addonsSel = 0;
                addonsScroll = 0;
            }
            if (a && addonsSel >= 0 && addonsSel < count) {
                addons[addonsSel].enabled = !addons[addonsSel].enabled;
            }
            if (b) screen = Screen::Home;
            break;
        }

        case Screen::Sources: {
            std::shared_ptr<SourcesState> st = sourcesState;
            int count = 0;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                count = static_cast<int>(st->sources.size());
            }
            if (count > 0) {
                moveSel(sourcesSel, sourcesScroll, count, stepY, kRowsSources);
            } else {
                sourcesSel = 0;
                sourcesScroll = 0;
            }
            if (a && st && count > 0) {
                StreamSource src;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (sourcesSel >= 0 && sourcesSel < static_cast<int>(st->sources.size())) {
                        src = st->sources[sourcesSel];
                    }
                }
                if (!src.url.empty() && !src.isTorrent) beginPlay(src);
            }
            if (y) startSources(sourceType, sourceId, sourceTitle);
            if (b) screen = sourcesReturn;
            break;
        }

        case Screen::Player: {
            std::string err = player.lastError();
            if (!err.empty() && playerError.empty()) {
                playerError = err;
                applog::error("play", "playback failed: " + err);
            }
            if (!playerError.empty()) {
                if (b) {
                    player.stop();
                    playerError.clear();
                    screen = Screen::Sources;
                }
                break;
            }
            if (a) player.togglePause();
            if (b) {
                player.stop();
                screen = Screen::Sources;
                break;
            }
            if (stepX != 0) player.seekRelative(stepX > 0 ? 10.0 : -10.0);
            if (stepY != 0) {
                volume -= stepY * 5;
                if (volume < 0) volume = 0;
                if (volume > 100) volume = 100;
                player.setVolume(volume);
            }
            if (y) showHud = !showHud;
            if (player.isEof() && !player.isPaused()) {
                eofTimer += dt;
                if (eofTimer > 1.0f) {
                    applog::info("play", "end of file: back to sources");
                    player.stop();
                    screen = Screen::Sources;
                }
            }
            break;
        }
    }
}

// ---------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------

std::string App::Impl::fit(const std::string& s, int maxW, int size, bool bold) {
    if (maxW <= 0) return std::string();
    if (ui.textWidth(s, size, bold) <= maxW) return s;
    std::string out = s;
    while (!out.empty()) {
        out.erase(out.size() - 1);
        // Do not leave a broken UTF-8 sequence at the end.
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) out.pop_back();
        if (ui.textWidth(out + "...", size, bold) <= maxW) break;
    }
    return out + "...";
}

void App::Impl::drawHeader(const std::string& section) {
    ui.rect(0, 0, kScreenW, kHeaderH, colors::panel);
    ui.rect(0, kHeaderH - 3, kScreenW, 3, colors::accent);
    ui.text("Vidiio", 36, 18, colors::accent, 34, true);
    if (!section.empty()) ui.text(section, 170, 26, colors::text, 24, true);
}

void App::Impl::drawFooter(const std::string& hints, SDL_Color color) {
    ui.rect(0, kFooterY, kScreenW, kFooterH, colors::panel);
    ui.text(fit(hints, kScreenW - 72, 18, false), 36, kFooterY + 22, color, 18);
}

void App::Impl::drawItemRow(const MediaItem& it, bool selected, int y, bool tagType) {
    const int x = 36;
    const int w = kScreenW - 72;
    const int h = 56;
    ui.rect(x, y, w, h, selected ? colors::panelHi : colors::panel);
    if (selected) ui.rect(x, y, 6, h, colors::accent);

    std::string meta;
    if (tagType) meta += (it.type == "series" ? "[Series]" : "[Movie]");
    if (!it.releaseInfo.empty()) {
        if (!meta.empty()) meta += "  ";
        meta += it.releaseInfo;
    }
    if (!it.imdbRating.empty()) {
        if (!meta.empty()) meta += "  ";
        meta += "IMDb " + it.imdbRating;
    }
    int metaW = 0;
    if (!meta.empty()) {
        metaW = ui.textWidth(meta, 18, false);
        ui.textRight(meta, x + w - 18, y + 19, colors::textDim, 18);
    }
    int maxTitleW = w - 56 - (metaW > 0 ? metaW + 24 : 0);
    std::string title = fit(it.name, maxTitleW, 24, selected);
    ui.text(title, x + 24, y + 13, colors::text, 24, selected);
}

// ---------------------------------------------------------------------------
// Screens
// ---------------------------------------------------------------------------

void App::Impl::render() {
    if (screen == Screen::Player) {
        renderPlayer();
        return;
    }
    ui.clear();
    switch (screen) {
        case Screen::Boot: renderBoot(); break;
        case Screen::Home: renderHome(); break;
        case Screen::Search: renderSearch(); break;
        case Screen::Detail: renderDetail(); break;
        case Screen::Addons: renderAddons(); break;
        case Screen::Sources: renderSources(); break;
        default: break;
    }
}

void App::Impl::renderBoot() {
    ui.textCenter("Vidiio", kScreenW / 2, 260, colors::accent, 64, true);
    ui.textCenter("Loading addons...", kScreenW / 2, 366, colors::textDim, 24);
    drawFooter("Plus Quit");
}

void App::Impl::renderHome() {
    drawHeader("Browse");

    int tx = 36;
    for (int t = 0; t < 2; ++t) {
        const char* label = t == 0 ? "Movies" : "Series";
        bool on = (t == homeTab);
        int w = ui.textWidth(label, 26, on);
        ui.text(label, tx, 86, on ? colors::text : colors::textDim, 26, on);
        if (on) ui.rect(tx, 120, w, 3, colors::accent);
        tx += w + 44;
    }

    std::shared_ptr<CatalogState> st = homeStates[homeTab];
    if (!st) {
        ui.textCenter("Loading...", kScreenW / 2, 360, colors::textDim, 24);
        drawFooter("Plus Quit");
        return;
    }

    std::lock_guard<std::mutex> lk(st->m);
    if (st->loading) {
        ui.textCenter("Loading...", kScreenW / 2, 360, colors::textDim, 24);
        drawFooter("Plus Quit");
        return;
    }
    if (!st->error.empty()) {
        ui.textCenter(st->error, kScreenW / 2, 330, colors::warn, 24);
        ui.textCenter("Press A to try again", kScreenW / 2, 374, colors::textDim, 20);
        drawFooter("A Retry   X Search   Y Addons   Left/Right Switch Tab   Plus Quit");
        return;
    }
    if (st->items.empty()) {
        ui.textCenter("Nothing here.", kScreenW / 2, 360, colors::textDim, 24);
        drawFooter("X Search   Y Addons   Plus Quit");
        return;
    }

    int total = static_cast<int>(st->items.size());
    int sel = std::max(0, std::min(total - 1, homeSel[homeTab]));
    int scroll = homeScroll[homeTab];
    ui.textRight(std::to_string(total) + (total == 1 ? " title" : " titles"), kScreenW - 36, 90, colors::textDim, 18);
    for (int r = 0; r < kRowsHome; ++r) {
        int i = scroll + r;
        if (i >= total) break;
        drawItemRow(st->items[i], i == sel, 136 + r * 62, false);
    }
    drawFooter("A Select   X Search   Y Addons   Left/Right Switch Tab   Plus Quit");
}

void App::Impl::renderSearch() {
    drawHeader("Search");
    std::shared_ptr<SearchState> st = searchState;
    if (!st) {
        ui.textCenter("Press X on Home to search.", kScreenW / 2, 340, colors::textDim, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }

    std::lock_guard<std::mutex> lk(st->m);
    std::string line = "Results for \"" + st->query + "\"";
    ui.text(fit(line, 900, 20, false), 36, 88, colors::textDim, 20);
    if (!st->loading && !st->items.empty()) {
        size_t n = st->items.size();
        ui.textRight(std::to_string(n) + (n == 1 ? " result" : " results"), kScreenW - 36, 88, colors::textDim, 18);
    }
    if (st->loading) {
        ui.textCenter("Searching...", kScreenW / 2, 340, colors::textDim, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }
    if (st->items.empty()) {
        ui.textCenter(st->error.empty() ? "No results." : st->error, kScreenW / 2, 340, colors::warn, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }

    int total = static_cast<int>(st->items.size());
    int sel = std::max(0, std::min(total - 1, searchSel));
    int scroll = searchScroll;
    for (int r = 0; r < kRowsSearch; ++r) {
        int i = scroll + r;
        if (i >= total) break;
        drawItemRow(st->items[i], i == sel, 128 + r * 62, true);
    }
    drawFooter("A Open   B Back   Plus Quit");
}

void App::Impl::renderDetail() {
    drawHeader(fit(detailItem.name, 760, 24, true));
    if (!detailItem.releaseInfo.empty()) {
        ui.textRight(detailItem.releaseInfo, kScreenW - 36, 27, colors::textDim, 18);
    }
    ui.text("Select an episode", 36, 88, colors::textDim, 20);

    std::shared_ptr<DetailState> st = detailState;
    if (!st) {
        ui.textCenter("Loading episodes...", kScreenW / 2, 340, colors::textDim, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }

    std::lock_guard<std::mutex> lk(st->m);
    if (st->loading) {
        ui.textCenter("Loading episodes...", kScreenW / 2, 340, colors::textDim, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }
    if (st->episodes.empty()) {
        ui.textCenter(st->error.empty() ? "No episodes found." : st->error, kScreenW / 2, 340, colors::warn, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }

    int total = static_cast<int>(st->episodes.size());
    int sel = std::max(0, std::min(total - 1, detailSel));
    int scroll = detailScroll;
    for (int r = 0; r < kRowsEpisodes; ++r) {
        int i = scroll + r;
        if (i >= total) break;
        const Episode& ep = st->episodes[i];
        bool selected = (i == sel);
        int y = 124 + r * 60;
        ui.rect(36, y, kScreenW - 72, 54, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(36, y, 6, 54, colors::accent);
        char code[24];
        std::snprintf(code, sizeof(code), "S%02dE%02d", ep.season, ep.episode);
        ui.text(code, 60, y + 14, colors::accent, 20, true);
        std::string name = ep.name.empty() ? ("Episode " + std::to_string(ep.episode)) : ep.name;
        ui.text(fit(name, kScreenW - 72 - 150 - 24, 22, selected), 190, y + 12, colors::text, 22, selected);
    }
    drawFooter("A Sources   B Back   Plus Quit");
}

void App::Impl::renderAddons() {
    drawHeader("Addons");
    ui.text("Enable or disable the addons asked for streams", 36, 88, colors::textDim, 20);

    if (addons.empty()) {
        ui.textCenter("No addons loaded. Check the connection.", kScreenW / 2, 340, colors::warn, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }

    int total = static_cast<int>(addons.size());
    int sel = std::max(0, std::min(total - 1, addonsSel));
    int scroll = addonsScroll;
    for (int r = 0; r < kRowsAddons; ++r) {
        int i = scroll + r;
        if (i >= total) break;
        const AddonEntry& e = addons[i];
        bool selected = (i == sel);
        int y = 128 + r * 60;
        ui.rect(36, y, kScreenW - 72, 54, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(36, y, 6, 54, colors::accent);
        std::string name = e.manifest.name.empty() ? e.manifest.id : e.manifest.name;
        ui.text(fit(name, kScreenW - 72 - 48 - 90, 22, selected), 60, y + 12,
                e.enabled ? colors::text : colors::textDim, 22, selected);
        ui.textRight(e.enabled ? "[ON]" : "[OFF]", kScreenW - 36 - 18, y + 14,
                     e.enabled ? colors::good : colors::bad, 20, true);
    }
    drawFooter("A Toggle   B Back   Plus Quit");
}

void App::Impl::renderSources() {
    drawHeader(fit(sourceTitle, 800, 24, true));
    ui.textRight(sourceType == "series" ? "[Series]" : "[Movie]", kScreenW - 36, 27, colors::textDim, 18);

    std::shared_ptr<SourcesState> st = sourcesState;
    if (!st) {
        ui.textCenter("No sources.", kScreenW / 2, 340, colors::textDim, 24);
        drawFooter("B Back   Plus Quit");
        return;
    }

    std::lock_guard<std::mutex> lk(st->m);
    int total = static_cast<int>(st->sources.size());
    std::string info;
    if (st->stage == SourcesState::Fetching) {
        info = "Searching addons...";
        if (st->progressTotal > 0) {
            info += " " + std::to_string(st->progressDone) + "/" + std::to_string(st->progressTotal);
        }
    } else if (st->stage == SourcesState::Verifying) {
        info = "Checking sources... " + std::to_string(st->progressDone) + "/" + std::to_string(st->progressTotal);
    } else {
        int working = 0;
        for (const StreamSource& s : st->sources) {
            if (s.health.status == SourceStatus::WORKING) ++working;
        }
        info = std::to_string(total) + (total == 1 ? " source" : " sources") + " · " + std::to_string(working) +
               " working";
    }
    ui.text(info, 36, 88, colors::textDim, 20);

    if (total == 0) {
        if (st->stage == SourcesState::Done) {
            ui.textCenter("No sources found.", kScreenW / 2, 330, colors::warn, 24);
            ui.textCenter("No enabled addon answered for this title.", kScreenW / 2, 374, colors::textDim, 20);
        } else {
            ui.textCenter("Searching addons...", kScreenW / 2, 340, colors::textDim, 24);
        }
        drawFooter("B Back   Plus Quit");
        return;
    }

    int sel = std::max(0, std::min(total - 1, sourcesSel));
    int scroll = sourcesScroll;
    const int rowX = 36;
    const int rowW = kScreenW - 72;
    const int nameX = 180;
    const int nameW = rowX + rowW - 20 - nameX;

    for (int r = 0; r < kRowsSources; ++r) {
        int i = scroll + r;
        if (i >= total) break;
        const StreamSource& s = st->sources[i];
        bool selected = (i == sel);
        int y = 122 + r * 72;
        ui.rect(rowX, y, rowW, 64, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(rowX, y, 6, 64, colors::accent);

        SDL_Color badgeColor = colors::textDim;
        switch (s.health.status) {
            case SourceStatus::WORKING: badgeColor = colors::good; break;
            case SourceStatus::CHECKING: badgeColor = colors::warn; break;
            case SourceStatus::DEAD: badgeColor = colors::bad; break;
            default: badgeColor = colors::textDim; break;
        }
        ui.text(sourceStatusLabel(s.health.status), 56, y + 9, badgeColor, 18, true);

        ui.text(fit(s.serverName, nameW, 22, selected), nameX, y + 6, s.isTorrent ? colors::textDim : colors::text, 22,
                selected);

        std::string line2;
        if (!s.health.note.empty()) line2 += s.health.note;
        if (!s.sourceName.empty()) {
            if (!line2.empty()) line2 += "  ·  ";
            line2 += s.sourceName;
        }
        if (!s.quality.empty()) {
            if (!line2.empty()) line2 += "  ·  ";
            line2 += s.quality;
        }
        if (!s.size.empty()) {
            if (!line2.empty()) line2 += "  ·  ";
            line2 += s.size;
        }
        if (s.isTorrent) {
            if (!line2.empty()) line2 += "  ·  ";
            line2 += "Torrent";
        }
        ui.text(fit(line2, nameW, 18, false), nameX, y + 35, colors::textDim, 18);
    }

    if (st->sources[sel].isTorrent) {
        drawFooter("Torrents need a torrent client - not playable on Switch", colors::warn);
    } else {
        drawFooter("A Play   Y Refresh   B Back   Plus Quit");
    }
}

void App::Impl::renderPlayer() {
    ui.rect(0, 0, kScreenW, kScreenH, {0, 0, 0, 255});

    const uint8_t* px = nullptr;
    int stride = 0;
    bool ok = player.renderFrame(&px, &stride);
    if (ok && px) {
        if (!videoTex) {
            videoTex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING, kScreenW,
                                         kScreenH);
            if (videoTex) SDL_SetTextureBlendMode(videoTex, SDL_BLENDMODE_NONE);
        }
        if (videoTex) {
            SDL_UpdateTexture(videoTex, nullptr, px, stride);
            SDL_RenderCopy(renderer, videoTex, nullptr, nullptr);
        }
    } else if (playerError.empty()) {
        ui.textCenter("Loading stream...", kScreenW / 2, 340, colors::textDim, 26);
    }

    if (!playerError.empty()) {
        ui.rect(240, 270, 800, 180, colors::panel);
        ui.rect(240, 270, 800, 4, colors::accent);
        ui.textCenter("Playback failed", kScreenW / 2, 292, colors::bad, 26, true);
        ui.textCenter(fit(playerError, 740, 20, false), kScreenW / 2, 338, colors::text, 20);
        ui.textCenter("Press B to go back", kScreenW / 2, 398, colors::textDim, 18);
        return;
    }

    bool paused = player.isPaused();
    if (showHud || paused) {
        ui.rect(0, 0, kScreenW, 70, {16, 18, 24, 255});
        ui.text(fit(playerTitle, 860, 24, true), 36, 20, colors::text, 24, true);
        ui.textRight(fit(playerSub, 320, 18, false), kScreenW - 36, 24, colors::textDim, 18);

        ui.rect(0, kFooterY, kScreenW, kFooterH, colors::panel);
        std::string times = fmtTime(player.position()) + " / " + fmtTime(player.duration());
        ui.text(times, 36, kFooterY + 20, colors::text, 22, true);
        std::string hints = "A Pause   B Stop   Left/Right Seek 10s   Up/Down Volume " + std::to_string(volume) +
                            "   Y HUD";
        ui.textRight(fit(hints, 760, 18, false), kScreenW - 36, kFooterY + 23, colors::textDim, 18);
    }

    if (paused) {
        ui.rect(kScreenW / 2 - 130, 330, 260, 64, colors::panel);
        ui.rect(kScreenW / 2 - 130, 330, 260, 4, colors::accent);
        ui.textCenter("Paused", kScreenW / 2, 348, colors::text, 28, true);
    }

    if (player.isEof() && !paused) {
        ui.textCenter("Ended - returning to sources...", kScreenW / 2, 86, colors::warn, 22);
    }
}

// ---------------------------------------------------------------------------
// App
// ---------------------------------------------------------------------------

App::App(SDL_Renderer* renderer, SDL_Window* window) : impl_(new Impl()) {
    impl_->renderer = renderer;
    impl_->window = window;
}

App::~App() {
    shutdown();
    delete impl_;
    impl_ = nullptr;
}

bool App::init() {
    return impl_ ? impl_->init() : false;
}

void App::handleEvent(const SDL_Event& ev) {
    if (impl_) impl_->handleEvent(ev);
}

void App::update(float dt) {
    if (impl_) impl_->update(dt);
}

void App::render() {
    if (impl_) impl_->render();
}

void App::shutdown() {
    if (!impl_ || impl_->shutDown) return;
    impl_->shutDown = true;
    impl_->shutdown();
}
