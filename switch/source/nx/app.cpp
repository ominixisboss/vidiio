// Vidiio for Nintendo Switch: screens, input, background jobs and drawing.

#include "app.h"

#include "download_engine.h"
#include "keyboard.h"
#include "player.h"
#include "posters.h"
#include "torrentstream.h"
#include "ui.h"

#include "core/addons.h"
#include "core/anilist.h"
#include "core/cinemeta.h"
#include "core/curl_http.h"
#include "core/downloads.h"
#include "core/log.h"
#include "core/progress.h"
#include "core/strutil.h"
#include "core/subtitles.h"
#include "core/upnext.h"
#include "core/verifier.h"

#include <SDL2/SDL.h>
#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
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
constexpr int kRowsBrowse = 8;
constexpr int kRowsAnime = 8;
constexpr int kRowsSearch = 7;
constexpr int kRowsEpisodes = 7;
constexpr int kRowsLibrary = 6;
constexpr int kRowsDownloads = 8;
constexpr int kRowsAddons = 8;
constexpr int kRowsSources = 7;

constexpr const char* kProgressPath = "sdmc:/switch/vidiio_progress.json";

constexpr float kRepeatDelay = 0.35f;
constexpr float kRepeatRate = 0.09f;

enum class Screen {
    Boot, Home, Movies, TvShows, Anime, Search, Library, Downloads, Addons, Settings, Detail, Sources, Player
};

// Top-level sections in the header tab strip (same order as the Android phone bottom bar).
struct TabDef {
    Screen screen;
    const char* label;
};
const TabDef kTabs[] = {
    {Screen::Home, "Home"},   {Screen::Movies, "Movies"}, {Screen::TvShows, "TV Shows"},
    {Screen::Anime, "Anime"}, {Screen::Search, "Search"}, {Screen::Library, "Library"},
};
constexpr int kTabCount = static_cast<int>(sizeof(kTabs) / sizeof(kTabs[0]));

bool isSection(Screen s) {
    for (int i = 0; i < kTabCount; ++i) {
        if (kTabs[i].screen == s) return true;
    }
    return false;
}

// One catalogue tab of the Movies or TV Shows sections (Cinemeta).
struct BrowseTab {
    const char* label;
    const char* catalogId;  // "top" or "year"
    const char* genre;      // genre name, or the year for the "year" catalogue ("" = none)
};

const BrowseTab kMovieTabs[] = {
    {"Popular", "top", ""},        {"New Releases", "year", "2026"}, {"2025", "year", "2025"},
    {"Action", "top", "Action"},   {"Adventure", "top", "Adventure"}, {"Animation", "top", "Animation"},
    {"Comedy", "top", "Comedy"},   {"Crime", "top", "Crime"},         {"Drama", "top", "Drama"},
    {"Fantasy", "top", "Fantasy"}, {"Horror", "top", "Horror"},       {"Mystery", "top", "Mystery"},
    {"Romance", "top", "Romance"}, {"Sci-Fi", "top", "Sci-Fi"},       {"Thriller", "top", "Thriller"},
};
constexpr int kMovieTabCount = static_cast<int>(sizeof(kMovieTabs) / sizeof(kMovieTabs[0]));

const BrowseTab kSeriesTabs[] = {
    {"Popular", "top", ""},        {"New Releases", "year", "2026"}, {"2025", "year", "2025"},
    {"Action", "top", "Action"},   {"Animation", "top", "Animation"}, {"Comedy", "top", "Comedy"},
    {"Crime", "top", "Crime"},     {"Drama", "top", "Drama"},         {"Fantasy", "top", "Fantasy"},
    {"Horror", "top", "Horror"},   {"Mystery", "top", "Mystery"},     {"Reality-TV", "top", "Reality-TV"},
    {"Romance", "top", "Romance"}, {"Sci-Fi", "top", "Sci-Fi"},       {"Thriller", "top", "Thriller"},
};
constexpr int kSeriesTabCount = static_cast<int>(sizeof(kSeriesTabs) / sizeof(kSeriesTabs[0]));

// Anime section tabs: AniList sections first, then popular genres (like the Android genre chips).
struct AnimeTab {
    const char* label;
    AnimeSection section;  // used when genre is null
    const char* genre;     // non-null: fetchAnimeGenre
};

const AnimeTab kAnimeTabs[] = {
    {"Trending", AnimeSection::Trending, nullptr},      {"Popular", AnimeSection::Popular, nullptr},
    {"Top Rated", AnimeSection::TopRated, nullptr},     {"This Season", AnimeSection::ThisSeason, nullptr},
    {"Next Season", AnimeSection::NextSeason, nullptr}, {"Airing", AnimeSection::Airing, nullptr},
    {"Action", AnimeSection::Trending, "Action"},       {"Romance", AnimeSection::Trending, "Romance"},
    {"Comedy", AnimeSection::Trending, "Comedy"},      {"Fantasy", AnimeSection::Trending, "Fantasy"},
    {"Drama", AnimeSection::Trending, "Drama"},        {"Sci-Fi", AnimeSection::Trending, "Sci-Fi"},
};
constexpr int kAnimeTabCount = static_cast<int>(sizeof(kAnimeTabs) / sizeof(kAnimeTabs[0]));

constexpr int kSearchFilterCount = 4;
const char* const kSearchFilters[kSearchFilterCount] = {"All", "Movies", "TV Shows", "Anime"};

// In-app on-screen keyboard (used when the system keyboard applet cannot open).
constexpr int kOskLetterRows = 3;
const char* const kOskRows[kOskLetterRows] = {"ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "0123456789 -."};
constexpr int kOskActionCount = 5;
const char* const kOskActions[kOskActionCount] = {"Space", "Backspace", "Clear", "Search", "Cancel"};

int oskRowLen(int row) {
    if (row >= 0 && row < kOskLetterRows) return static_cast<int>(std::strlen(kOskRows[row]));
    return kOskActionCount;
}

struct ManifestsState {
    std::mutex m;
    std::vector<AddonManifest> manifests;
    std::atomic<bool> done{false};
};

struct BrowseState {
    std::mutex m;
    bool loading = true;
    std::string error;
    std::vector<MediaItem> items;
};

struct AnimeState {
    std::mutex m;
    bool loading = true;
    std::string error;
    std::vector<AnimeItem> items;
};

struct SearchResult {
    bool anime = false;
    MediaItem item;
    AnimeItem ani;
};

struct SearchState {
    std::mutex m;
    bool loading = true;
    std::string query;
    std::string error;
    std::vector<SearchResult> results;
};

// Result of matching an AniList title to a Cinemeta entry (worker thread -> UI thread).
struct ResolveState {
    std::mutex m;
    std::atomic<bool> done{false};
    bool ok = false;
    MediaItem item;
    std::string title;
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

struct SubtitleState {
    std::mutex m;
    bool done = false;
    bool applied = false;  // UI thread: the first track was auto-selected
    std::vector<SubtitleTrack> tracks;
};

// One subtitle file download (handled on a worker thread, then given to mpv as a local file).
struct SubtitleDownload {
    std::mutex m;
    bool done = false;
    bool ok = false;
    std::string path;
    std::string error;
};

// File extension for the downloaded subtitle, taken from the URL path (.srt, .vtt, ...).
std::string subtitleFileExt(const std::string& url) {
    std::string path = url;
    const size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos) path = path.substr(0, cut);
    const size_t dot = path.rfind('.');
    if (dot != std::string::npos) {
        std::string ext = path.substr(dot);
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext == ".srt" || ext == ".vtt" || ext == ".ass" || ext == ".ssa" || ext == ".sub") return ext;
    }
    return ".srt";
}

long long nowEpoch() {
    return static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(
                                      std::chrono::system_clock::now().time_since_epoch())
                                      .count());
}

// "tt0944947:1:2" -> seriesId "tt0944947", season 1, episode 2. False for movie keys.
bool parseEpisodeKey(const std::string& key, std::string& seriesId, int& season, int& episode) {
    const size_t c1 = key.find(':');
    if (c1 == std::string::npos) return false;
    const size_t c2 = key.find(':', c1 + 1);
    if (c2 == std::string::npos) return false;
    seriesId = key.substr(0, c1);
    season = std::atoi(key.substr(c1 + 1, c2 - c1 - 1).c_str());
    episode = std::atoi(key.substr(c2 + 1).c_str());
    return !seriesId.empty() && episode > 0;
}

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
        case Screen::Movies: return "Movies";
        case Screen::TvShows: return "TvShows";
        case Screen::Anime: return "Anime";
        case Screen::Search: return "Search";
        case Screen::Library: return "Library";
        case Screen::Downloads: return "Downloads";
        case Screen::Addons: return "Addons";
        case Screen::Settings: return "Settings";
        case Screen::Detail: return "Detail";
        case Screen::Sources: return "Sources";
        case Screen::Player: return "Player";
    }
    return "?";
}

// AniList item shown with the same row style as Cinemeta items.
std::string animeTitle(const AnimeItem& a) {
    return a.title.empty() ? (a.romaji.empty() ? std::string("Untitled") : a.romaji) : a.title;
}

MediaItem animeAsRow(const AnimeItem& a) {
    MediaItem it;
    it.id = std::to_string(a.id);
    it.type = "anime";
    it.name = animeTitle(a);
    it.poster = a.poster;
    it.releaseInfo = anilistDisplayMeta(a);
    return it;
}

}  // namespace

struct App::Impl {
    SDL_Renderer* renderer = nullptr;
    SDL_Window* window = nullptr;

    CurlHttpClient http;
    Ui ui;
    Player player;
    PosterCache posters;
    ProgressStore progress;
    bool progressDirty = false;
    SDL_Texture* videoTex = nullptr;
    int videoTexW = 0;
    int videoTexH = 0;
    bool playerReady = false;
    bool shutDown = false;
    bool appletMode = false;  // launched from the Album (applet mode): no audio, less RAM

    // Controller
    SDL_GameController* pad = nullptr;
    bool padWarned = false;
    std::array<bool, 32> prevBtn{};
    SDL_GameController* rawPad = nullptr;  // pad whose raw joystick buttons were last logged
    std::array<bool, 16> prevRawBtn{};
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

    // Top-level sections: Movies (kind 0) and TV Shows (kind 1), one cached list per tab.
    std::shared_ptr<BrowseState> browseStates[2][32];
    int browseTab[2] = {0, 0};
    int browseSel[2] = {0, 0};
    int browseScroll[2] = {0, 0};
    std::shared_ptr<AnimeState> animeStates[16];
    int animeTab = 0;
    int animeSel = 0;
    int animeScroll = 0;

    // Home: Continue Watching from the watch-progress store.
    int continueSel = 0;
    int continueScroll = 0;

    // Anime -> Cinemeta matching runs in a worker thread.
    std::shared_ptr<ResolveState> resolveState;
    bool resolvingAnime = false;

    // Search
    std::shared_ptr<SearchState> searchState;
    std::string searchQuery;
    int searchFilter = 0;  // 0 All, 1 Movies, 2 TV Shows, 3 Anime
    int searchSel = 0;
    int searchScroll = 0;
    bool searchAutoOpened = false;

    // In-app on-screen keyboard: fallback when the system keyboard (swkbd) cannot open.
    bool oskOpen = false;
    std::string oskTitle;
    std::string oskText;
    int oskRow = 0;
    int oskCol = 0;

    // Library hub, Downloads, Settings
    int librarySel = 0;
    int libraryScroll = 0;
    std::vector<DownloadEntry> dlEntries;
    float dlRefreshTimer = 0.0f;
    int dlSel = 0;
    int dlScroll = 0;

    MediaItem detailItem;
    std::shared_ptr<DetailState> detailState;
    int detailSel = 0;
    int detailScroll = 0;

    int addonsSel = 0;
    int addonsScroll = 0;

    std::string sourceType;
    std::string sourceId;
    std::string sourceTitle;
    int sourceSeason = 0;
    int sourceEpisode = 0;
    std::vector<Episode> sourceEpisodes;  // episode list of the series (for Up Next / auto-next)
    bool autoPlayNextSource = false;      // play the first direct source once sources are ready
    std::shared_ptr<SourcesState> sourcesState;
    int sourcesSel = 0;
    int sourcesScroll = 0;

    std::string playerTitle;
    std::string playerSub;
    std::string playerError;
    int volume = 100;
    bool showHud = true;
    float eofTimer = 0.0f;
    Screen playerReturn = Screen::Sources;

    // Torrent streaming: TorrentStream -> local HTTP Range server -> mpv
    bool torrentActive = false;
    bool torrentLoaded = false;
    int torrentDrawStage = 0;
    int torrentReturnCount = 0;
    int playerUpdateCount = 0;

    // Input
    float inputLockTimer = 0.0f;  // ignore buttons right after the on-screen keyboard closes

    // Watch progress / continue watching
    std::string playKey;    // progress key of the loaded stream (movie id or series:season:episode)
    std::string playTitle;  // title saved with the progress entry
    float progressTick = 0.0f;
    float progressSaveTick = 0.0f;

    // Subtitles of the current stream
    std::shared_ptr<SubtitleState> subtitleState;
    std::vector<SubtitleTrack> subtitleTracks;  // UI copy for the picker
    int subtitleIndex = -1;                     // -1 = off, else index into subtitleTracks
    std::string subtitleLabel;                  // text for the HUD
    int subtitleApplyAttempts = 0;              // auto-select retries before the file is ready
    bool subMenuOpen = false;                   // subtitle picker overlay
    int subMenuSel = 0;                         // 0 = Off, i + 1 = subtitleTracks[i]
    int subMenuScroll = 0;
    std::shared_ptr<SubtitleDownload> subDownload;  // subtitle file download in flight
    int subtitlePending = -2;                       // track index being downloaded, -2 = none
    int subSlotFlip = 0;                            // alternates a/b so a loaded file is not overwritten

    // Up Next and Skip Intro
    upnext::UpNextState upNext;
    bool upNextStarted = false;
    upnext::SkipIntroState skipIntro;
    bool audioWarnLogged = false;
    std::string hudNotice;
    float hudNoticeTimer = 0.0f;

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
    void startBrowse(int kind, int tab);
    void startAnime(int tab);
    bool browseReady(int kind, int tab) const;
    bool animeReady(int tab) const;
    void ensureSection(Screen s);
    void enterSection(int idx);
    void openSearchKeyboard();
    void handleSearchResult(const SearchResult& r);
    void startResolveAnime(const AnimeItem& item);
    void startSearch(const std::string& query);
    void startEpisodes(const std::string& id);
    void startSources(const std::string& type, const std::string& id, const std::string& title,
                      int season = 0, int episode = 0,
                      const std::string& episodeName = std::string());

    // Actions
    void openItem(const MediaItem& item);
    void beginPlay(const StreamSource& src);
    void beginPlayTorrent(const StreamSource& src);
    void beginPlayLocal(const std::string& path, const std::string& title);
    void stopTorrent();
    void refreshDownloads();
    void startSubtitles();
    bool applySubtitle(int index);
    bool applySubtitleFile(int index, const std::string& path);
    void syncSourceEpisodes();
    void saveProgressNow(bool fromPlayer);
    bool computeNextEpisode(int& season, int& episode, std::string& name) const;
    void goToNextEpisode();

    // Input helpers
    void openPad();
    bool pressed(SDL_GameControllerButton b);
    int axisY();
    int axisX();
    void moveSel(int& sel, int& scroll, int count, int delta, int visible);

    // Drawing helpers
    std::string fit(const std::string& s, int maxW, int size, bool bold = false);
    int activeTabIndex() const;
    void drawHeader();
    void drawFooter(const std::string& hints, SDL_Color color = colors::textDim);
    void drawItemRow(const MediaItem& it, bool selected, int y, bool tagType);
    void drawTabStrip(const std::vector<std::string>& labels, int active, int y, int size = 22);

    void renderBoot();
    void renderHome();
    void renderBrowse(int kind);
    void renderAnime();
    void renderLibrary();
    void renderDownloads();
    void renderSettings();
    void renderSearch();
    void renderDetail();
    void renderAddons();
    void renderSources();
    void renderOsk();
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
    posters.init(renderer);

    // Applet mode (Album icon) has no audio service and much less memory than application
    // mode. Playback needs application mode: hold R on a game in the Home Menu.
    const AppletType appletType = appletGetAppletType();
    appletMode = appletType != AppletType_Application && appletType != AppletType_SystemApplication;
    if (appletMode) {
        applog::warn("app", "applet mode (Album): no audio and slow video; quit and hold R on a "
                            "game to open Home Menu in full mode");
    }

    progress.load(kProgressPath);
    vidiio::downloads::init();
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
    saveProgressNow(true);
    stopTorrent();
    joinAll();
    vidiio::downloads::shutdown();
    posters.shutdown();
    if (videoTex) {
        SDL_DestroyTexture(videoTex);
        videoTex = nullptr;
    }
    videoTexW = 0;
    videoTexH = 0;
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

void App::Impl::startBrowse(int kind, int tab) {
    if (kind < 0 || kind > 1) return;
    const BrowseTab* tabs = kind == 0 ? kMovieTabs : kSeriesTabs;
    const int count = kind == 0 ? kMovieTabCount : kSeriesTabCount;
    if (tab < 0 || tab >= count || tab >= 32) return;
    std::shared_ptr<BrowseState> state = std::make_shared<BrowseState>();
    browseStates[kind][tab] = state;
    browseSel[kind] = 0;
    browseScroll[kind] = 0;
    const std::string type = kind == 0 ? "movie" : "series";
    const std::string catalogId = tabs[tab].catalogId;
    const std::string genre = tabs[tab].genre;
    const std::string label = tabs[tab].label;
    launch([this, state, type, catalogId, genre, label]() {
        std::vector<MediaItem> items = genre.empty()
                                           ? fetchCatalog(http, type, catalogId)
                                           : fetchCatalogGenre(http, type, catalogId, genre);
        std::lock_guard<std::mutex> lk(state->m);
        state->items = std::move(items);
        if (state->items.empty()) {
            state->error = "Could not load this list.";
            applog::warn("app", type + " catalog \"" + label + "\" failed: no items");
        } else {
            applog::info("app", type + " catalog \"" + label + "\": " +
                                     std::to_string(state->items.size()) + " items");
        }
        state->loading = false;
    });
}

bool App::Impl::browseReady(int kind, int tab) const {
    return kind >= 0 && kind < 2 && tab >= 0 && tab < 32 && browseStates[kind][tab] != nullptr;
}

void App::Impl::startAnime(int tab) {
    if (tab < 0 || tab >= kAnimeTabCount || tab >= 16) return;
    std::shared_ptr<AnimeState> state = std::make_shared<AnimeState>();
    animeStates[tab] = state;
    animeSel = 0;
    animeScroll = 0;
    const AnimeTab& spec = kAnimeTabs[tab];
    const std::string label = spec.label;
    const AnimeSection section = spec.section;
    const std::string genre = spec.genre ? spec.genre : "";
    launch([this, state, section, genre, label]() {
        std::vector<AnimeItem> items = genre.empty() ? fetchAnimeList(http, section)
                                                     : fetchAnimeGenre(http, genre);
        std::lock_guard<std::mutex> lk(state->m);
        state->items = std::move(items);
        if (state->items.empty()) {
            state->error = "Could not load anime. Check the connection and try again.";
            applog::warn("app", "anime \"" + label + "\" failed: no items");
        } else {
            applog::info("app", "anime \"" + label + "\": " +
                                     std::to_string(state->items.size()) + " items");
        }
        state->loading = false;
    });
}

bool App::Impl::animeReady(int tab) const {
    return tab >= 0 && tab < 16 && animeStates[tab] != nullptr;
}

void App::Impl::ensureSection(Screen s) {
    if (s == Screen::Movies || s == Screen::TvShows) {
        const int kind = s == Screen::Movies ? 0 : 1;
        if (!browseReady(kind, browseTab[kind])) startBrowse(kind, browseTab[kind]);
    } else if (s == Screen::Anime) {
        if (!animeReady(animeTab)) startAnime(animeTab);
    }
}

void App::Impl::openSearchKeyboard() {
    searchAutoOpened = true;
    std::string q;
    const bool ok = showKeyboard("Movies, TV shows, anime...", q, searchQuery);
    if (ok) {
        searchQuery = q;
        searchFilter = 0;
        searchSel = 0;
        searchScroll = 0;
        startSearch(q);
        screen = Screen::Search;
        return;
    }
    // The system keyboard did not open (it can fail in applet mode or in an emulator):
    // fall back to the in-app on-screen keyboard so Search always works.
    oskOpen = true;
    oskTitle = "Search";
    oskText = searchQuery.size() > 60 ? searchQuery.substr(0, 60) : searchQuery;
    oskRow = 0;
    oskCol = 0;
    applog::info("input", "using the in-app on-screen keyboard");
}

void App::Impl::enterSection(int idx) {
    if (idx < 0 || idx >= kTabCount) return;
    screen = kTabs[idx].screen;
    ensureSection(screen);
    if (screen == Screen::Search) {
        if (!searchState && !searchAutoOpened) openSearchKeyboard();
    } else {
        searchAutoOpened = false;  // coming back to Search opens the keyboard again
    }
}

void App::Impl::handleSearchResult(const SearchResult& r) {
    if (r.anime) {
        startResolveAnime(r.ani);
    } else if (!r.item.id.empty()) {
        openItem(r.item);
    }
}

void App::Impl::startResolveAnime(const AnimeItem& item) {
    if (resolvingAnime) return;
    auto st = std::make_shared<ResolveState>();
    st->title = animeTitle(item);
    resolveState = st;
    resolvingAnime = true;
    applog::info("anime", "resolve: \"" + st->title + "\" (AniList " + std::to_string(item.id) + ")");
    launch([this, st, item]() {
        MediaItem out;
        const bool ok = resolveAnime(http, item, out);
        {
            std::lock_guard<std::mutex> lk(st->m);
            st->ok = ok;
            st->item = out;
        }
        applog::info("anime", std::string("resolve ") + (ok ? "ok: \"" : "failed: \"") + st->title +
                                  (ok ? "\" -> " + out.type + " " + out.id + " \"" + out.name + "\"" : "\""));
        st->done.store(true);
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
        std::vector<SearchResult> results;
        std::vector<MediaItem> movies = fetchCatalog(http, "movie", "top", query);
        const size_t movieCount = movies.size();
        for (MediaItem& m : movies) {
            SearchResult r;
            r.item = std::move(m);
            results.push_back(std::move(r));
        }
        std::vector<MediaItem> series = fetchCatalog(http, "series", "top", query);
        const size_t seriesCount = series.size();
        for (MediaItem& m : series) {
            SearchResult r;
            r.item = std::move(m);
            results.push_back(std::move(r));
        }
        std::vector<AnimeItem> anime = searchAnime(http, query);
        const size_t animeCount = anime.size();
        for (AnimeItem& a : anime) {
            SearchResult r;
            r.anime = true;
            r.ani = std::move(a);
            results.push_back(std::move(r));
        }
        std::lock_guard<std::mutex> lk(state->m);
        state->results = std::move(results);
        if (state->results.empty()) state->error = "No results for \"" + query + "\".";
        applog::info("app", "search results: " + std::to_string(movieCount) + " movies, " +
                                 std::to_string(seriesCount) + " series, " +
                                 std::to_string(animeCount) + " anime");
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

void App::Impl::startSources(const std::string& type, const std::string& id, const std::string& title,
                             int season, int episode, const std::string& episodeName) {
    sourceType = type;
    sourceId = id;
    sourceTitle = title;
    sourceSeason = season;
    sourceEpisode = episode;
    // Episode list for Up Next: use the Detail screen's list when it belongs to this series.
    // A series opened from Continue Watching fetches its list in the background and
    // syncSourceEpisodes() picks it up when it arrives.
    sourceEpisodes.clear();
    if (type == "series" && detailState && !detailItem.id.empty() &&
        id.compare(0, detailItem.id.size() + 1, detailItem.id + ":") == 0) {
        std::lock_guard<std::mutex> lk(detailState->m);
        if (!detailState->loading) sourceEpisodes = detailState->episodes;
    }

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
    std::string requestLabel = title;
    if (type == "series" && episode > 0) {
        requestLabel += " " + upnext::seasonEpisodeCode(season, episode);
        if (!episodeName.empty()) requestLabel += " - " + episodeName;
    }
    applog::info("sources", "request: " + type + " " + id + " \"" + requestLabel + "\" | enabled addons (" +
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
    stopTorrent();
    playerReturn = Screen::Sources;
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
    hudNotice.clear();
    hudNoticeTimer = 0.0f;
    playKey = sourceId;
    playTitle = sourceTitle;
    progressTick = 0.0f;
    progressSaveTick = 0.0f;
    audioWarnLogged = false;
    subtitleApplyAttempts = 0;
    subMenuOpen = false;
    subDownload.reset();
    subtitlePending = -2;

    // Resume where the viewer stopped (Android: 30 s minimum, not near the end).
    const double resume = progress.resumePosition(playKey);
    if (resume > 0.0) {
        hudNotice = "Resumed at " + fmtTime(resume);
        hudNoticeTimer = 4.0f;
    }
    if (!player.load(src.url, src.headers, resume)) {
        playerError = "Could not start playback.";
        applog::error("play", "loadfile failed");
    }

    // Up Next / Skip Intro / subtitles start fresh for each stream.
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    startSubtitles();
    screen = Screen::Player;
}

void App::Impl::stopTorrent() {
    if (!torrentActive && !torrentLoaded) return;
    TorrentStream::instance().stop();
    torrentActive = false;
    torrentLoaded = false;
    applog::info("torrent", "stream stopped");
}

void App::Impl::refreshDownloads() {
    dlEntries = vidiio::downloads::snapshot();
}

void App::Impl::beginPlayTorrent(const StreamSource& src) {
    applog::info("play", "start torrent: " + src.serverName + " | addon=" + src.sourceName +
                             " | quality=" + src.quality + " | seeders=" + std::to_string(src.seeders));
    stopTorrent();
    playerReturn = Screen::Sources;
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
    player.stop();
    playerTitle = src.serverName;
    playerSub = src.sourceName.empty() ? std::string("Torrent") : "Torrent · " + src.sourceName;
    if (!src.quality.empty()) playerSub += " · " + src.quality;
    showHud = true;
    eofTimer = 0.0f;
    hudNotice.clear();
    hudNoticeTimer = 0.0f;
    playKey = sourceId;
    playTitle = sourceTitle;
    progressTick = 0.0f;
    progressSaveTick = 0.0f;
    audioWarnLogged = false;
    subtitleApplyAttempts = 0;
    subMenuOpen = false;
    subDownload.reset();
    subtitlePending = -2;
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    startSubtitles();
    std::string err;
    if (!TorrentStream::instance().start(src.url, err)) {
        playerError = "Torrent failed: " + (err.empty() ? std::string("could not start") : err);
        applog::error("play", "torrent start failed: " + err);
        screen = Screen::Player;
        return;
    }
    torrentActive = true;
    torrentLoaded = false;
    torrentDrawStage = 0;
    torrentReturnCount = 0;
    playerUpdateCount = 0;
    hudNotice = "Connecting to torrent peers...";
    hudNoticeTimer = 6.0f;
    applog::info("play", "torrent engine started; showing the player screen");
    screen = Screen::Player;
}

void App::Impl::beginPlayLocal(const std::string& path, const std::string& title) {
    applog::info("play", "start local file: " + path);
    stopTorrent();
    playerReturn = Screen::Downloads;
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
    sourceType.clear();
    sourceId.clear();
    sourceTitle = title;
    sourceSeason = 0;
    sourceEpisode = 0;
    sourceEpisodes.clear();
    playerTitle = title;
    playerSub = "Downloaded";
    showHud = true;
    eofTimer = 0.0f;
    hudNotice.clear();
    hudNoticeTimer = 0.0f;
    playKey.clear();
    playTitle.clear();
    progressTick = 0.0f;
    progressSaveTick = 0.0f;
    audioWarnLogged = false;
    subtitleApplyAttempts = 0;
    subMenuOpen = false;
    subtitleState.reset();
    subtitleTracks.clear();
    subtitleIndex = -1;
    subtitleLabel.clear();
    subDownload.reset();
    subtitlePending = -2;
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    if (!player.load(path, {}, 0.0)) {
        playerError = "Could not open the downloaded file.";
        applog::error("play", "local load failed: " + path);
    }
    screen = Screen::Player;
}

void App::Impl::startSubtitles() {
    subtitleTracks.clear();
    subtitleIndex = -1;
    subtitleLabel.clear();
    subMenuOpen = false;
    subtitleApplyAttempts = 0;
    subDownload.reset();
    subtitlePending = -2;
    std::shared_ptr<SubtitleState> st = std::make_shared<SubtitleState>();
    subtitleState = st;

    std::vector<AddonManifest> enabled;
    for (const AddonEntry& e : addons) {
        if (e.enabled) enabled.push_back(e.manifest);
    }
    const std::string type = sourceType;
    const std::string id = sourceId;
    launch([this, st, enabled, type, id]() {
        std::vector<SubtitleTrack> tracks = fetchSubtitles(http, enabled, type, id);
        std::lock_guard<std::mutex> lk(st->m);
        st->tracks = std::move(tracks);
        st->done = true;
    });
}

bool App::Impl::applySubtitle(int index) {
    if (index < 0 || index >= static_cast<int>(subtitleTracks.size())) {
        // Off: drop any download in flight and turn subtitles off.
        subDownload.reset();
        subtitlePending = -2;
        subtitleIndex = -1;
        subtitleLabel = "Off";
        player.disableSubtitles();
        return true;
    }
    // Subtitle hosts often reject mpv's own file downloader (TLS alert from the peer), so
    // fetch the file with libcurl (same client the addons use) and hand mpv a local file.
    const SubtitleTrack track = subtitleTracks[static_cast<size_t>(index)];
    const std::string label = formatSubtitleLabel(track);
    subtitlePending = index;
    subtitleLabel = "Loading " + label;
    auto dl = std::make_shared<SubtitleDownload>();
    subDownload = dl;
    subSlotFlip = 1 - subSlotFlip;
    const std::string path =
        std::string("sdmc:/switch/vidiio_sub_") + (subSlotFlip ? "b" : "a") + subtitleFileExt(track.url);
    launch([this, dl, track, path, label]() {
        const HttpResponse r = http.get(track.url, {}, 15000, 4 * 1024 * 1024);
        bool ok = false;
        std::string error;
        if (r.code >= 200 && r.code < 300 && !r.body.empty()) {
            std::FILE* f = std::fopen(path.c_str(), "wb");
            if (f) {
                const size_t written = std::fwrite(r.body.data(), 1, r.body.size(), f);
                std::fclose(f);
                ok = (written == r.body.size());
                if (!ok) error = "short write";
            } else {
                error = "could not write the subtitle file";
            }
        } else {
            error = describeHttp(r);
        }
        applog::info("subtitles", std::string("download ") + (ok ? "ok: " : "failed: ") + label +
                                     (ok ? std::string() : " (" + error + ")"));
        std::lock_guard<std::mutex> lk(dl->m);
        dl->ok = ok;
        dl->path = path;
        dl->error = error;
        dl->done = true;
    });
    return true;
}

bool App::Impl::applySubtitleFile(int index, const std::string& path) {
    if (index < 0 || index >= static_cast<int>(subtitleTracks.size())) return false;
    const SubtitleTrack& t = subtitleTracks[static_cast<size_t>(index)];
    const std::string label = formatSubtitleLabel(t);
    subtitleIndex = index;
    if (!player.addSubtitle(path, label, subtitleLanguageName(t.lang))) {
        subtitleLabel = "Unavailable";
        return false;
    }
    subtitleLabel = label;
    return true;
}

void App::Impl::syncSourceEpisodes() {
    if (sourceType != "series" || !sourceEpisodes.empty() || !detailState || detailItem.id.empty()) return;
    const std::string seriesId = sourceId.substr(0, sourceId.find(':'));
    if (seriesId.empty() || detailItem.id != seriesId) return;
    std::lock_guard<std::mutex> lk(detailState->m);
    if (!detailState->loading && !detailState->episodes.empty()) sourceEpisodes = detailState->episodes;
}

void App::Impl::saveProgressNow(bool fromPlayer) {
    if (fromPlayer && !playKey.empty() && playerReady) {
        const double pos = player.position();
        const double dur = player.duration();
        if (pos > 0.0 && dur > 0.0) {
            progress.update(playKey, playTitle, pos, dur, nowEpoch());
            progressDirty = true;
        }
    }
    if (progressDirty) {
        if (progress.save(kProgressPath)) progressDirty = false;
    }
}

bool App::Impl::computeNextEpisode(int& season, int& episode, std::string& name) const {
    if (sourceType != "series" || sourceEpisodes.empty()) return false;
    const Episode* next = upnext::nextEpisode(sourceEpisodes, sourceSeason, sourceEpisode);
    if (!next) return false;
    season = next->season;
    episode = next->episode;
    name = next->name;
    return true;
}

void App::Impl::goToNextEpisode() {
    int ns = 0, ne = 0;
    std::string name;
    if (!computeNextEpisode(ns, ne, name)) return;
    const std::string seriesId = sourceId.substr(0, sourceId.find(':'));
    if (seriesId.empty()) return;
    const std::string nextId = ProgressStore::episodeKey(seriesId, ns, ne);
    applog::info("play", "next episode: " + upnext::seasonEpisodeCode(ns, ne) +
                             (name.empty() ? std::string() : " \"" + name + "\""));
    saveProgressNow(true);
    stopTorrent();
    player.stop();
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    autoPlayNextSource = true;
    playerReturn = Screen::Sources;
    startSources("series", nextId, sourceTitle, ns, ne, name);
    screen = Screen::Sources;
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
    syncSourceEpisodes();

    if (pad && !SDL_GameControllerGetAttached(pad)) {
        SDL_GameControllerClose(pad);
        pad = nullptr;
        prevBtn.fill(false);
    }
    if (!pad) openPad();

    // Raw joystick buttons 0..3 (logged on press): on a Switch pad raw 0 = A (right), 1 = B
    // (bottom), 2 = X (top), 3 = Y (left). Helps check the mapping on real hardware.
    if (rawPad != pad) {
        rawPad = pad;
        prevRawBtn.fill(false);
    }
    if (pad) {
        SDL_Joystick* js = SDL_GameControllerGetJoystick(pad);
        for (int i = 0; js && i < 16; ++i) {
            const bool down = SDL_JoystickGetButton(js, i) != 0;
            if (down != prevRawBtn[static_cast<size_t>(i)]) {
                prevRawBtn[static_cast<size_t>(i)] = down;
                if (down) applog::info("input", "raw joystick button " + std::to_string(i) + " pressed");
            }
        }
    }

    // SDL's Switch mapping follows the printed Nintendo labels by position
    // (a:b1,b:b0,x:b3,y:b2): SDL A is the physical B (bottom) button, SDL B is the physical A
    // (right), SDL X is the physical Y (left) and SDL Y is the physical X (top). Read the
    // physical labels here so A selects and B goes back.
    bool a = pressed(SDL_CONTROLLER_BUTTON_B);   // physical A: confirm / select / play
    bool b = pressed(SDL_CONTROLLER_BUTTON_A);   // physical B: back / stop
    bool x = pressed(SDL_CONTROLLER_BUTTON_Y);   // physical X: search / subtitles / download
    bool y = pressed(SDL_CONTROLLER_BUTTON_X);   // physical Y: secondary action
    const bool plus = pressed(SDL_CONTROLLER_BUTTON_START);
    const bool lb = screen != Screen::Player && pressed(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    const bool rb = screen != Screen::Player && pressed(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);

    if (inputLockTimer > 0.0f) {
        // The on-screen keyboard was just closed: ignore buttons until they are released.
        inputLockTimer -= dt;
        a = b = x = y = false;
    }
    if (a || b || x || y || plus || lb || rb) {
        std::string buttons;
        if (a) buttons += "A";
        if (b) buttons += "B";
        if (x) buttons += "X";
        if (y) buttons += "Y";
        if (plus) buttons += "Plus";
        if (lb) buttons += "LB";
        if (rb) buttons += "RB";
        applog::info("input", std::string("screen=") + screenName(screen) + " button=" + buttons);
    }

    if (plus) {
        SDL_Event q;
        std::memset(&q, 0, sizeof(q));
        q.type = SDL_QUIT;
        SDL_PushEvent(&q);
        return;
    }

    if (hudNoticeTimer > 0.0f) hudNoticeTimer -= dt;

    // Result of matching an AniList title to a Cinemeta entry (worker thread).
    if (resolvingAnime && resolveState && resolveState->done.load()) {
        bool ok = false;
        MediaItem resolved;
        std::string title;
        {
            std::lock_guard<std::mutex> lk(resolveState->m);
            ok = resolveState->ok;
            resolved = resolveState->item;
            title = resolveState->title;
        }
        resolvingAnime = false;
        resolveState.reset();
        if (ok && !resolved.id.empty()) {
            openItem(resolved);
        } else {
            searchQuery = title;
            searchFilter = 0;
            searchAutoOpened = true;
            startSearch(title);
            screen = Screen::Search;
            hudNotice = "No match for \"" + title + "\" - showing search results";
            hudNoticeTimer = 4.0f;
        }
    }

    // Refresh the downloads list while its screens are open.
    if (screen == Screen::Downloads || screen == Screen::Library) {
        dlRefreshTimer -= dt;
        if (dlRefreshTimer <= 0.0f) {
            dlRefreshTimer = 0.4f;
            refreshDownloads();
        }
    }

    // LB / RB switch the top-level section in every menu screen.
    if ((lb || rb) && isSection(screen) && !resolvingAnime && !oskOpen) {
        int idx = 0;
        for (int i = 0; i < kTabCount; ++i) {
            if (kTabs[i].screen == screen) idx = i;
        }
        idx = (idx + (rb ? 1 : kTabCount - 1)) % kTabCount;
        applog::info("app", std::string("section -> ") + kTabs[idx].label);
        enterSection(idx);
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

    if (oskOpen) {
        // In-app on-screen keyboard: type with the controller only.
        const int rowLen = oskRowLen(oskRow);
        if (oskCol >= rowLen) oskCol = rowLen - 1;
        if (oskCol < 0) oskCol = 0;
        if (stepY != 0) {
            oskRow = (oskRow + (stepY > 0 ? 1 : kOskLetterRows)) % (kOskLetterRows + 1);
            const int nl = oskRowLen(oskRow);
            if (oskCol >= nl) oskCol = nl - 1;
        }
        if (stepX != 0) {
            const int len = oskRowLen(oskRow);
            oskCol = (oskCol + (stepX > 0 ? 1 : len - 1)) % len;
        }
        if (b) {
            oskOpen = false;
        } else if (x) {
            if (!oskText.empty()) oskText.pop_back();
        } else if (y) {
            if (oskText.size() < 80) oskText.push_back(' ');
        } else if (a) {
            if (oskRow < kOskLetterRows) {
                if (oskText.size() < 80) oskText.push_back(kOskRows[oskRow][oskCol]);
            } else {
                switch (oskCol) {
                    case 0:
                        if (oskText.size() < 80) oskText.push_back(' ');
                        break;
                    case 1:
                        if (!oskText.empty()) oskText.pop_back();
                        break;
                    case 2:
                        oskText.clear();
                        break;
                    case 3: {
                        const std::string q = strutil::trim(oskText);
                        if (!q.empty()) {
                            oskOpen = false;
                            searchQuery = q;
                            searchFilter = 0;
                            searchSel = 0;
                            searchScroll = 0;
                            startSearch(q);
                            screen = Screen::Search;
                        }
                        break;
                    }
                    default:
                        oskOpen = false;
                        break;
                }
            }
        }
        return;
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
                // Start loading the first tab of each section in the background.
                ensureSection(Screen::Movies);
                ensureSection(Screen::TvShows);
                ensureSection(Screen::Anime);
            }
            break;
        }

        case Screen::Home: {
            // Continue Watching (from the watch-progress store).
            std::vector<ProgressEntry> recent = progress.recent(20);
            const int count = static_cast<int>(recent.size());
            if (count > 0) {
                moveSel(continueSel, continueScroll, count, stepY, kRowsHome);
            } else {
                continueSel = 0;
                continueScroll = 0;
            }
            if (a && count > 0 && continueSel >= 0 && continueSel < count) {
                const ProgressEntry& e = recent[static_cast<size_t>(continueSel)];
                std::string seriesId;
                int season = 0, episode = 0;
                if (parseEpisodeKey(e.key, seriesId, season, episode)) {
                    // Load the series' episode list in the background so Up Next and
                    // Skip Intro work for episodes resumed from Continue Watching.
                    detailItem = MediaItem();
                    detailItem.id = seriesId;
                    detailItem.type = "series";
                    detailItem.name = e.title;
                    detailState.reset();
                    startEpisodes(seriesId);
                    sourcesReturn = Screen::Home;
                    screen = Screen::Sources;
                    startSources("series", e.key, e.title, season, episode);
                } else if (!e.key.empty()) {
                    sourcesReturn = Screen::Home;
                    screen = Screen::Sources;
                    startSources("movie", e.key, e.title);
                }
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Movies:
        case Screen::TvShows: {
            const int kind = screen == Screen::Movies ? 0 : 1;
            const int tabCount = kind == 0 ? kMovieTabCount : kSeriesTabCount;
            if (b) {
                screen = Screen::Home;
                break;
            }
            if (stepX != 0) {
                browseTab[kind] = (browseTab[kind] + (stepX > 0 ? 1 : tabCount - 1)) % tabCount;
                ensureSection(screen);
            }
            std::shared_ptr<BrowseState> st = browseStates[kind][browseTab[kind]];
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
                browseStates[kind][browseTab[kind]].reset();
                startBrowse(kind, browseTab[kind]);
                count = 0;
            }
            if (count > 0) {
                moveSel(browseSel[kind], browseScroll[kind], count, stepY, kRowsBrowse);
            } else {
                browseSel[kind] = 0;
                browseScroll[kind] = 0;
            }
            if (a && st && count > 0 && !loading && error.empty()) {
                MediaItem item;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (browseSel[kind] >= 0 && browseSel[kind] < static_cast<int>(st->items.size())) {
                        item = st->items[browseSel[kind]];
                    }
                }
                if (!item.id.empty()) openItem(item);
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Anime: {
            if (b) {
                screen = Screen::Home;
                break;
            }
            if (stepX != 0) {
                animeTab = (animeTab + (stepX > 0 ? 1 : kAnimeTabCount - 1)) % kAnimeTabCount;
                ensureSection(Screen::Anime);
            }
            std::shared_ptr<AnimeState> st = animeStates[animeTab];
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
                animeStates[animeTab].reset();
                startAnime(animeTab);
                count = 0;
            }
            if (count > 0) {
                moveSel(animeSel, animeScroll, count, stepY, kRowsAnime);
            } else {
                animeSel = 0;
                animeScroll = 0;
            }
            if (a && st && count > 0 && !loading && error.empty() && !resolvingAnime) {
                AnimeItem picked;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (animeSel >= 0 && animeSel < static_cast<int>(st->items.size())) {
                        picked = st->items[animeSel];
                    }
                }
                if (picked.id > 0) startResolveAnime(picked);
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Library: {
            // Hub for Downloads, Addons and Settings (like the Android Library tab).
            const int count = 3;
            moveSel(librarySel, libraryScroll, count, stepY, kRowsLibrary);
            if (b) screen = Screen::Home;
            if (a) {
                if (librarySel == 0) {
                    dlSel = 0;
                    dlScroll = 0;
                    refreshDownloads();
                    dlRefreshTimer = 0.4f;
                    screen = Screen::Downloads;
                } else if (librarySel == 1) {
                    addonsSel = 0;
                    addonsScroll = 0;
                    screen = Screen::Addons;
                } else {
                    screen = Screen::Settings;
                }
            }
            break;
        }

        case Screen::Downloads: {
            refreshDownloads();
            const int count = static_cast<int>(dlEntries.size());
            if (count > 0) {
                moveSel(dlSel, dlScroll, count, stepY, kRowsDownloads);
            } else {
                dlSel = 0;
                dlScroll = 0;
            }
            if (dlSel >= count) dlSel = std::max(0, count - 1);
            if (a && count > 0) {
                const DownloadEntry e = dlEntries[static_cast<size_t>(dlSel)];
                if (e.state == DownloadState::Done) {
                    if (!e.filePath.empty()) beginPlayLocal(e.filePath, e.title);
                } else if (e.state == DownloadState::Downloading || e.state == DownloadState::Queued) {
                    if (vidiio::downloads::pause(e.id)) {
                        hudNotice = "Download paused";
                        hudNoticeTimer = 2.5f;
                    }
                } else if (vidiio::downloads::resume(e.id)) {
                    hudNotice = "Download resumed";
                    hudNoticeTimer = 2.5f;
                }
                refreshDownloads();
            }
            if (x && count > 0) {
                const DownloadEntry e = dlEntries[static_cast<size_t>(dlSel)];
                if (e.state == DownloadState::Downloading || e.state == DownloadState::Queued) {
                    if (vidiio::downloads::cancel(e.id)) {
                        hudNotice = "Download cancelled";
                        hudNoticeTimer = 2.5f;
                    }
                } else if (vidiio::downloads::removeFile(e.id)) {
                    hudNotice = e.state == DownloadState::Done ? "Download deleted" : "Download removed";
                    hudNoticeTimer = 2.5f;
                }
                refreshDownloads();
                if (dlSel >= static_cast<int>(dlEntries.size())) {
                    dlSel = std::max(0, static_cast<int>(dlEntries.size()) - 1);
                }
            }
            if (b) {
                screen = Screen::Library;
                refreshDownloads();
            }
            break;
        }

        case Screen::Settings: {
            if (b) screen = Screen::Library;
            break;
        }

        case Screen::Search: {
            if (b) {
                screen = Screen::Home;
                break;
            }
            if (stepX != 0) {
                searchFilter =
                    (searchFilter + (stepX > 0 ? 1 : kSearchFilterCount - 1)) % kSearchFilterCount;
                searchSel = 0;
                searchScroll = 0;
                applog::info("app", std::string("search filter: ") + kSearchFilters[searchFilter]);
            }
            std::shared_ptr<SearchState> st = searchState;
            std::vector<SearchResult> visible;
            bool loading = false;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                loading = st->loading;
                visible.reserve(st->results.size());
                for (const SearchResult& r : st->results) {
                    if (searchFilter == 0 ||
                        (searchFilter == 1 && !r.anime && r.item.type == "movie") ||
                        (searchFilter == 2 && !r.anime && r.item.type == "series") ||
                        (searchFilter == 3 && r.anime)) {
                        visible.push_back(r);
                    }
                }
            }
            const int count = static_cast<int>(visible.size());
            if (count > 0) {
                moveSel(searchSel, searchScroll, count, stepY, kRowsSearch);
            } else {
                searchSel = 0;
                searchScroll = 0;
            }
            if (a) {
                if (count > 0 && !loading) {
                    handleSearchResult(visible[static_cast<size_t>(searchSel)]);
                } else if (!st || (!loading && count == 0)) {
                    openSearchKeyboard();
                }
            }
            if (x) openSearchKeyboard();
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
                startSources("series", ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode),
                             detailItem.name, ep.season, ep.episode, ep.name);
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
            if (b) screen = Screen::Library;
            break;
        }

        case Screen::Sources: {
            std::shared_ptr<SourcesState> st = sourcesState;
            int count = 0;
            bool stageDone = false;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                count = static_cast<int>(st->sources.size());
                stageDone = (st->stage == SourcesState::Done);
            }
            if (autoPlayNextSource && st && stageDone) {
                autoPlayNextSource = false;
                StreamSource src;
                bool found = false;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    // Prefer a direct link; fall back to a torrent when nothing else is left.
                    for (const StreamSource& s : st->sources) {
                        if (!s.url.empty() && !s.isTorrent && s.url.compare(0, 7, "magnet:") != 0) {
                            src = s;
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        for (const StreamSource& s : st->sources) {
                            if (!s.url.empty()) {
                                src = s;
                                found = true;
                                break;
                            }
                        }
                    }
                }
                if (found) {
                    if (src.isTorrent || src.url.compare(0, 7, "magnet:") == 0) beginPlayTorrent(src);
                    else beginPlay(src);
                }
                break;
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
                if (!src.url.empty()) {
                    if (src.isTorrent || src.url.compare(0, 7, "magnet:") == 0) beginPlayTorrent(src);
                    else beginPlay(src);
                }
            }
            if (x && st && count > 0) {
                StreamSource src;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (sourcesSel >= 0 && sourcesSel < static_cast<int>(st->sources.size())) {
                        src = st->sources[sourcesSel];
                    }
                }
                if (src.isTorrent || src.url.compare(0, 7, "magnet:") == 0) {
                    hudNotice = "Torrent streams cannot be downloaded";
                    hudNoticeTimer = 3.0f;
                } else if (src.url.empty()) {
                    hudNotice = "No link to download";
                    hudNoticeTimer = 2.5f;
                } else if (src.isM3u8 || isHlsUrl(src.url)) {
                    hudNotice = "HLS streams cannot be downloaded";
                    hudNoticeTimer = 3.0f;
                } else {
                    std::string title = sourceTitle;
                    if (sourceType == "series" && sourceEpisode > 0) {
                        title += " " + upnext::seasonEpisodeCode(sourceSeason, sourceEpisode);
                    }
                    const std::string id =
                        vidiio::downloads::enqueue(title, src.url, src.headers, src.quality);
                    if (id.empty()) {
                        hudNotice = "Could not start the download";
                    } else {
                        hudNotice = "Download added: " + title;
                        applog::info("downloads", "queued from sources: " + title +
                                                     " | host=" + applog::urlHost(src.url));
                    }
                    hudNoticeTimer = 3.0f;
                }
            }
            if (y) {
                autoPlayNextSource = false;
                startSources(sourceType, sourceId, sourceTitle, sourceSeason, sourceEpisode);
            }
            if (b) {
                autoPlayNextSource = false;
                screen = sourcesReturn;
            }
            break;
        }

        case Screen::Player: {
            if (torrentActive && playerUpdateCount < 3) {
                ++playerUpdateCount;
                applog::info("player", std::string("update #") + std::to_string(playerUpdateCount) +
                                           " torrentActive=1 stage=" + std::to_string(torrentDrawStage));
            }
            std::string err = player.lastError();
            if (!err.empty() && playerError.empty()) {
                playerError = err;
                applog::error("play", "playback failed: " + err);
                saveProgressNow(true);
                stopTorrent();
            }
            if (!playerError.empty()) {
                if (b) {
                    player.stop();
                    stopTorrent();
                    playerError.clear();
                    screen = playerReturn;
                }
                break;
            }

            // Torrent playback: wait for metadata + peers, then hand the local HTTP URL to mpv.
            if (torrentActive) {
                const TorrentStream::Status ts = TorrentStream::instance().status();
                if (ts.phase == "Error") {
                    playerError =
                        "Torrent failed: " + (ts.error.empty() ? std::string("no peers or metadata") : ts.error);
                    applog::error("play", "torrent error: " + ts.error);
                    stopTorrent();
                    break;
                }
                if (!torrentLoaded) {
                    const std::string url = TorrentStream::instance().streamUrl();
                    if (!url.empty()) {
                        torrentLoaded = true;
                        if (!player.load(url, {}, 0.0)) {
                            playerError = "Could not start torrent playback.";
                            stopTorrent();
                        } else {
                            applog::info("torrent", "playing " + url + " | " + ts.name + " | " +
                                                       std::to_string(ts.totalBytes / (1024 * 1024)) + " MB");
                            hudNotice = "Torrent stream ready: " + ts.name;
                            hudNoticeTimer = 4.0f;
                        }
                    }
                }
                if (!playerError.empty()) break;
            }

            const double pos = player.position();
            const double dur = player.duration();
            int ns = 0, ne = 0;
            std::string nName;
            const bool hasNext = computeNextEpisode(ns, ne, nName);

            // Subtitles arrive from the addon fetch running in the background. The first
            // track (English first) is selected once the file has loaded; a failed download
            // is retried a few times before giving up.
            if (subtitleState) {
                bool done = false, applied = true;
                std::vector<SubtitleTrack> tracks;
                {
                    std::lock_guard<std::mutex> lk(subtitleState->m);
                    done = subtitleState->done;
                    applied = subtitleState->applied;
                    if (done && !applied) tracks = subtitleState->tracks;
                }
                if (done && !applied && dur > 0.0 && subtitlePending == -2 && !subDownload) {
                    subtitleTracks = tracks;
                    if (!subtitleTracks.empty()) {
                        applySubtitle(0);  // Android: best track = first of the sorted list
                    } else {
                        std::lock_guard<std::mutex> lk(subtitleState->m);
                        subtitleState->applied = true;
                    }
                }
            }
            if (subDownload) {
                bool dlDone = false, dlOk = false;
                std::string dlPath, dlError;
                {
                    std::lock_guard<std::mutex> lk(subDownload->m);
                    dlDone = subDownload->done;
                    dlOk = subDownload->ok;
                    dlPath = subDownload->path;
                    dlError = subDownload->error;
                }
                if (dlDone) {
                    const int index = subtitlePending;
                    subDownload.reset();
                    subtitlePending = -2;
                    const bool appliedOk = dlOk && index >= 0 && applySubtitleFile(index, dlPath);
                    if (appliedOk) {
                        hudNotice = "Subtitles: " + subtitleLabel;
                        hudNoticeTimer = 3.0f;
                        subtitleApplyAttempts = 0;
                        if (subtitleState) {
                            std::lock_guard<std::mutex> lk(subtitleState->m);
                            subtitleState->applied = true;
                        }
                    } else {
                        subtitleLabel = "Unavailable";
                        hudNotice = "Subtitles: Unavailable" + (dlError.empty() ? std::string() : " (" + dlError + ")");
                        hudNoticeTimer = 3.0f;
                        if (subtitleState && index == 0) {
                            // Auto-selection: retry up to 3 times, then stop trying.
                            std::lock_guard<std::mutex> lk(subtitleState->m);
                            if (!subtitleState->applied) {
                                ++subtitleApplyAttempts;
                                if (subtitleApplyAttempts >= 3) subtitleState->applied = true;
                            }
                        }
                    }
                }
            }

            if (!audioWarnLogged && player.audioUnavailable()) {
                audioWarnLogged = true;
                applog::warn("play", "no audio output: audio device unavailable (applet mode)");
            }

            if (subMenuOpen) {
                // Subtitle picker: choose Off or one of the found tracks.
                const int total = static_cast<int>(subtitleTracks.size()) + 1;
                const int visible = std::min(total, 8);
                if (subMenuSel >= total) subMenuSel = total - 1;
                if (subMenuSel < 0) subMenuSel = 0;
                if (stepY != 0) {
                    subMenuSel = std::max(0, std::min(total - 1, subMenuSel + stepY));
                }
                if (subMenuSel < subMenuScroll) subMenuScroll = subMenuSel;
                if (subMenuSel >= subMenuScroll + visible) subMenuScroll = subMenuSel - visible + 1;
                if (subMenuScroll < 0) subMenuScroll = 0;
                if (a) {
                    applySubtitle(subMenuSel - 1);
                    subMenuOpen = false;
                    hudNotice = "Subtitles: " + subtitleLabel;
                    hudNoticeTimer = 3.0f;
                } else if (b || x) {
                    subMenuOpen = false;
                }
            } else {
                if (a) player.togglePause();
                if (b) {
                    saveProgressNow(true);
                    autoPlayNextSource = false;
                    upNext.stop();
                    skipIntro.reset();
                    player.stop();
                    stopTorrent();
                    screen = playerReturn;
                    break;
                }
                if (x) {
                    subMenuOpen = true;
                    subMenuSel = subtitleIndex + 1;
                    subMenuScroll = std::max(0, subMenuSel - 7);
                    showHud = true;
                    if (subtitleTracks.empty() && subtitleState) {
                        bool done = false;
                        {
                            std::lock_guard<std::mutex> lk(subtitleState->m);
                            done = subtitleState->done;
                        }
                        if (done) {
                            hudNotice = "No subtitles found for this stream";
                            hudNoticeTimer = 3.0f;
                        }
                    }
                }
                if (y) {
                    if (upNext.phase() == upnext::Phase::Showing) {
                        upNext.dismiss();
                        hudNotice = "Up Next cancelled";
                        hudNoticeTimer = 3.0f;
                    } else {
                        showHud = !showHud;
                    }
                }
                if (stepX != 0) player.seekRelative(stepX > 0 ? 10.0 : -10.0);
                if (stepY != 0) {
                    volume -= stepY * 5;
                    if (volume < 0) volume = 0;
                    if (volume > 100) volume = 100;
                    player.setVolume(volume);
                }
                if (pressed(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) && skipIntro.visible()) {
                    player.seekAbsolute(skipIntro.skip(pos, dur));
                    hudNotice = "Skipped intro";
                    hudNoticeTimer = 2.0f;
                }
                if (pressed(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) && hasNext) {
                    goToNextEpisode();
                    break;
                }
            }

            const bool paused = player.isPaused();
            if (!paused && !player.isEof() && dur > 0.0) {
                if (hasNext) {
                    if (!upNextStarted) {
                        upNext.start(dur);
                        upNextStarted = true;
                    }
                    if (upNext.tick(pos, dt) == upnext::Phase::Due) {
                        applog::info("play", "up next countdown finished");
                        goToNextEpisode();
                        break;
                    }
                }
                if (sourceType == "series") skipIntro.update(pos, dt);
            }

            // Save watch progress every few seconds (Android thresholds live in ProgressStore).
            progressTick += dt;
            if (progressTick >= 5.0f) {
                progressTick = 0.0f;
                if (!paused && pos > 0.0 && dur > 0.0) {
                    progress.update(playKey, playTitle, pos, dur, nowEpoch());
                    progressDirty = true;
                }
            }
            progressSaveTick += dt;
            if (progressDirty && progressSaveTick >= 20.0f) {
                progressSaveTick = 0.0f;
                saveProgressNow(false);
            }
            if (player.isEof() && !paused) {
                if (hasNext) {
                    applog::info("play", "end of file: playing next episode");
                    goToNextEpisode();
                    break;
                }
                eofTimer += dt;
                if (eofTimer > 1.0f) {
                    applog::info("play", "end of file: back to sources");
                    saveProgressNow(true);
                    player.stop();
                    stopTorrent();
                    screen = playerReturn;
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

int App::Impl::activeTabIndex() const {
    Screen s = screen;
    if (s == Screen::Detail) s = detailReturn;
    else if (s == Screen::Sources) s = sourcesReturn == Screen::Detail ? detailReturn : sourcesReturn;
    else if (s == Screen::Downloads || s == Screen::Addons || s == Screen::Settings) s = Screen::Library;
    for (int i = 0; i < kTabCount; ++i) {
        if (kTabs[i].screen == s) return i;
    }
    return -1;
}

void App::Impl::drawHeader() {
    ui.rect(0, 0, kScreenW, kHeaderH, colors::panel);
    ui.rect(0, kHeaderH - 3, kScreenW, 3, colors::accent);
    ui.text("Vidiio", 30, 21, colors::accent, 28, true);
    int tx = 146;
    const int active = activeTabIndex();
    for (int i = 0; i < kTabCount; ++i) {
        const bool on = (i == active);
        const int w = ui.textWidth(kTabs[i].label, 21, true);
        ui.text(kTabs[i].label, tx, 27, on ? colors::text : colors::textDim, 21, true);
        if (on) ui.rect(tx, 58, w, 4, colors::accent);
        tx += w + 26;
    }
    if (appletMode) {
        ui.textRight(fit("Applet mode: no sound - hold R on a game to open full mode", 470, 16, false),
                     kScreenW - 30, 29, colors::warn, 16);
    }
}

void App::Impl::drawTabStrip(const std::vector<std::string>& labels, int active, int y, int size) {
    if (labels.empty()) return;
    constexpr int kShown = 7;
    std::vector<int> widths(labels.size());
    for (size_t i = 0; i < labels.size(); ++i) {
        widths[i] = ui.textWidth(labels[i], size, true) + 30;
    }
    const int n = static_cast<int>(labels.size());
    const int clamped = std::max(0, std::min(n - 1, active));
    int first = 0;
    if (n > kShown) first = std::max(0, std::min(clamped - kShown / 2, n - kShown));
    const int last = std::min(n, first + kShown);
    int tx = 36;
    for (int i = first; i < last; ++i) {
        const bool on = (i == clamped);
        ui.text(labels[static_cast<size_t>(i)], tx, y, on ? colors::text : colors::textDim, size, on);
        if (on) ui.rect(tx, y + 34, widths[static_cast<size_t>(i)] - 30, 3, colors::accent);
        tx += widths[static_cast<size_t>(i)];
    }
    if (n > 1) {
        ui.textRight(std::to_string(clamped + 1) + " / " + std::to_string(n), kScreenW - 36, y + 2,
                     colors::textDim, 18);
    }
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

    // Poster thumbnail (loaded in the background; a placeholder shows until it is ready).
    const int posterX = x + 12;
    const int posterY = y + 2;
    const int posterW = 35;
    const int posterH = 52;
    ui.rect(posterX, posterY, posterW, posterH, {30, 34, 46, 255});
    SDL_Texture* poster = posters.texture(it.poster, posterW, posterH);
    if (poster) {
        SDL_Rect dst = {posterX, posterY, posterW, posterH};
        SDL_RenderCopy(renderer, poster, nullptr, &dst);
    }

    std::string meta;
    if (tagType) {
        meta += (it.type == "series" ? "[Series]" : (it.type == "anime" ? "[Anime]" : "[Movie]"));
    }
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
    int maxTitleW = w - 94 - (metaW > 0 ? metaW + 24 : 0);
    std::string title = fit(it.name, maxTitleW, 24, selected);
    ui.text(title, x + 60, y + 13, colors::text, 24, selected);
}

// ---------------------------------------------------------------------------
// Screens
// ---------------------------------------------------------------------------

void App::Impl::render() {
    posters.poll();
    if (screen == Screen::Player) {
        renderPlayer();
        if (torrentActive && torrentReturnCount < 3) {
            ++torrentReturnCount;
            NWindow* nw = nwindowGetDefault();
            applog::info("player", std::string("renderPlayer returned ") + std::to_string(torrentReturnCount) +
                                       " nwValid=" + (nwindowIsValid(nw) ? "1" : "0") +
                                       " stage=" + std::to_string(torrentDrawStage));
        }
        return;
    }
    ui.clear();
    switch (screen) {
        case Screen::Boot: renderBoot(); break;
        case Screen::Home: renderHome(); break;
        case Screen::Movies: renderBrowse(0); break;
        case Screen::TvShows: renderBrowse(1); break;
        case Screen::Anime: renderAnime(); break;
        case Screen::Search: renderSearch(); break;
        case Screen::Library: renderLibrary(); break;
        case Screen::Downloads: renderDownloads(); break;
        case Screen::Addons: renderAddons(); break;
        case Screen::Settings: renderSettings(); break;
        case Screen::Detail: renderDetail(); break;
        case Screen::Sources: renderSources(); break;
        default: break;
    }
    if (hudNoticeTimer > 0.0f && !hudNotice.empty()) {
        const std::string notice = fit(hudNotice, 1000, 20, true);
        const int w = ui.textWidth(notice, 20, true) + 44;
        const int x = (kScreenW - w) / 2;
        ui.rect(x, 602, w, 40, {16, 18, 24, 245});
        ui.rect(x, 602, 4, 40, colors::accent);
        ui.text(notice, x + 22, 610, colors::text, 20, true);
    }
    if (oskOpen) renderOsk();
}

void App::Impl::renderBoot() {
    ui.textCenter("Vidiio", kScreenW / 2, 260, colors::accent, 64, true);
    ui.textCenter("Loading addons...", kScreenW / 2, 366, colors::textDim, 24);
    if (appletMode) {
        ui.textCenter("Applet mode: no sound and slow video.", kScreenW / 2, 428, colors::warn, 22, true);
        ui.textCenter("Quit, then hold R on a game to open Home Menu in full mode.", kScreenW / 2, 460,
                      colors::textDim, 20);
    }
    drawFooter("Plus Quit");
}

void App::Impl::renderHome() {
    drawHeader();
    std::vector<ProgressEntry> recent = progress.recent(20);
    ui.text("Continue Watching", 36, 86, colors::text, 24, true);
    if (!recent.empty()) {
        const int n = static_cast<int>(recent.size());
        ui.textRight(std::to_string(n) + (n == 1 ? " title" : " titles"), kScreenW - 36, 90,
                     colors::textDim, 18);
    }
    if (recent.empty()) {
        ui.textCenter("Nothing in Continue Watching yet.", kScreenW / 2, 300, colors::textDim, 24);
        ui.textCenter("Start a film or episode and it will show up here.", kScreenW / 2, 342,
                      colors::textDim, 20);
        ui.textCenter("LB / RB switch between Home, Movies, TV Shows, Anime, Search and Library.",
                      kScreenW / 2, 398, colors::textDim, 18);
        drawFooter("LB/RB Switch Section   X Search   Plus Quit");
        return;
    }
    const int total = static_cast<int>(recent.size());
    const int sel = std::max(0, std::min(total - 1, continueSel));
    const int scroll = continueScroll;
    for (int r = 0; r < kRowsHome; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const ProgressEntry& e = recent[static_cast<size_t>(i)];
        MediaItem it;
        it.id = e.key;
        std::string seriesId;
        int season = 0, episode = 0;
        const bool isEpisode = parseEpisodeKey(e.key, seriesId, season, episode);
        it.type = isEpisode ? "series" : "movie";
        it.name = e.title.empty() ? e.key : e.title;
        if (isEpisode) it.name += " " + upnext::seasonEpisodeCode(season, episode);
        it.releaseInfo = "Resume " + fmtTime(e.positionSec) + " / " + fmtTime(e.durationSec);
        const int y = 128 + r * 62;
        drawItemRow(it, i == sel, y, true);
        double frac = e.durationSec > 0.0 ? e.positionSec / e.durationSec : 0.0;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        const int barX = 98;
        const int barY = y + 46;
        const int barW = kScreenW - 72 - 110;
        ui.rect(barX, barY, barW, 4, colors::panelHi);
        ui.rect(barX, barY, static_cast<int>(barW * frac), 4, colors::accent);
    }
    drawFooter("A Play   LB/RB Switch Section   X Search   Plus Quit");
}

void App::Impl::renderBrowse(int kind) {
    drawHeader();
    const BrowseTab* tabs = kind == 0 ? kMovieTabs : kSeriesTabs;
    const int tabCount = kind == 0 ? kMovieTabCount : kSeriesTabCount;
    std::vector<std::string> labels;
    labels.reserve(static_cast<size_t>(tabCount));
    for (int i = 0; i < tabCount; ++i) labels.push_back(tabs[i].label);
    const int tab = std::max(0, std::min(tabCount - 1, browseTab[kind]));
    drawTabStrip(labels, tab, 84, 21);

    std::shared_ptr<BrowseState> st = browseStates[kind][tab];
    if (!st) {
        ui.textCenter("Loading...", kScreenW / 2, 350, colors::textDim, 24);
        drawFooter("Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    std::lock_guard<std::mutex> lk(st->m);
    if (st->loading) {
        ui.textCenter("Loading...", kScreenW / 2, 350, colors::textDim, 24);
        drawFooter("Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    if (!st->error.empty()) {
        ui.textCenter(st->error, kScreenW / 2, 330, colors::warn, 24);
        ui.textCenter("Press A to try again", kScreenW / 2, 374, colors::textDim, 20);
        drawFooter("A Retry   Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    if (st->items.empty()) {
        ui.textCenter("Nothing here.", kScreenW / 2, 350, colors::textDim, 24);
        drawFooter("Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    const int total = static_cast<int>(st->items.size());
    const int sel = std::max(0, std::min(total - 1, browseSel[kind]));
    const int scroll = browseScroll[kind];
    for (int r = 0; r < kRowsBrowse; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        drawItemRow(st->items[static_cast<size_t>(i)], i == sel, 134 + r * 62, false);
    }
    drawFooter("A Select   Left/Right Category   LB/RB Section   X Search   Plus Quit");
}

void App::Impl::renderAnime() {
    drawHeader();
    std::vector<std::string> labels;
    labels.reserve(static_cast<size_t>(kAnimeTabCount));
    for (int i = 0; i < kAnimeTabCount; ++i) labels.push_back(kAnimeTabs[i].label);
    const int tab = std::max(0, std::min(kAnimeTabCount - 1, animeTab));
    drawTabStrip(labels, tab, 84, 21);

    if (resolvingAnime) {
        const std::string title = resolveState ? resolveState->title : std::string();
        ui.textCenter("Finding \"" + fit(title, 800, 24, true) + "\" in the catalog...", kScreenW / 2, 330,
                      colors::text, 24, true);
        ui.textCenter("Matching the anime title to a movie or series entry.", kScreenW / 2, 374,
                      colors::textDim, 20);
        drawFooter("Please wait   Plus Quit");
        return;
    }
    std::shared_ptr<AnimeState> st = animeStates[tab];
    if (!st) {
        ui.textCenter("Loading...", kScreenW / 2, 350, colors::textDim, 24);
        drawFooter("Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    std::lock_guard<std::mutex> lk(st->m);
    if (st->loading) {
        ui.textCenter("Loading anime...", kScreenW / 2, 350, colors::textDim, 24);
        drawFooter("Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    if (!st->error.empty()) {
        ui.textCenter(fit(st->error, 1000, 24, false), kScreenW / 2, 330, colors::warn, 24);
        ui.textCenter("Press A to try again", kScreenW / 2, 374, colors::textDim, 20);
        drawFooter("A Retry   Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    if (st->items.empty()) {
        ui.textCenter("Nothing here.", kScreenW / 2, 350, colors::textDim, 24);
        drawFooter("Left/Right Category   LB/RB Section   X Search   Plus Quit");
        return;
    }
    const int total = static_cast<int>(st->items.size());
    const int sel = std::max(0, std::min(total - 1, animeSel));
    const int scroll = animeScroll;
    for (int r = 0; r < kRowsAnime; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const MediaItem row = animeAsRow(st->items[static_cast<size_t>(i)]);
        drawItemRow(row, i == sel, 134 + r * 62, true);
    }
    drawFooter("A Open   Left/Right Category   LB/RB Section   X Search   Plus Quit");
}

void App::Impl::renderLibrary() {
    drawHeader();
    ui.text("Library", 36, 84, colors::text, 26, true);
    int finished = 0;
    int activeDl = 0;
    for (const DownloadEntry& e : dlEntries) {
        if (e.state == DownloadState::Done) ++finished;
        else if (e.state == DownloadState::Downloading || e.state == DownloadState::Queued) ++activeDl;
    }
    int enabled = 0;
    for (const AddonEntry& e : addons) {
        if (e.enabled) ++enabled;
    }
    struct Row {
        std::string title;
        std::string sub;
    };
    std::vector<Row> rows;
    std::string dlSub = std::to_string(dlEntries.size()) + " in list · " + std::to_string(finished) +
                        " finished";
    if (activeDl > 0) dlSub += " · " + std::to_string(activeDl) + " active";
    rows.push_back({"Downloads", dlSub});
    rows.push_back({"Addons", std::to_string(enabled) + " of " + std::to_string(addons.size()) + " enabled"});
    rows.push_back({"Settings", "Mode, controls and storage"});
    const int total = static_cast<int>(rows.size());
    const int sel = std::max(0, std::min(total - 1, librarySel));
    for (int i = 0; i < total; ++i) {
        const bool selected = (i == sel);
        const int y = 130 + i * 70;
        ui.rect(36, y, kScreenW - 72, 62, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(36, y, 6, 62, colors::accent);
        ui.text(rows[static_cast<size_t>(i)].title, 62, y + 8, colors::text, 23, selected);
        ui.text(fit(rows[static_cast<size_t>(i)].sub, kScreenW - 72 - 60, 18, false), 62, y + 36,
                colors::textDim, 18);
    }
    drawFooter("A Open   LB/RB Section   Plus Quit");
}

void App::Impl::renderDownloads() {
    drawHeader();
    ui.text("Downloads", 36, 84, colors::text, 26, true);
    ui.textRight(fit(std::string("Folder: ") + vidiio::downloads::storageDir(), 620, 16, false),
                 kScreenW - 36, 92, colors::textDim, 16);
    if (dlEntries.empty()) {
        ui.textCenter("No downloads yet.", kScreenW / 2, 300, colors::textDim, 24);
        ui.textCenter("Open a title, pick a source and press X on a direct link to download it.",
                      kScreenW / 2, 342, colors::textDim, 20);
        drawFooter("B Back   Plus Quit");
        return;
    }
    const int total = static_cast<int>(dlEntries.size());
    const int sel = std::max(0, std::min(total - 1, dlSel));
    const int scroll = std::min(dlScroll, std::max(0, total - kRowsDownloads));
    for (int r = 0; r < kRowsDownloads; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const DownloadEntry& e = dlEntries[static_cast<size_t>(i)];
        const bool selected = (i == sel);
        const int y = 132 + r * 62;
        ui.rect(36, y, kScreenW - 72, 56, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(36, y, 6, 56, colors::accent);
        SDL_Color stateColor = colors::textDim;
        switch (e.state) {
            case DownloadState::Done: stateColor = colors::good; break;
            case DownloadState::Downloading: stateColor = colors::accent; break;
            case DownloadState::Paused: stateColor = colors::warn; break;
            case DownloadState::Failed: stateColor = colors::bad; break;
            default: stateColor = colors::textDim; break;
        }
        const int stateW = ui.textWidth(downloadStateLabel(e.state), 18, true);
        ui.textRight(downloadStateLabel(e.state), kScreenW - 36 - 16, y + 8, stateColor, 18, true);
        const int maxTitleW = kScreenW - 72 - 44 - stateW - 20;
        ui.text(fit(e.title, maxTitleW, 22, selected), 60, y + 4, colors::text, 22, selected);
        ui.text(fit(downloadProgressText(e), kScreenW - 72 - 44, 17, false), 60, y + 32, colors::textDim, 17);
        if (e.state == DownloadState::Downloading || e.state == DownloadState::Paused ||
            e.state == DownloadState::Queued) {
            double frac = e.bytesTotal > 0 ? static_cast<double>(e.bytesDone) /
                                                 static_cast<double>(e.bytesTotal)
                                           : 0.0;
            frac = std::max(0.0, std::min(1.0, frac));
            const int barX = 60, barY = y + 53, barW = kScreenW - 72 - 40;
            ui.rect(barX, barY, barW, 3, colors::panelHi);
            ui.rect(barX, barY, static_cast<int>(barW * frac), 3, colors::accent);
        }
    }
    drawFooter("A Play / Pause / Resume   X Cancel / Delete   B Back   Plus Quit");
}

void App::Impl::renderSettings() {
    drawHeader();
    ui.text("Settings", 36, 84, colors::text, 26, true);
    std::vector<std::pair<std::string, std::string>> lines;
    lines.push_back({"Mode", appletMode
                                 ? "Applet mode (no sound). Quit, hold R on a game, open Home Menu."
                                 : "Full mode (application)"});
    lines.push_back({"Player", "mpv: hardware decode auto (nvtegra), audio ao_hos, stereo, English tracks first"});
    lines.push_back({"Fallback", "A stream with no picture after 12 s retries with software decode"});
    lines.push_back({"Downloads", vidiio::downloads::storageDir()});
    lines.push_back({"Progress", kProgressPath});
    lines.push_back({"Torrents", "Magnets stream to the player through 127.0.0.1 (HTTP(S) trackers only)"});
    lines.push_back({"A", "Select / Play / Pause / Resume a download"});
    lines.push_back({"B", "Back / Stop"});
    lines.push_back({"X", "Search / Subtitles / Download a source / Cancel or delete a download"});
    lines.push_back({"Y", "Show or hide player info / Cancel Up Next / Refresh sources"});
    lines.push_back({"LB / RB", "Switch section: Home, Movies, TV Shows, Anime, Search, Library"});
    lines.push_back({"LB / RB in player", "Skip Intro / Next episode"});
    lines.push_back({"Left / Right", "Switch category or seek 10 s     Up / Down: move or volume"});
    lines.push_back({"Plus", "Quit Vidiio"});
    int y = 124;
    for (const auto& kv : lines) {
        ui.text(kv.first, 36, y, colors::accent, 19, true);
        ui.text(fit(kv.second, kScreenW - 36 - 260, 19, false), 260, y, colors::text, 19);
        y += 34;
    }
    drawFooter("B Back   Plus Quit");
}

void App::Impl::renderSearch() {
    drawHeader();
    // Search bar: A or X opens the Switch on-screen keyboard.
    ui.rect(36, 84, kScreenW - 72, 44, colors::panelHi);
    ui.rect(36, 84, 6, 44, colors::accent);
    const bool hasQuery = !searchQuery.empty();
    ui.text(fit(hasQuery ? searchQuery : std::string("Search movies, TV shows and anime..."),
                kScreenW - 72 - 280, 22, hasQuery),
            60, 94, hasQuery ? colors::text : colors::textDim, 22, hasQuery);
    ui.textRight("A / X  Search", kScreenW - 54, 97, colors::textDim, 18);

    // Filter chips: All / Movies / TV Shows / Anime.
    int fx = 36;
    for (int i = 0; i < kSearchFilterCount; ++i) {
        const bool on = (i == searchFilter);
        const int w = ui.textWidth(kSearchFilters[i], 18, on);
        ui.text(kSearchFilters[i], fx, 140, on ? colors::accent : colors::textDim, 18, on);
        if (on) ui.rect(fx, 163, w, 3, colors::accent);
        fx += w + 30;
    }

    std::shared_ptr<SearchState> st = searchState;
    if (!st) {
        ui.textCenter("Press A or X to search with the keyboard.", kScreenW / 2, 330, colors::textDim, 24);
        drawFooter("A / X Search   LB/RB Switch Section   Plus Quit");
        return;
    }
    std::vector<SearchResult> visible;
    bool loading = false;
    std::string error;
    {
        std::lock_guard<std::mutex> lk(st->m);
        loading = st->loading;
        error = st->error;
        visible.reserve(st->results.size());
        for (const SearchResult& r : st->results) {
            if (searchFilter == 0 ||
                (searchFilter == 1 && !r.anime && r.item.type == "movie") ||
                (searchFilter == 2 && !r.anime && r.item.type == "series") ||
                (searchFilter == 3 && r.anime)) {
                visible.push_back(r);
            }
        }
    }
    if (loading) {
        ui.textCenter("Searching \"" + fit(st->query, 700, 24, true) + "\"...", kScreenW / 2, 340,
                      colors::textDim, 24);
        drawFooter("A / X Search   B Back   Plus Quit");
        return;
    }
    if (resolvingAnime) {
        const std::string title = resolveState ? resolveState->title : std::string();
        ui.textCenter("Finding \"" + fit(title, 800, 24, true) + "\" in the catalog...", kScreenW / 2, 340,
                      colors::text, 24, true);
        drawFooter("Please wait   Plus Quit");
        return;
    }
    const int total = static_cast<int>(visible.size());
    if (total > 0) {
        ui.textRight(std::to_string(total) + (total == 1 ? " result" : " results"), kScreenW - 36, 142,
                     colors::textDim, 16);
    }
    if (total == 0) {
        const std::string msg = st->query.empty()
                                    ? std::string("Type something to search.")
                                    : (error.empty() ? std::string("No results in this filter.") : error);
        ui.textCenter(fit(msg, 1000, 24, false), kScreenW / 2, 340, colors::warn, 24);
        drawFooter("A / X Search   Left/Right Filter   B Back   Plus Quit");
        return;
    }
    const int sel = std::max(0, std::min(total - 1, searchSel));
    const int scroll = searchScroll;
    for (int r = 0; r < kRowsSearch; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const SearchResult& res = visible[static_cast<size_t>(i)];
        const MediaItem row = res.anime ? animeAsRow(res.ani) : res.item;
        drawItemRow(row, i == sel, 178 + r * 62, true);
    }
    drawFooter("A Open   A / X Search   Left/Right Filter   B Back   Plus Quit");
}

void App::Impl::renderDetail() {
    drawHeader();
    ui.text(fit(detailItem.name, kScreenW - 72, 26, true), 36, 82, colors::text, 26, true);
    std::string line = "Select an episode";
    if (!detailItem.releaseInfo.empty()) line += "  ·  " + detailItem.releaseInfo;
    ui.text(fit(line, kScreenW - 72, 20, false), 36, 120, colors::textDim, 20);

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
        int y = 156 + r * 60;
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
    drawHeader();
    ui.text("Addons", 36, 82, colors::text, 26, true);
    ui.text("Enable or disable the addons asked for streams", 36, 118, colors::textDim, 20);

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
        int y = 152 + r * 58;
        ui.rect(36, y, kScreenW - 72, 52, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(36, y, 6, 52, colors::accent);
        std::string name = e.manifest.name.empty() ? e.manifest.id : e.manifest.name;
        ui.text(fit(name, kScreenW - 72 - 48 - 90, 22, selected), 60, y + 12,
                e.enabled ? colors::text : colors::textDim, 22, selected);
        ui.textRight(e.enabled ? "[ON]" : "[OFF]", kScreenW - 36 - 18, y + 14,
                     e.enabled ? colors::good : colors::bad, 20, true);
    }
    drawFooter("A Toggle   B Back   Plus Quit");
}

void App::Impl::renderSources() {
    drawHeader();
    ui.text(fit(sourceTitle, kScreenW - 72 - 150, 26, true), 36, 82, colors::text, 26, true);
    ui.textRight(sourceType == "series" ? "[Series]" : "[Movie]", kScreenW - 36, 86, colors::textDim, 18);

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
    ui.text(info, 36, 118, colors::textDim, 20);
    const double resumeAt = progress.resumePosition(sourceId);
    if (resumeAt > 0.0) {
        ui.textRight("Resume at " + fmtTime(resumeAt), kScreenW - 36, 118, colors::accent, 20, true);
    }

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
        int y = 148 + r * 68;
        ui.rect(rowX, y, rowW, 62, selected ? colors::panelHi : colors::panel);
        if (selected) ui.rect(rowX, y, 6, 62, colors::accent);

        SDL_Color badgeColor = colors::textDim;
        switch (s.health.status) {
            case SourceStatus::WORKING: badgeColor = colors::good; break;
            case SourceStatus::CHECKING: badgeColor = colors::warn; break;
            case SourceStatus::DEAD: badgeColor = colors::bad; break;
            default: badgeColor = colors::textDim; break;
        }
        ui.text(sourceStatusLabel(s.health.status), 56, y + 9, badgeColor, 18, true);

        ui.text(fit(s.serverName, nameW, 22, selected), nameX, y + 6, colors::text, 22, selected);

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
        drawFooter("A Play torrent stream   Y Refresh   B Back   Plus Quit");
    } else {
        drawFooter("A Play   X Download   Y Refresh   B Back   Plus Quit");
    }
}

void App::Impl::renderOsk() {
    ui.rect(0, kHeaderH, kScreenW, kFooterY - kHeaderH, {12, 14, 20, 252});
    ui.text(oskTitle, 112, 92, colors::accent, 26, true);
    ui.textRight("On-screen keyboard", kScreenW - 112, 98, colors::textDim, 18);
    ui.rect(112, 132, kScreenW - 224, 54, colors::panelHi);
    ui.rect(112, 132, 6, 54, colors::accent);
    const std::string shown = oskText.empty() ? std::string("Type a title...") : oskText + "_";
    ui.text(fit(shown, kScreenW - 224 - 40, 24, !oskText.empty()), 134, 145,
            oskText.empty() ? colors::textDim : colors::text, 24, !oskText.empty());

    const int keyW = 72, gap = 10, rowH = 60, rowGap = 12;
    const int gridW = 13 * keyW + 12 * gap;
    const int gx = (kScreenW - gridW) / 2;
    for (int r = 0; r < kOskLetterRows; ++r) {
        const int len = static_cast<int>(std::strlen(kOskRows[r]));
        for (int c = 0; c < len; ++c) {
            const int x = gx + c * (keyW + gap);
            const int y = 206 + r * (rowH + rowGap);
            const bool sel = (oskRow == r && oskCol == c);
            ui.rect(x, y, keyW, rowH, sel ? colors::accent : colors::panel);
            std::string lbl(1, kOskRows[r][c]);
            if (lbl == " ") lbl = "Space";
            const int tw = ui.textWidth(lbl, 24, true);
            ui.text(lbl, x + (keyW - tw) / 2, y + 16, sel ? SDL_Color{12, 14, 20, 255} : colors::text, 24,
                    true);
        }
    }

    const int actW = 180, actGap = 16;
    const int actTotal = kOskActionCount * actW + (kOskActionCount - 1) * actGap;
    const int ax0 = (kScreenW - actTotal) / 2;
    const int ay = 206 + kOskLetterRows * (rowH + rowGap) + 6;
    for (int c = 0; c < kOskActionCount; ++c) {
        const int x = ax0 + c * (actW + actGap);
        const bool sel = (oskRow == kOskLetterRows && oskCol == c);
        ui.rect(x, ay, actW, rowH, sel ? colors::accent : colors::panel);
        const int tw = ui.textWidth(kOskActions[c], 22, true);
        ui.text(kOskActions[c], x + (actW - tw) / 2, ay + 16,
                sel ? SDL_Color{12, 14, 20, 255} : colors::text, 22, true);
    }
    drawFooter("A Select key   X Backspace   Y Space   B Cancel   Plus Quit");
}

void App::Impl::renderPlayer() {
    if (torrentActive && torrentDrawStage == 0) {
        torrentDrawStage = 1;
        char fp[40];
        std::snprintf(fp, sizeof(fp), "%llx", static_cast<unsigned long long>(
                                                 reinterpret_cast<uintptr_t>(__builtin_frame_address(0))));
        applog::info("player", std::string("torrent wait screen: drawing the first frame, nwValid=") +
                                   (nwindowIsValid(nwindowGetDefault()) ? "1" : "0") + " fp=" + fp);
    }
    ui.rect(0, 0, kScreenW, kScreenH, {0, 0, 0, 255});

    const uint8_t* px = nullptr;
    int stride = 0;
    int fw = 0, fh = 0;
    bool ok = player.renderFrame(&px, &stride, &fw, &fh);
    if (ok && px && fw > 0 && fh > 0) {
        if (!videoTex || videoTexW != fw || videoTexH != fh) {
            if (videoTex) SDL_DestroyTexture(videoTex);
            videoTex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, fw, fh);
            videoTexW = fw;
            videoTexH = fh;
            if (videoTex) {
                SDL_SetTextureBlendMode(videoTex, SDL_BLENDMODE_NONE);
                SDL_SetTextureScaleMode(videoTex, SDL_ScaleModeLinear);
            }
        }
        if (videoTex) {
            SDL_UpdateTexture(videoTex, nullptr, px, stride);
            SDL_RenderCopy(renderer, videoTex, nullptr, nullptr);
        }
    } else if (playerError.empty()) {
        if (torrentActive) {
            const TorrentStream::Status ts = TorrentStream::instance().status();
            std::string line = "Torrent: " + ts.phase;
            if (!ts.name.empty()) line += "  ·  " + ts.name;
            std::string line2 = std::to_string(ts.peers) + " peers  ·  " + std::to_string(ts.progressPct) +
                                "% of file";
            if (ts.speedKBps > 0.0) {
                char buf[48];
                std::snprintf(buf, sizeof(buf), "  ·  %.0f KB/s", ts.speedKBps);
                line2 += buf;
            }
            if (ts.totalBytes > 0) line2 += "  ·  " + formatBytes(ts.totalBytes);
            ui.textCenter(fit(line, 1100, 26, true), kScreenW / 2, 316, colors::text, 26, true);
            ui.textCenter(fit(line2, 1000, 22, false), kScreenW / 2, 358, colors::textDim, 22);
            ui.textCenter("Video comes from torrent peers. Press B to stop.", kScreenW / 2, 404,
                          colors::textDim, 18);
            if (torrentDrawStage == 1) {
                torrentDrawStage = 2;
                applog::info("player", "torrent wait screen: status texts drawn");
            }
        } else {
            ui.textCenter("Loading stream...", kScreenW / 2, 340, colors::textDim, 26);
        }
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
    if (showHud || paused || subMenuOpen) {
        ui.rect(0, 0, kScreenW, 70, {16, 18, 24, 255});
        ui.text(fit(playerTitle, 860, 24, true), 36, 18, colors::text, 24, true);
        ui.textRight(fit(playerSub, 320, 18, false), kScreenW - 36, 22, colors::textDim, 18);
        std::string subLine = "Subtitles: " + (subtitleLabel.empty() ? std::string("none") : subtitleLabel);
        ui.textRight(fit(subLine, 600, 16, false), kScreenW - 36, 46, colors::textDim, 16);

        ui.rect(0, kFooterY, kScreenW, kFooterH, colors::panel);
        ui.rect(0, kFooterY, kScreenW, 2, colors::panelHi);
        std::string times = fmtTime(player.position()) + " / " + fmtTime(player.duration());
        ui.text(times, 36, kFooterY + 8, colors::text, 22, true);
        if (sourceType == "series" && sourceEpisode > 0) {
            ui.text(upnext::seasonEpisodeCode(sourceSeason, sourceEpisode), 230, kFooterY + 12,
                    colors::accent, 18, true);
        }
        std::string hints = "A Pause  B Stop  X Subtitles  Y HUD  LB Skip Intro  RB Next  "
                            "Left/Right -10s/+10s  Up/Down Volume " +
                            std::to_string(volume);
        ui.text(fit(hints, kScreenW - 72, 17, false), 36, kFooterY + 38, colors::textDim, 17);
    }

    if (audioWarnLogged) {
        ui.rect(0, 70, kScreenW, 38, {48, 32, 12, 235});
        ui.textCenter("No sound: no audio device. Quit and hold R on a game to start Vidiio in full mode.",
                      kScreenW / 2, 79, colors::warn, 19, true);
    } else if (hudNoticeTimer > 0.0f && !hudNotice.empty()) {
        ui.textCenter(fit(hudNotice, 800, 22, true), kScreenW / 2, 84, colors::text, 22, true);
    }

    if (paused) {
        ui.rect(kScreenW / 2 - 130, 330, 260, 64, colors::panel);
        ui.rect(kScreenW / 2 - 130, 330, 260, 4, colors::accent);
        ui.textCenter("Paused", kScreenW / 2, 348, colors::text, 28, true);
    }

    if (sourceType == "series" && skipIntro.visible() && !paused) {
        const int bx = kScreenW - 300, by = 92, bw = 264, bh = 54;
        ui.rect(bx, by, bw, bh, {16, 18, 24, 235});
        ui.rect(bx, by, 6, bh, colors::accent);
        ui.text("Skip Intro", bx + 22, by + 7, colors::text, 22, true);
        ui.text("Press LB", bx + 22, by + 32, colors::textDim, 16);
    }

    if (upNext.phase() == upnext::Phase::Showing && !paused) {
        int ns = 0, ne = 0;
        std::string nName;
        if (computeNextEpisode(ns, ne, nName)) {
            const int pw = 400, ph = 150;
            const int px0 = kScreenW - pw - 36, py0 = kFooterY - ph - 18;
            ui.rect(px0, py0, pw, ph, {16, 18, 24, 240});
            ui.rect(px0, py0, pw, 4, colors::accent);
            ui.text("Up Next", px0 + 20, py0 + 16, colors::accent, 22, true);
            std::string epLine = upnext::seasonEpisodeCode(ns, ne) +
                                 (nName.empty() ? std::string() : "  " + nName);
            ui.text(fit(epLine, pw - 40, 20, true), px0 + 20, py0 + 48, colors::text, 20, true);
            ui.text("Playing in " + std::to_string(upNext.remainingSeconds()) + " s", px0 + 20, py0 + 78,
                    colors::textDim, 20);
            ui.text("RB Play now    Y Dismiss", px0 + 20, py0 + 110, colors::textDim, 18);
        }
    }

    if (player.isEof() && !paused) {
        int ns = 0, ne = 0;
        std::string nName;
        if (!computeNextEpisode(ns, ne, nName)) {
            ui.textCenter("Ended - returning to sources...", kScreenW / 2, 136, colors::warn, 22);
        }
    }

    if (subMenuOpen) {
        const int total = static_cast<int>(subtitleTracks.size()) + 1;
        const int visible = std::min(total, 8);
        const int pw = 560, rowH = 42, headH = 50, footH = 34;
        const int ph = headH + visible * rowH + footH;
        const int px0 = kScreenW - pw - 36, py0 = 116;
        const int scroll = std::max(0, std::min(subMenuScroll, std::max(0, total - visible)));
        ui.rect(px0, py0, pw, ph, {16, 18, 24, 245});
        ui.rect(px0, py0, pw, 4, colors::accent);
        ui.text("Subtitles", px0 + 20, py0 + 14, colors::text, 24, true);
        ui.textRight("B or X Close", px0 + pw - 20, py0 + 20, colors::textDim, 16);
        for (int r = 0; r < visible; ++r) {
            const int i = scroll + r;
            if (i >= total) break;
            const int ry = py0 + headH + r * rowH;
            const bool rowSelected = (i == subMenuSel);
            if (rowSelected) ui.rect(px0 + 8, ry, pw - 16, rowH - 4, colors::panelHi);
            std::string label = "Off";
            if (i > 0) {
                const int trackIndex = i - 1;
                label = formatSubtitleLabel(subtitleTracks[static_cast<size_t>(trackIndex)]);
                if (trackIndex == subtitleIndex) label = "* " + label;
            }
            ui.text(fit(label, pw - 44, 20, rowSelected), px0 + 22, ry + 8,
                    rowSelected ? colors::text : colors::textDim, 20, rowSelected);
        }
        const int footY = py0 + headH + visible * rowH + 8;
        ui.text("A Select", px0 + 20, footY, colors::textDim, 16);
        ui.textRight(std::to_string(subMenuSel + 1) + " / " + std::to_string(total), px0 + pw - 20, footY,
                     colors::textDim, 16);
    }
    if (torrentActive && torrentDrawStage == 2) {
        torrentDrawStage = 3;
        applog::info("player", std::string("torrent wait screen: full frame drawn (before present), nwValid=") +
                                   (nwindowIsValid(nwindowGetDefault()) ? "1" : "0"));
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
