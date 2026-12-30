// Vidiio for Nintendo Switch: screens, input, background jobs and drawing.

#include "app.h"

#include "download_engine.h"
#include "keyboard.h"
#include "logo_anime.h"
#include "player.h"
#include "posters.h"
#include "torrentstream.h"
#include "ui.h"

#include "core/addons.h"
#include "core/anime_matches.h"
#include "core/animeprefs.h"
#include "core/anilist.h"
#include "core/arcprogress.h"
#include "core/cinemeta.h"
#include "core/curl_http.h"
#include "core/downloads.h"
#include "core/edition.h"
#include "core/favorites.h"
#include "core/framestats.h"
#include "core/log.h"
#include "core/nami.h"
#include "core/onepace.h"
#include "core/progress.h"
#include "core/stallguard.h"
#include "core/strutil.h"
#include "core/subtitles.h"
#include "core/theme.h"
#include "core/tmdb.h"
#include "core/upnext.h"
#include "core/verifier.h"
#include "core/watchguide.h"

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
constexpr int kHeaderH = 64;
constexpr int kNavH = 74;            // Android-style bottom navigation bar
constexpr int kContentBottom = 612;  // content stops above the hint line and nav bar

constexpr int kRowsEpisodes = 5;
constexpr int kRowsLibrary = 6;
constexpr int kRowsDownloads = 8;
constexpr int kRowsAddons = 8;
constexpr int kRowsSources = 6;
constexpr int kRowsSettings = 6;
constexpr int kRowsTorrentFiles = 6;
constexpr int kGridCols = 6;  // poster grid columns on the 1280x720 screen

// Vidiio Anime sources: page 1 starts checking after this short settle (so the fastest
// addons fill the first 10 links), and inconclusive links get one more probe after this.
constexpr int kAnimePage1SettleMs = 1200;
constexpr int kAnimeRetryDelayMs = 300;

// Vidiio Anime: the embedded One Piece emblem on the boot screen and the Home header.
constexpr int kBootLogoSize = 200;
constexpr int kHomeLogoSize = 48;
constexpr int kLogoRim = 5;  // accent ring around the boot emblem

// Every file the app writes lives in the sdmc:/switch/vidiio/ data folder (kDataDir in
// core/edition.h). Older builds wrote them directly into sdmc:/switch/; sdmigrate moves
// them into the folder at start.
constexpr const char* kProgressPath = "sdmc:/switch/vidiio/progress.json";
constexpr const char* kFavoritesPath = "sdmc:/switch/vidiio/favorites.json";
constexpr const char* kAnimeMatchesPath = "sdmc:/switch/vidiio/anime_matches.json";  // chosen anime stream matches
constexpr const char* kArcProgressPath = "sdmc:/switch/vidiio/anime_arcs.json";  // Vidiio Anime: finished One Pace episodes
constexpr const char* kAnimePrefsPath = "sdmc:/switch/vidiio/anime_settings.txt";  // Vidiio Anime: Subbed/Dubbed/Both + Best stream
constexpr const char* kAddonListPath = "sdmc:/switch/vidiio/addons.json";  // cached online add-on list
// Online add-on list for Library > Add-ons > Update: edit switch/addons.json on GitHub master
// to add, remove or fix add-on URLs without a new NRO build.
constexpr const char* kAddonListUrl =
    "https://raw.githubusercontent.com/ominixisboss/vidiio/master/switch/addons.json";
// The theme file path comes from core/edition.h: each NRO keeps its own theme file.

constexpr float kScreenFadeSec = 0.16f;  // short fade-in after a screen change

constexpr float kRepeatDelay = 0.35f;
constexpr float kRepeatRate = 0.09f;

enum class Screen {
    Boot, Home, Movies, TvShows, Anime, Search, Library, Downloads, Addons, Settings, Detail, Sources,
    Favorites, Guide, Player
};

// Top-level sections in the header tab strip (same order as the Android phone bottom bar).
struct TabDef {
    Screen screen;
    const char* label;
};
const TabDef kTabs[] = {
#ifdef VIDIIO_ANIME_EDITION
    // Vidiio Anime (Switch only): anime sections only, in the Crunchyroll-style top tab bar.
    {Screen::Home, "Home"},   {Screen::Anime, "Browse"}, {Screen::Search, "Search"},
    {Screen::Library, "Library"},
#else
    {Screen::Home, "Home"},   {Screen::Movies, "Movies"}, {Screen::TvShows, "TV Shows"},
    {Screen::Anime, "Anime"}, {Screen::Search, "Search"}, {Screen::Library, "Library"},
#endif
};
constexpr int kTabCount = static_cast<int>(sizeof(kTabs) / sizeof(kTabs[0]));

bool isSection(Screen s) {
    for (int i = 0; i < kTabCount; ++i) {
        if (kTabs[i].screen == s) return true;
    }
    return false;
}

// Themes offered by this NRO: the original 10 in the main app, all 16 (with the six
// Switch-only themes) in the Vidiio Anime NRO.
int editionThemeCount() { return kAnimeEdition ? themeCount() : themeStandardCount(); }

// One tappable area on the screen. The render pass records them every frame; a touch tap
// walks the list backwards (last drawn = on top) and runs the action.
enum TouchAction : int {
    TA_None = 0,
    TA_Nav,
    TA_SearchBar,
    TA_HomeCard,
    TA_RemoveProgress,
    TA_BrowseTab,
    TA_BrowseCard,
    TA_AnimeTab,
    TA_AnimeCard,
    TA_SearchFilter,
    TA_SearchCard,
    TA_DetailFavorite,
    TA_DetailPlay,
    TA_DetailEpisode,
    TA_DetailSeason,
    TA_DetailWatched,
    TA_DetailArcWatched,
    TA_DetailTab,
    TA_DetailLink,
    TA_AnimeMatchPick,
    TA_AnimeMatchPickRow,
    TA_AnimeMatchClose,
    TA_LibraryRow,
    TA_FavFilter,
    TA_FavCard,
    TA_FavRemove,
    TA_DlRow,
    TA_AddonRow,
    TA_UpdateAddons,
    TA_SourcesCard,
    TA_SourcesPage,
    TA_RefreshSources,
    TA_SettingsRow,
    TA_ThemePick,
    TA_TorrentFile,
    TA_TorrentFileCancel,
    TA_OskKey,
    TA_OskAction,
    TA_PlayerToggleHud,
    TA_PlayerPlay,
    TA_PlayerBack,
    TA_PlayerSubtitles,
    TA_PlayerAudio,
    TA_PlayerFiles,
    TA_PlayerLock,
    TA_PlayerBack10,
    TA_PlayerFwd10,
    TA_PlayerSkipIntro,
    TA_PlayerNext,
    TA_SubRow,
    TA_SubClose,
    TA_AudioRow,
    TA_AudioClose,
    TA_UpNextPlay,
    TA_UpNextDismiss,
    TA_OpenGuide,
    TA_GuideRow,
    TA_GuideStart
};

struct TouchTarget {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    int action = TA_None;
    int a = 0;
    int b = 0;
};

FavoriteEntry favoriteFromItem(const MediaItem& item) {
    FavoriteEntry e;
    e.id = item.id;
    // AniList cards carry type "anime": keep it so My List opens the AniList details page.
    e.type = item.type == "anime" ? "anime" : (item.type == "series" ? "series" : "movie");
    e.name = item.name;
    e.poster = item.poster;
    e.releaseInfo = item.releaseInfo;
    e.imdbRating = item.imdbRating;
    e.description = item.description;
    return e;
}

#ifdef VIDIIO_ANIME_EDITION
// True when the id is only digits: AniList ids look like this ("12345"), while IMDb
// (Cinemeta) ids start with "tt" and One Pace ids start with "pp_".
bool allDigitsId(const std::string& id) {
    if (id.empty()) return false;
    for (char c : id) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}
#endif

MediaItem mediaFromFavorite(const FavoriteEntry& f) {
    MediaItem it;
    it.id = f.id;
    it.type = f.type.empty() ? "movie" : f.type;
#ifdef VIDIIO_ANIME_EDITION
    // AniList favorites saved by older Vidiio Anime builds (type "series" or "movie", id
    // only digits) open the AniList Details page again.
    if (allDigitsId(f.id)) it.type = "anime";
#endif
    it.name = f.name;
    it.poster = f.poster;
    it.releaseInfo = f.releaseInfo;
    it.imdbRating = f.imdbRating;
    it.description = f.description;
    return it;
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

// Anime section tabs: the One Pace section first, then AniList sections, popular genres and
// the catalogues of the Nami Catalogs add-on.
struct AnimeTab {
    const char* label;     // nullptr for a Nami tab: its Nami catalogue label is used
    AnimeSection section;  // used when genre is null
    const char* genre;     // non-null: fetchAnimeGenre
    bool onePace = false;  // One Pace: catalogues of the two bundled One Pace addons
    int namiIndex = -1;    // >= 0: index into namiCatalogs()
};

const AnimeTab kAnimeTabs[] = {
    {"One Pace", AnimeSection::Trending, nullptr, true},
    {"Trending", AnimeSection::Trending, nullptr},      {"Popular", AnimeSection::Popular, nullptr},
    {"Top Rated", AnimeSection::TopRated, nullptr},     {"This Season", AnimeSection::ThisSeason, nullptr},
    {"Next Season", AnimeSection::NextSeason, nullptr}, {"Airing", AnimeSection::Airing, nullptr},
    {"Action", AnimeSection::Trending, "Action"},       {"Romance", AnimeSection::Trending, "Romance"},
    {"Comedy", AnimeSection::Trending, "Comedy"},      {"Fantasy", AnimeSection::Trending, "Fantasy"},
    {"Drama", AnimeSection::Trending, "Drama"},        {"Sci-Fi", AnimeSection::Trending, "Sci-Fi"},
    // Nami Catalogs (built-in anime catalogue add-on): its catalogues follow the AniList tabs.
    {nullptr, AnimeSection::Trending, nullptr, false, 0},  {nullptr, AnimeSection::Trending, nullptr, false, 1},
    {nullptr, AnimeSection::Trending, nullptr, false, 2},  {nullptr, AnimeSection::Trending, nullptr, false, 3},
    {nullptr, AnimeSection::Trending, nullptr, false, 4},  {nullptr, AnimeSection::Trending, nullptr, false, 5},
    {nullptr, AnimeSection::Trending, nullptr, false, 6},  {nullptr, AnimeSection::Trending, nullptr, false, 7},
    {nullptr, AnimeSection::Trending, nullptr, false, 8},  {nullptr, AnimeSection::Trending, nullptr, false, 9},
    {nullptr, AnimeSection::Trending, nullptr, false, 10},
};
constexpr int kAnimeTabCount = static_cast<int>(sizeof(kAnimeTabs) / sizeof(kAnimeTabs[0]));
constexpr int kAnimeMaxTabs = 32;     // size of the animeStates tab cache
constexpr int kAnimeOnePaceTab = 0;   // the One Pace section leads the Anime screen
constexpr int kAnimeTrendingTab = 1;  // AniList Trending: also the Home "Trending Anime" shelf

// Label of one Anime tab: the Nami catalogue label for Nami tabs, the table label otherwise.
std::string animeTabLabel(int tab) {
    if (tab < 0 || tab >= kAnimeTabCount) return std::string();
    const int nami = kAnimeTabs[tab].namiIndex;
    if (nami >= 0 && nami < static_cast<int>(namiCatalogs().size())) {
        return namiCatalogs()[static_cast<size_t>(nami)].label;
    }
    return kAnimeTabs[tab].label ? kAnimeTabs[tab].label : std::string();
}

#ifdef VIDIIO_ANIME_EDITION
constexpr int kSearchFilterCount = 3;
const char* const kSearchFilters[kSearchFilterCount] = {"All", "Anime", "One Pace"};
#else
constexpr int kSearchFilterCount = 4;
const char* const kSearchFilters[kSearchFilterCount] = {"All", "Movies", "TV Shows", "Anime"};
#endif

// In-app on-screen keyboard (used when the system keyboard applet cannot open).
constexpr int kOskLetterRows = 3;
const char* const kOskRows[kOskLetterRows] = {"ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "0123456789 -."};
constexpr int kOskActionCount = 5;
const char* const kOskActions[kOskActionCount] = {"Space", "Backspace", "Clear", "Search", "Close"};
constexpr float kOskSearchDelay = 0.4f;  // pause in typing before the in-app keyboard searches

int oskRowLen(int row) {
    if (row >= 0 && row < kOskLetterRows) return static_cast<int>(std::strlen(kOskRows[row]));
    return kOskActionCount;
}

struct ManifestsState {
    std::mutex m;
    std::vector<AddonManifest> manifests;
    std::atomic<bool> done{false};
};

// Library > Add-ons > Update: fetches the online add-on list, saves it to the SD card and
// reloads every manifest. update() applies the result on the main thread.
struct AddonsUpdateState {
    std::mutex m;
    std::atomic<bool> done{false};
    bool onlineList = false;  // the online list was reached and used for these manifests
    std::vector<std::string> urls;
    std::vector<AddonManifest> manifests;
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

// One Pace section: titles from the two bundled One Pace addons.
struct OnePaceCatalogState {
    std::mutex m;
    bool loading = true;
    std::string error;
    std::vector<OnePaceTitle> items;
};

// One Pace meta of one title for the One Piece Watch Guide (Vidiio Anime).
struct GuidePaceTitle {
    std::string seriesId;  // "pp_onepace", "pp_onepacee", "pp_muhnpace", ...
    std::string name;      // add-on title ("One Pace", "Muhn Pace", ...)
    std::vector<Episode> episodes;
    std::vector<std::pair<int, std::string>> seasonNames;
};

// One Pace metas for the One Piece Watch Guide: one per One Pace title the viewer has
// finished episodes in, behind the merged finished / in progress marks and the title the
// guide opens for an arc.
struct GuidePaceState {
    std::mutex m;
    bool done = false;
    std::vector<std::string> ids;        // title ids the fetch covers
    std::vector<GuidePaceTitle> titles;  // metas that loaded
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

// AniList detail for the anime detail page: episodes and official watch links.
struct AnimeDetailState {
    std::mutex m;
    bool loading = true;
    AnimeDetail detail;
    int pendingSeason = 0;  // season number to open on (set when the full season list is ready)
    bool mergedFromCinemeta = false;  // episode rows carry Cinemeta season/episode numbers
};

// A matched Cinemeta entry for an anime, kept for streams and My List (worker -> UI thread).
struct AnimeMatchState {
    std::mutex m;
    bool done = false;
    bool ok = false;
    MediaItem item;
    std::vector<Episode> cinemetaEpisodes;  // season/episode numbers for the stream add-ons
};

// "Change match" picker: TMDB candidates for the open AniList title (worker -> UI thread).
struct AnimeMatchPickerState {
    std::mutex m;
    bool loading = true;
    std::vector<TmdbCandidate> candidates;
    std::string error;
};

// Result of a picked candidate: the new match, its Cinemeta episodes and the rebuilt episode
// list. The UI thread copies it into the detail and match state and saves it on the SD card.
struct AnimeMatchApplyState {
    std::mutex m;
    bool done = false;
    bool ok = false;
    MediaItem item;
    std::vector<Episode> episodes;       // Cinemeta episodes of the new match
    std::vector<AnimeEpisode> fullList;  // rebuilt episode list; empty keeps the current list
    int openedSeason = 1;
    bool merged = false;  // true when fullList rows carry Cinemeta season/episode numbers
    std::string error;
};

// Nami Catalogs title open: the Nami meta fetch that resolves the AniList id and the IMDb
// id of a catalogue item runs in the background; the main loop opens the details page.
struct NamiOpenState {
    std::mutex m;
    bool done = false;
    bool ok = false;
    AnimeItem anime;  // resolved AniList item (imdbId filled when the Nami meta has one)
};

struct DetailState {
    std::mutex m;
    bool loading = true;
    std::string error;
    std::vector<Episode> episodes;
    // One Pace only: arc names by season number, and the add-on's title, poster and synopsis.
    std::vector<std::pair<int, std::string>> seasonNames;
    std::string title;
    std::string poster;
    std::string description;
};

// One row of the Settings list: a label and its current value.
struct SettingRow {
    std::string label;
    std::string value;
};

// Search result filters. The main Vidiio app filters movies, TV shows and anime; the
// Switch-only Vidiio Anime NRO filters anime and One Pace titles.
bool searchResultMatches(int filter, const SearchResult& r) {
#ifdef VIDIIO_ANIME_EDITION
    if (filter == 0) return true;
    if (filter == 1) return r.anime;
    if (filter == 2) return !r.anime && isOnePaceId(r.item.id);
    return true;
#else
    if (filter == 0) return true;
    if (filter == 1) return !r.anime && r.item.type == "movie";
    if (filter == 2) return !r.anime && r.item.type == "series";
    if (filter == 3) return r.anime;
    return true;
#endif
}

// My List filters. The main app filters movies and series; the Switch-only anime NRO
// filters anime and One Pace titles.
bool favoriteMatchesFilter(int filter, const FavoriteEntry& f) {
#ifdef VIDIIO_ANIME_EDITION
    if (filter == 0) return true;
    if (filter == 1) return !isOnePaceId(f.id);
    if (filter == 2) return isOnePaceId(f.id);
    return true;
#else
    if (filter == 1 && f.type != "movie") return false;
    if (filter == 2 && f.type == "movie") return false;
    return true;
#endif
}

// Vidiio Anime: the favorites file is shared with Vidiio, so movie and TV favorites saved
// by the main app are in it. My List and the Home My List shelf show One Pace titles
// (pp_ ids) and AniList titles (type "anime", or an older save with only a numeric id)
// only; IMDb ids ("tt...") are skipped there.
bool favoriteInAnimeEdition(const FavoriteEntry& f) {
#ifdef VIDIIO_ANIME_EDITION
    return isOnePaceId(f.id) || f.type == "anime" || allDigitsId(f.id);
#else
    (void)f;
    return true;
#endif
}

#ifdef VIDIIO_ANIME_EDITION
const char* const kFavoriteFilters[3] = {"All", "Anime", "One Pace"};
#else
const char* const kFavoriteFilters[3] = {"All", "Movies", "TV Shows"};
#endif

// Video files a multi-file torrent can play, in torrent order. Files over 4 GB are left
// out (the Switch player cannot play them). When no file has a video extension (unusual
// containers), every non-empty file under the limit is offered instead.
std::vector<TorrentStream::FileEntry> torrentPlayableFiles(
    const std::vector<TorrentStream::FileEntry>& all) {
    std::vector<TorrentStream::FileEntry> out;
    for (const TorrentStream::FileEntry& f : all) {
        if (f.size > 0 && f.size <= kMaxPlayableStreamBytes && f.isVideo) out.push_back(f);
    }
    if (!out.empty()) return out;
    for (const TorrentStream::FileEntry& f : all) {
        if (f.size > 0 && f.size <= kMaxPlayableStreamBytes) out.push_back(f);
    }
    return out;
}

struct AddonEntry {
    AddonManifest manifest;
    bool enabled = true;
};

struct SourcesState {
    enum Stage { Fetching = 0, Verifying = 1, Done = 2 };
    std::mutex m;
    Stage stage = Fetching;
    std::string error;
    int progressDone = 0;  // Verifying (Vidiio): links checked / total
    int progressTotal = 0;
    int addonsDone = 0;    // Fetching: stream addons that answered / addons asked
    int addonsTotal = 0;
    bool fetchDone = false;  // every addon answered (or the fetch ended)
    // Vidiio Anime: links are checked 10 at a time, one page on its own.
    bool checkRunning = false;  // the page-check worker is active
    int retryJobs = 0;          // background retry passes still running
    int lockedPages = 0;        // pages requested at least once: their links keep their place
    std::vector<unsigned char> pageState;  // per page: 0 = not checked, 1 = queued or checking, 2 = checked
    std::chrono::steady_clock::time_point pageOneAt;  // page 1 starts checking at this time
    std::vector<StreamSource> sources;
};

// Vidiio Anime page-check helpers: the caller holds st.m.
int sourcePages(const SourcesState& st) {
    return sourcePageCount(static_cast<int>(st.sources.size()));
}
void syncSourcePages(SourcesState& st) {
    const size_t pages = static_cast<size_t>(sourcePages(st));
    if (st.pageState.size() < pages) st.pageState.resize(pages, 0);
}
unsigned char sourcePageState(const SourcesState& st, int page) {
    if (page < 0 || page >= static_cast<int>(st.pageState.size())) return 0;
    return st.pageState[static_cast<size_t>(page)];
}
bool sourceCheckBusy(const SourcesState& st) {
    return st.checkRunning || st.retryJobs > 0;
}
void copySourceResult(StreamSource& dst, const StreamSource& src) {
    dst.health = src.health;
    dst.isM3u8 = src.isM3u8;
    dst.isTorrent = src.isTorrent;
    dst.seeders = src.seeders;
}
// Write one probe answer onto its link (matched by URL) in the page starting at first.
// The caller holds st.m: a sort by a late addon or a retry cannot misplace it.
void applyPageResult(SourcesState& st, int first, const StreamSource& checked) {
    const int total = static_cast<int>(st.sources.size());
    const int last = std::min(total, first + kAnimeSourcesPageSize);
    for (int i = std::max(0, first); i < last; ++i) {
        StreamSource& dst = st.sources[static_cast<size_t>(i)];
        if (dst.url != checked.url) continue;
        copySourceResult(dst, checked);
    }
}

struct SubtitleState {
    std::mutex m;
    bool done = false;
    bool applied = false;  // UI thread: the first track was auto-selected or the user chose one
    int failed = 0;        // addon requests that failed (network error, HTTP error, empty body)
    int total = 0;         // addons asked for subtitles
    std::vector<SubtitleTrack> tracks;
};

// A subtitle track stored inside the stream file itself (mpv track-list).
struct EmbeddedSubtitle {
    int id = -1;  // mpv track id
    std::string lang;
    std::string title;
    std::string codec;
};

// "English · Embedded", "English · SDH · Embedded", ...
std::string embeddedSubtitleLabel(const EmbeddedSubtitle& s) {
    std::string out;
    if (!s.lang.empty()) out = subtitleLanguageName(s.lang);
    if (!s.title.empty()) {
        if (!out.empty()) out += " · ";
        out += s.title;
    }
    if (out.empty()) out = s.codec.empty() ? std::string("Subtitle") : s.codec;
    return out + " · Embedded";
}

// "Japanese", "English · 5.1", "Audio 2": one line for the player's audio picker.
std::string audioTrackLabel(const Player::AudioTrackInfo& t, int index) {
    std::string out;
    if (!t.lang.empty()) {
        const std::string lang = subtitleLanguageName(t.lang);
        if (lang != "Unknown") out = lang;
    }
    if (!t.title.empty()) {
        if (!out.empty()) out += " · ";
        out += t.title;
    }
    if (out.empty()) out = "Audio " + std::to_string(index + 1);
    return out;
}

// Number of addons that fetchSubtitles() asks for subtitles: has the resource and the type.
int subtitleAddonCount(const std::vector<AddonManifest>& addons, const std::string& type) {
    int n = 0;
    for (const AddonManifest& a : addons) {
        if (!a.hasResource("subtitles")) continue;
        if (!a.types.empty() && !a.hasType(type)) continue;
        ++n;
    }
    return n;
}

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

// Add-on video id of one episode in a One Pace episode list ("RO_1"), or "".
std::string onePaceVideoIdFromEpisodes(const std::vector<Episode>& eps, int season, int episode) {
    for (const Episode& e : eps) {
        if (e.season == season && e.episode == episode) return e.id;
    }
    return std::string();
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
        case Screen::Favorites: return "MyList";
        case Screen::Guide: return "Guide";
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

// Nami Catalogs title as an AnimeItem row: namiId marks it for the Nami meta lookup that
// resolves its AniList id (and exact IMDb id) when the title opens.
AnimeItem namiAsAnimeRow(const NamiItem& n) {
    AnimeItem a;
    a.title = n.name;
    a.poster = n.poster;
    a.description = n.description;
    a.year = n.year;
    a.score = n.rating;
    a.isMovie = n.isMovie;
    a.format = n.isMovie ? "MOVIE" : "TV";
    a.namiId = n.id;
    return a;
}

// Card title: One Pace catalogue cards carry a " - <source>" suffix; the card title drops
// it (the Details header does the same).
std::string cardTitle(const MediaItem& it) {
    std::string name = it.name;
    if (isOnePaceId(it.id)) {
        for (const OnePaceSource& s : onePaceSources()) {
            const std::string suffix = " - " + s.shortLabel;
            if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
                name = name.substr(0, name.size() - suffix.size());
                break;
            }
        }
    }
    return name;
}

// One season of a series, anime or One Pace title: its episodes as indexes into the sorted
// episode list of the detail page.
struct SeasonGroup {
    int season = 0;
    std::string name;                // "Season 1", "Specials" or an arc name ("Romance Dawn")
    std::vector<int> episodeIndexes;  // indexes into the episode list
};

std::string seasonLabel(int season) {
    return season <= 0 ? std::string("Specials") : ("Season " + std::to_string(season));
}

// "Season 1 · Romance Dawn" when the season has its own name, else "Season 1" / "Specials".
std::string seasonGroupTitle(const SeasonGroup& g) {
    const std::string generic = seasonLabel(g.season);
    if (g.name.empty() || g.name == generic) return generic;
    return generic + " · " + g.name;
}

// Groups episodes by season (arc), in season order. seasonNames overrides the generic
// "Season N" label (One Pace arcs).
std::vector<SeasonGroup> seasonGroupsForEpisodes(const std::vector<Episode>& eps,
                                                 const std::vector<std::pair<int, std::string>>& seasonNames) {
    std::vector<SeasonGroup> groups;
    for (int i = 0; i < static_cast<int>(eps.size()); ++i) {
        const int s = eps[static_cast<size_t>(i)].season;
        SeasonGroup* g = nullptr;
        for (SeasonGroup& existing : groups) {
            if (existing.season == s) {
                g = &existing;
                break;
            }
        }
        if (!g) {
            SeasonGroup ng;
            ng.season = s;
            ng.name = seasonLabel(s);
            for (const auto& kv : seasonNames) {
                if (kv.first == s && !kv.second.empty()) ng.name = kv.second;
            }
            groups.push_back(std::move(ng));
            g = &groups.back();
        }
        g->episodeIndexes.push_back(i);
    }
    std::sort(groups.begin(), groups.end(), [](const SeasonGroup& a, const SeasonGroup& b) {
        return a.season < b.season;
    });
    return groups;
}

// Season groups of an AniList episode list (each episode carries its season number, after
// the Cinemeta merge one per season of the show).
std::vector<SeasonGroup> animeSeasonGroups(const std::vector<AnimeEpisode>& eps) {
    std::vector<SeasonGroup> groups;
    for (int i = 0; i < static_cast<int>(eps.size()); ++i) {
        const int s = eps[static_cast<size_t>(i)].season > 0 ? eps[static_cast<size_t>(i)].season : 1;
        SeasonGroup* g = nullptr;
        for (SeasonGroup& existing : groups) {
            if (existing.season == s) {
                g = &existing;
                break;
            }
        }
        if (!g) {
            SeasonGroup ng;
            ng.season = s;
            ng.name = seasonLabel(s);
            groups.push_back(std::move(ng));
            g = &groups.back();
        }
        g->episodeIndexes.push_back(i);
    }
    std::sort(groups.begin(), groups.end(), [](const SeasonGroup& a, const SeasonGroup& b) {
        return a.season < b.season;
    });
    return groups;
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
    // Vidiio Anime NRO: finished One Pace episodes and arcs (saved to kArcProgressPath).
    FinishedEpisodesStore finishedEpisodes;
    FavoriteStore favorites;
    AnimeMatchStore animeMatches;  // chosen anime stream matches ("Change match")
    bool favoritesDirty = false;
    SDL_Texture* videoTex = nullptr;
    int videoTexW = 0;
    int videoTexH = 0;
    // Vidiio Anime: the embedded One Piece emblem for the boot screen and the Home header.
    SDL_Texture* animeLogoBoot = nullptr;
    SDL_Texture* animeLogoHome = nullptr;
    bool playerReady = false;
    bool shutDown = false;
    bool appletMode = false;  // launched from the Album (applet mode): no audio, less RAM

    // Controller
    SDL_GameController* pad = nullptr;
    bool padWarned = false;
    std::array<bool, 32> prevBtn{};
    SDL_GameController* rawPad = nullptr;  // pad whose raw joystick buttons were last logged
    std::array<bool, 16> prevRawBtn{};
    bool prevTriggerDown = false;  // ZR trigger state for edge detection
    bool prevTriggerLeftDown = false;  // ZL trigger state for edge detection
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
    std::vector<std::string> addonUrls;  // active add-on manifest URLs (online cache or built-in)
    std::shared_ptr<AddonsUpdateState> addonsUpdateState;
    bool addonsUpdating = false;

    // Top-level sections: Movies (kind 0) and TV Shows (kind 1), one cached list per tab.
    std::shared_ptr<BrowseState> browseStates[2][32];
    int browseTab[2] = {0, 0};
    int browseSel[2] = {0, 0};
    int browseScroll[2] = {0, 0};  // top visible grid row
    float browseScrollAnim[2] = {0.0f, 0.0f};  // eased grid scroll (fractional rows)
    bool browseChipFocus[2] = {false, false};
    std::shared_ptr<AnimeState> animeStates[kAnimeMaxTabs];
    int animeTab = 0;
    int animeSel = 0;
    int animeScroll = 0;
    float animeScrollAnim = 0.0f;
    bool animeChipFocus = false;
    // One Pace section (Anime tab 0): titles from the two bundled One Pace addons.
    std::shared_ptr<OnePaceCatalogState> onePaceCatalog;
    // Nami Catalogs: the title being resolved from a catalogue tap.
    std::shared_ptr<NamiOpenState> namiOpen;

    // Home shelves, in Android order: 0 hero, 1 Continue Watching, 2 Popular Movies,
    // 3 Popular TV Shows, 4 Trending Anime, 5 My List.
    int homeRowKind = 0;
    int homeSel[6] = {0, 0, 0, 0, 0, 0};
    int homeScroll[6] = {0, 0, 0, 0, 0, 0};
    float homeScrollAnim[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};  // eased rail scroll (cards)
    float homeViewY = 0.0f;
    float homeViewTargetY = 0.0f;  // eased target of homeViewY

    // My List (Favorites) screen.
    int favSel = 0;
    int favScroll = 0;
    float favScrollAnim = 0.0f;  // eased grid scroll (fractional rows)
    int favFilter = 0;  // 0 All, 1 Movies, 2 TV Shows
    bool favChipFocus = false;

    // One Piece watch guide (Vidiio Anime NRO): selected story arc and list scroll in pixels.
    int guideSel = 0;
    int guideScroll = 0;
    std::shared_ptr<GuidePaceState> guidePace;  // One Pace metas for the guide's arc states
    std::vector<WatchGuideArcMark> guideMarks;  // merged mark + title per guide arc
    bool guideStatesDirty = true;               // recompute from the finished store on next draw

    // Anime detail page: AniList info + a Cinemeta match in the background.
    bool detailAnime = false;
    AnimeItem detailAnimeInfo;  // list entry shown until the detail request answers
    std::shared_ptr<AnimeDetailState> animeDetailState;
    std::shared_ptr<AnimeMatchState> animeMatchState;
    std::shared_ptr<AnimeMatchPickerState> matchPickerState;
    std::shared_ptr<AnimeMatchApplyState> matchApplyState;
    bool matchPickerOpen = false;  // "Change match" overlay on the anime detail page
    int matchPickSel = 0;
    int detailTab = 0;  // anime detail list: 0 episodes (or Find sources), 1 official watch links
    int detailLinkSel = 0;
    int detailLinkScroll = 0;
    bool linkViewOpen = false;  // full link overlay on the anime detail page
    std::string linkViewSite;
    std::string linkViewUrl;

    // One Pace detail: arcs (seasons) and episodes from a bundled One Pace addon's meta.
    bool detailOnePace = false;
    bool detailOnePaceApplied = false;  // loaded meta copied into detailItem (clean title, poster)
    std::string detailOnePaceAddon;     // label of the One Pace addon that serves the title
    int detailPendingArc = -1;          // Vidiio Anime: guide arc to select as the season (-1 none)
    bool detailArcApplied = false;      // Vidiio Anime: pending arc handled (or not found)

    // Search
    std::shared_ptr<SearchState> searchState;
    std::string searchQuery;
    int searchFilter = 0;  // 0 All, 1 Movies, 2 TV Shows, 3 Anime
    int searchSel = 0;
    int searchScroll = 0;
    float searchScrollAnim = 0.0f;
    bool searchChipFocus = false;
    bool searchAutoOpened = false;

    // In-app on-screen keyboard: fallback when the system keyboard (swkbd) cannot open.
    bool oskOpen = false;
    std::string oskTitle;
    std::string oskText;
    int oskRow = 0;
    int oskCol = 0;
    float oskLiveTimer = -1.0f;  // seconds until the typed text runs a live search (< 0 = none)

    // Library hub, Downloads, Settings
    int librarySel = 0;
    int libraryScroll = 0;
    std::vector<DownloadEntry> dlEntries;
    float dlRefreshTimer = 0.0f;
    int dlSel = 0;
    int dlScroll = 0;

    MediaItem detailItem;
    std::shared_ptr<DetailState> detailState;
    int detailSel = 0;  // selected episode inside the current season (arc)
    int detailScroll = 0;
    // Season selector on the detail page (TV shows, anime and One Pace arcs).
    int detailSeason = 0;            // index into the current season list
    bool detailSeasonFocus = false;  // focus is on the season selector row

    int addonsSel = 0;
    int addonsScroll = 0;

    // Settings screen (theme picker and info rows).
    int themeIndex = 0;
    int settingsSel = 0;
    int settingsScroll = 0;
    AnimePrefs animePrefs;  // Vidiio Anime: audio choice (Subbed / Dubbed / Both) and best stream
    AnimeAudio playbackAudio = AnimeAudio::Subbed;  // Vidiio Anime: audio of the stream being played

    std::string sourceType;
    std::string sourceId;
    std::string sourceTitle;
    std::string sourceStreamId;  // add-on id for the stream request when it differs from sourceId (One Pace)
    int sourceSeason = 0;
    int sourceEpisode = 0;
    std::vector<Episode> sourceEpisodes;  // episode list of the series (for Up Next / auto-next)
    std::vector<std::pair<int, std::string>> sourceSeasonNames;  // One Pace arcs of the current stream
    bool autoPlayNextSource = false;      // play the first direct source once sources are ready
    std::shared_ptr<SourcesState> sourcesState;
    int sourcesSel = 0;
    int sourcesScroll = 0;
    int sourcesPage = 0;                     // Vidiio Anime: source list page (10 links per page)
    bool animeAutoPending = false;           // Vidiio Anime: auto-play the best stream when the checks finish
    bool animeAutoTrying = false;            // Vidiio Anime: auto-play is loading / testing a stream
    bool animeAutoSession = false;           // Vidiio Anime: the stream being played came from Best stream
    bool animeAutoAudioChecked = false;      // Vidiio Anime: audio tracks of the auto-play stream were checked
    std::vector<std::string> animeAutoTried;  // Vidiio Anime: URLs auto-play already tried
    StallGuard animeStall;                    // 8 s stall / 45 s buffering guard, both editions (core/stallguard.h)
    bool stallBuffering = false;              // player is waiting for the network cache (log state)
    double stallBufferingSec = 0.0;           // seconds the current cache wait has lasted
    double stallResumePos = -1.0;             // live stall position for the next source after a stall
    std::string stallResumeKey;               // play key the live stall position belongs to
    StallFailoverBudget stallBudget;          // Vidiio Anime: stall/buffering switch budget per session
    MainFailoverCounter mainFailover;         // Vidiio (main): 3-switch automatic failover counter
    FailCause animeFailCause = FailCause::Failed;  // Vidiio Anime: why the player is switching
    // Auto-switch to the next working direct source when a stream fails in the player.
    std::string playingSourceUrl;                // stream the player is playing (or trying)
    std::vector<std::string> playFailoverTried;  // URLs already tried since the last manual pick
    int playFailoverCount = 0;                   // Vidiio Anime: automatic switches since the last manual pick

    std::string playerTitle;
    std::string playerSub;
    std::string playerError;
    int volume = 100;
    bool showHud = true;
    bool playerLocked = false;  // screen lock: ignore every control except the unlock gesture
    float unlockHold = 0.0f;    // seconds the unlock gesture has been held
    float lockMsgTimer = 0.0f;  // seconds left to show the lock message before it fades out
    float eofTimer = 0.0f;
    Screen playerReturn = Screen::Sources;

    // Touch input (SDL_FINGER events from the Switch touchscreen, handheld mode).
    std::vector<TouchTarget> touchTargets;
    bool touchActive = false;
    bool touchMoved = false;
    float touchStartX = 0.0f;
    float touchStartY = 0.0f;
    float touchLastX = 0.0f;
    float touchLastY = 0.0f;
    Uint32 touchDownMs = 0;
    float swipeAccX = 0.0f;
    float swipeAccY = 0.0f;
    int pendingSwipeX = 0;
    int pendingSwipeY = 0;
    bool tapPending = false;
    float tapX = 0.0f;
    float tapY = 0.0f;

    // Torrent streaming: TorrentStream -> local HTTP Range server -> mpv
    bool torrentActive = false;
    bool torrentLoaded = false;
    double torrentResumeSec = 0.0;     // resume point for the first torrent stream load

    // Torrent file picker for multi-file torrents (shown before playback starts).
    bool torrentPickOpen = false;
    bool torrentPickResolved = false;  // the file to play is chosen (or the torrent has one)
    int torrentPickSel = 0;            // selected row in torrentPickFiles
    int torrentPickScroll = 0;
    int torrentPickDefault = -1;       // file index the engine picked (addon fileIdx or best video)
    int torrentSwitchTo = -1;          // file index the engine is switching to, -1 = none
    float torrentSwitchTick = 0.0f;    // seconds spent waiting for the switch
    std::vector<TorrentStream::FileEntry> torrentPickFiles;
    bool torrentPickInPlayback = false;  // picker opened while playing: A switches, B closes
    int torrentPickCurrent = -1;         // file index playing when the picker opened, -1 = none
    bool torrentHasMultiFiles = false;   // the current torrent has 2+ playable files
    std::string torrentSwitchName;       // file name to show after a switch while playing

    // Input
    float inputLockTimer = 0.0f;  // ignore buttons right after the on-screen keyboard closes

    // Motion: frame time for eased scrolling and the short screen-change fade.
    float frameDt = 0.016f;
    Screen lastScreen = Screen::Boot;
    float screenFade = 0.0f;  // 1 -> 0 after a screen change
    // Frame-time log: one "frames: ..." line with tag ui every 5 s of frames.
    FrameStats frameStats;
    Uint32 lastFrameTick = 0;  // SDL ticks at the start of the previous render pass

    // Watch progress / continue watching
    std::string playKey;    // progress key of the loaded stream (movie id or series:season:episode)
    std::string playTitle;  // title saved with the progress entry
    float progressTick = 0.0f;
    float progressSaveTick = 0.0f;

    // Subtitles of the current stream
    std::shared_ptr<SubtitleState> subtitleState;
    std::vector<SubtitleTrack> subtitleTracks;   // UI copy of the addon tracks for the picker
    bool subtitleListSynced = false;             // subtitleTracks was copied from subtitleState
    std::vector<EmbeddedSubtitle> embeddedSubs;  // subtitle tracks inside the loaded stream
    bool embeddedSynced = false;                 // embeddedSubs was read from mpv after load
    int embeddedSubId = -1;                      // mpv id of the selected embedded track, -1 = none
    int subtitleIndex = -1;                      // -1 = off, else index into subtitleTracks
    std::string subtitleLabel;                   // text for the HUD
    int subtitleApplyAttempts = 0;               // auto-select retries before the file is ready
    bool subMenuOpen = false;                    // subtitle picker overlay
    int subMenuSel = 0;                          // row: 0 = Off, then embeddedSubs, then subtitleTracks
    int subMenuScroll = 0;
    // Audio picker overlay (player): row 0 = Auto, then the stream's audio tracks.
    std::vector<Player::AudioTrackInfo> audioMenuTracks;
    bool audioMenuOpen = false;
    int audioMenuSel = 0;
    int audioMenuScroll = 0;
    std::string audioLabel;                      // text of the last audio pick for the HUD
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
    void updateAddons();
    void pollAddonsUpdate();
    void applyAddonsUpdate(std::vector<std::string> urls, std::vector<AddonManifest> manifests,
                           bool onlineList);
    void startBrowse(int kind, int tab);
    void startAnime(int tab);
    void startOnePaceCatalog();
    bool onePaceSourceEnabled(const std::string& baseUrl) const;
    void openOnePace(const OnePaceTitle& title, int startArc = -1);
    void startOnePaceDetail(const OnePaceTitle& title);
    void retryOnePaceDetail();
    void toggleOnePaceEpisode();
    void toggleOnePaceArc();
    std::vector<SeasonGroup> detailSeasonGroups(bool* loadingOut = nullptr, std::string* errorOut = nullptr,
                                                std::vector<Episode>* episodesOut = nullptr) const;
    std::vector<SeasonGroup> animeDetailSeasonGroups(std::vector<AnimeEpisode>* episodesOut = nullptr) const;
    bool browseReady(int kind, int tab) const;
    bool animeReady(int tab) const;
    void ensureSection(Screen s);
    void enterSection(int idx);
    void openSearchKeyboard();
    bool anilistAddonEnabled() const;
    bool namiAddonEnabled() const;
    void toggleAddon(int index);
    void handleSearchResult(const SearchResult& r);
    void openAnime(const AnimeItem& item);
    void openNamiAnime(const AnimeItem& item);
    void applyNamiOpenResult();
    void openAnimeById(int anilistId, const std::string& title, const std::string& poster);
    void startAnimeDetail(const AnimeItem& item);
    AnimeItem animeDetailItem() const;
    bool animeDetailFailed() const;
    int animeMatchStatus() const;  // 0 pending, 1 matched, 2 no match
    bool animeResolvedItem(MediaItem& item) const;
    bool animeMatch(MediaItem& item, std::vector<Episode>& cinemetaEpisodes) const;
    void openAnimeMatchPicker();
    void chooseAnimeMatchPickerIndex(int index);
    void chooseAnimeMatchCandidate(const TmdbCandidate& candidate);
    void applyAnimeMatchResult();
    void activateAnimeTab(int tab);
    void playAnimeEpisode(int index);
    void startAnimeMovieSources();
    void openAnimeLink(int index);
    void toggleDetailFavorite();
    void startSearch(const std::string& query);
    void applySearch(const std::string& query);
    void clearSearch();
    void closeOsk();
    void startEpisodes(const std::string& id);
    void startSources(const std::string& type, const std::string& id, const std::string& title,
                      int season = 0, int episode = 0,
                      const std::string& episodeName = std::string(),
                      const std::string& streamId = std::string());
    void requestSourcePage(int page);
    void launchSourceCheck(const std::shared_ptr<SourcesState>& st);
    int nextAnimeStream(const std::vector<std::string>& tried, bool& waiting);
    void startAnimeAutoStream(int idx);
    void parkAnimeAuto(const std::string& notice);
    void resetAnimeStall();
    void clearStallResume();
    void endStallBuffering();
    void clearStallState();

    // Actions
    void openItem(const MediaItem& item);
    void beginPlay(const StreamSource& src);
    void beginPlayTorrent(const StreamSource& src);
    void openTorrentPicker(const std::vector<TorrentStream::FileEntry>& files, int defaultFileIndex);
    void confirmTorrentFile(int pickIndex);
    void cancelTorrentPlayback();
    void openTorrentPickerInPlayback();
    void beginPlayLocal(const std::string& path, const std::string& title);
    void stopTorrent();
    void refreshDownloads();
    void startSubtitles();
    bool applySubtitle(int index);
    bool applySubtitleFile(int index, const std::string& path);
    void syncEmbeddedSubtitles();
    int bestEmbeddedSubtitle() const;
    void autoSelectEmbeddedSubtitle();
    int subtitleRowCount() const;
    int activeSubtitleRow() const;
    std::string subtitleRowLabel(int row) const;
    void markSubtitleChosen();
    void chooseSubtitleRow(int row);
    void openSubtitleMenu();
    int audioMenuRowCount() const;
    int audioMenuActiveRow() const;
    std::string audioMenuRowLabel(int row) const;
    void chooseAudioRow(int row);
    void openAudioMenu();
    void syncSourceEpisodes();
    void saveProgressNow(bool fromPlayer);
    void recordPlaybackProgress(double pos, double dur);
    bool computeNextEpisode(int& season, int& episode, std::string& name) const;
    bool computeNextArc(std::string& arc, int& season, int& episode, std::string& name) const;
    void goToNextEpisode();
    void markOnePaceFinished(const std::string& key);
    std::vector<ArcProgress> onePaceArcs(
        const std::string& seriesId, const std::vector<Episode>& episodes,
        const std::vector<std::pair<int, std::string>>& seasonNames) const;

    // Settings rows and colour theme.
    std::vector<SettingRow> settingsRows() const;
    void setThemeIndex(int index);
    void changeTheme(int delta);
    // Vidiio Anime settings and best-stream auto-play.
    void toggleAnimeAudio(int delta);
    void cycleAnimeBestStream(int delta);
    AnimeAudio animePickAudio() const;
    bool isOnePacePlayback() const;
    void applyPlayerLanguageMode();
    bool tryNextAutoStream();
    void autoPlayGiveUp(const std::string& notice);
    void animeStallBudgetStop();
    const char* animeSwitchReason() const;
    bool tryNextSourceAfterError();
    void resetPlayFailover();

    // Favorites, Continue Watching removal and home shelves.
    void saveFavoritesNow();
    void toggleFavorite(const MediaItem& item);
    void removeProgressEntry(const std::string& key);
    void openProgressEntry(const ProgressEntry& e);
    MediaItem currentTitleItem() const;
    bool homeShelfAvailable(int kind) const;
    std::vector<MediaItem> homeShelfItems(int kind);
    std::vector<ProgressEntry> continueEntries() const;
    std::string continuePoster(const ProgressEntry& e);
    std::vector<SearchResult> visibleSearchResults() const;
    std::vector<FavoriteEntry> filteredFavorites() const;
    int editionFavoriteCount() const;

    // Touch input.
    void registerTouch(int x, int y, int w, int h, int action, int a = 0, int b = 0);
    void handleTap(float x, float y);
    void applySwipe(int sx, int sy);
    void oskActivate(int row, int col);

    // Input helpers
    void openPad();
    bool pressed(SDL_GameControllerButton b);
    int axisY();
    int axisX();
    void moveSel(int& sel, int& scroll, int count, int delta, int visible);

    // Drawing helpers
    std::string fit(const std::string& s, int maxW, int size, bool bold = false);
    int activeTabIndex() const;
    void drawNavBar();
    void drawNavIcon(Screen s, int cx, int cy, SDL_Color c, SDL_Color bgc);
    void drawHeader(const std::string& title, bool homeLogo);
    void drawHint(const std::string& hints);
    void drawHintRow(const std::string& hints, int x0, int maxW, int baseY);
    void drawPosterCard(const MediaItem& it, bool selected, int x, int y, int w, int h, int action, int a,
                        int b);
    void drawLoadingCard(int x, int y, int w, int h, float phase = 0.0f);
    void drawSkeletonGrid(int x0, int y0, int cols, int rows, int cardW, int cardH, int gapX, int gapY, bool titles);
    void drawLoadingBar(int cx, int y);
    void drawLoading(const std::string& label, int cx, int y);
    void drawPosterGrid(const std::vector<MediaItem>& items, int& sel, int& scrollRow, float& scrollAnim, int x0,
                        int y0, int cols, int visibleRows, int cardW, int cardH, int gapX, int gapY, int action,
                        int param);
    void drawChips(const std::vector<std::string>& labels, int active, int y, bool focused, int action,
                   int x0 = 28);
    void drawSeasonSelector(const std::vector<SeasonGroup>& groups, int index, bool focused, int x, int y, int w,
                            int h, const std::vector<ArcProgress>* arcs = nullptr);
    void drawHeart(int cx, int cy, int r, SDL_Color c);
    void loadAnimeLogo();

    void renderBoot();
    void renderHome();
    void renderContinueCard(const ProgressEntry& e, bool selected, int x, int y, int w, int h, int index,
                            bool touchable = true);
    void renderHero(const MediaItem& it, bool selected, int x, int y, int w, int h, int dots, int activeDot,
                    bool touchable = true);
    void renderBrowse(int kind);
    void renderAnime();
    void renderGuide();
    void openGuide();
    void startGuidePace();
    void refreshGuideStates();
    void guideOpenArc(int index);
    void renderLibrary();
    void renderDownloads();
    void renderSettings();
    void renderSearch();
    void renderDetail();
    void renderAnimeDetail();
    void renderAddons();
    void renderSources();
    void renderFavorites();
    void renderOsk();
    void renderTorrentFilePicker();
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
    const int defaultTheme = themeIndexById(kDefaultThemeId);
    themeIndex = loadThemeIndex(kThemePath, defaultTheme >= 0 ? defaultTheme : 0);
    if (themeIndex >= editionThemeCount()) themeIndex = kAnimeEdition && defaultTheme >= 0 ? defaultTheme : 0;
    applyTheme(themeIndex);
    applog::info("ui", std::string("theme: ") + themeAt(themeIndex).id);
    if (kAnimeEdition) {
        animePrefs = loadAnimePrefs(kAnimePrefsPath);
        applog::info("app", std::string("anime audio: ") + animeAudioLabel(animePrefs.audio) +
                               " | best stream: " + animeBestStreamLabel(animePrefs.bestStream));
    }
    posters.init(renderer);
    if (kAnimeEdition) loadAnimeLogo();

    // Applet mode (Album icon) has no audio service and much less memory than application
    // mode. Playback needs application mode: hold R on a game in the Home Menu.
    const AppletType appletType = appletGetAppletType();
    appletMode = appletType != AppletType_Application && appletType != AppletType_SystemApplication;
    if (appletMode) {
        applog::warn("app", "applet mode (Album): no audio and slow video; quit and hold R on a "
                            "game to open Home Menu in full mode");
    }

    progress.load(kProgressPath);
    favorites.load(kFavoritesPath);
    animeMatches.load(kAnimeMatchesPath);
    if (kAnimeEdition) finishedEpisodes.load(kArcProgressPath);
    vidiio::downloads::init();
    openPad();
    screen = Screen::Boot;
    addonUrls = loadAddonListFile(kAddonListPath);
    if (addonUrls.empty()) addonUrls = builtinAddonUrls();
    ensureOnePaceManifestUrls(addonUrls);
    setOnePaceAddonUrls(addonUrls);
    applog::info("app", "add-on list: " + std::to_string(addonUrls.size()) + " URLs (online cache or built in)");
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
    } else if (ev.type == SDL_FINGERDOWN) {
        touchActive = true;
        touchMoved = false;
        touchStartX = touchLastX = ev.tfinger.x * kScreenW;
        touchStartY = touchLastY = ev.tfinger.y * kScreenH;
        touchDownMs = SDL_GetTicks();
        swipeAccX = 0.0f;
        swipeAccY = 0.0f;
        pendingSwipeX = 0;
        pendingSwipeY = 0;
    } else if (ev.type == SDL_FINGERMOTION) {
        if (!touchActive) return;
        const float tx = ev.tfinger.x * kScreenW;
        const float ty = ev.tfinger.y * kScreenH;
        const float dx = tx - touchLastX;
        const float dy = ty - touchLastY;
        touchLastX = tx;
        touchLastY = ty;
        if (std::fabs(tx - touchStartX) > 18.0f || std::fabs(ty - touchStartY) > 18.0f) touchMoved = true;
        if (touchMoved) {
            swipeAccX += dx;
            swipeAccY += dy;
            while (swipeAccX >= 90.0f) {
                ++pendingSwipeX;
                swipeAccX -= 90.0f;
            }
            while (swipeAccX <= -90.0f) {
                --pendingSwipeX;
                swipeAccX += 90.0f;
            }
            while (swipeAccY >= 90.0f) {
                ++pendingSwipeY;
                swipeAccY -= 90.0f;
            }
            while (swipeAccY <= -90.0f) {
                --pendingSwipeY;
                swipeAccY += 90.0f;
            }
        }
    } else if (ev.type == SDL_FINGERUP) {
        if (!touchActive) return;
        touchActive = false;
        const Uint32 heldMs = SDL_GetTicks() - touchDownMs;
        if (!touchMoved && heldMs < 700 && !(screen == Screen::Player && playerLocked)) {
            tapPending = true;
            tapX = touchLastX;
            tapY = touchLastY;
        }
    }
}

void App::Impl::shutdown() {
    applog::info("app", "shutting down");
    saveProgressNow(true);
    saveFavoritesNow();
    stopTorrent();
    joinAll();
    vidiio::downloads::shutdown();
    posters.shutdown();
    if (animeLogoBoot) {
        SDL_DestroyTexture(animeLogoBoot);
        animeLogoBoot = nullptr;
    }
    if (animeLogoHome) {
        SDL_DestroyTexture(animeLogoHome);
        animeLogoHome = nullptr;
    }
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
    const std::vector<std::string> urls = addonUrls;
    std::shared_ptr<ManifestsState> state = std::make_shared<ManifestsState>();
    manifestsState = state;
    launch([this, state, urls]() {
        std::vector<AddonManifest> ms = loadAddonManifests(http, urls);
        applog::info("app", "addons loaded: " + std::to_string(ms.size()) + " of " +
                                 std::to_string(urls.size()));
        {
            std::lock_guard<std::mutex> lk(state->m);
            state->manifests = std::move(ms);
        }
        state->done.store(true);
    });
}

// Library > Add-ons > Update (Y or the Update pill): fetch the online add-on list, then the
// manifests of every URL in it. The online list is kept on the SD card so later boots use it;
// when it cannot be reached, the current list is refreshed instead.
void App::Impl::updateAddons() {
    if (addonsUpdating) return;
    addonsUpdating = true;
    const std::vector<std::string> currentUrls = addonUrls;
    std::shared_ptr<AddonsUpdateState> state = std::make_shared<AddonsUpdateState>();
    addonsUpdateState = state;
    applog::info("addons", "update: fetching the online add-on list");
    launch([this, state, currentUrls]() {
        std::vector<std::string> urls = currentUrls;
        ensureOnePaceManifestUrls(urls);
        std::string onlineBody;
        bool onlineList = false;
        const HttpResponse lr = http.get(kAddonListUrl, {}, 15000);
        if (lr.code >= 200 && lr.code < 300) {
            std::vector<std::string> parsed;
            if (parseAddonList(lr.body, parsed)) {
                ensureOnePaceManifestUrls(parsed);
                urls = std::move(parsed);
                onlineBody = lr.body;
                onlineList = true;
                applog::info("addons", "online add-on list: " + std::to_string(urls.size()) + " URLs");
            } else {
                applog::warn("addons", "online add-on list invalid: " + std::string(kAddonListUrl));
            }
        } else {
            applog::warn("addons", "online add-on list failed: " + describeHttp(lr) + " " + kAddonListUrl);
        }
        std::vector<AddonManifest> ms = loadAddonManifests(http, urls);
        applog::info("addons", "update: " + std::to_string(ms.size()) + " of " +
                                   std::to_string(urls.size()) + " manifests (" +
                                   (onlineList ? "online list" : "current list") + ")");
        // Save only a list that loaded at least one manifest, so a broken online list never
        // replaces a working cached list.
        if (onlineList && !ms.empty() && !saveAddonListFile(kAddonListPath, onlineBody)) {
            applog::warn("addons", "could not save the online add-on list to " + std::string(kAddonListPath));
        }
        {
            std::lock_guard<std::mutex> lk(state->m);
            state->urls = onlineList ? std::move(urls) : currentUrls;
            state->manifests = std::move(ms);
            state->onlineList = onlineList;
        }
        state->done.store(true);
    });
}

void App::Impl::pollAddonsUpdate() {
    if (!addonsUpdating || !addonsUpdateState || !addonsUpdateState->done.load()) return;
    std::vector<std::string> urls;
    std::vector<AddonManifest> manifests;
    bool onlineList = false;
    {
        std::lock_guard<std::mutex> lk(addonsUpdateState->m);
        urls = std::move(addonsUpdateState->urls);
        manifests = std::move(addonsUpdateState->manifests);
        onlineList = addonsUpdateState->onlineList;
    }
    addonsUpdateState.reset();
    addonsUpdating = false;
    if (manifests.empty()) {
        hudNotice = "Could not update add-ons. Check the connection.";
        hudNoticeTimer = 3.5f;
        applog::warn("addons", "update failed: no manifests loaded");
        return;
    }
    applyAddonsUpdate(std::move(urls), std::move(manifests), onlineList);
}

void App::Impl::applyAddonsUpdate(std::vector<std::string> urls, std::vector<AddonManifest> manifests,
                                  bool onlineList) {
    // Keep the built-in AniList Anime and Nami Catalogs add-ons and the on/off state of every
    // add-on that is still listed (matched by manifest URL first, then by add-on id).
    auto wasEnabled = [this](const AddonManifest& m) {
        for (const AddonEntry& e : addons) {
            if (e.manifest.manifestUrl == m.manifestUrl) return e.enabled;
        }
        for (const AddonEntry& e : addons) {
            if (!e.manifest.id.empty() && e.manifest.id == m.id) return e.enabled;
        }
        return true;
    };
    std::vector<AddonEntry> next;
    next.reserve(addons.size() + manifests.size());
    for (const AddonEntry& e : addons) {
        if (isAnilistAddonId(e.manifest.id) || isNamiAddonId(e.manifest.id)) next.push_back(e);
    }
    for (AddonManifest& m : manifests) {
        AddonEntry e;
        e.enabled = wasEnabled(m);
        e.manifest = std::move(m);
        next.push_back(std::move(e));
    }
    addons = std::move(next);
    addonUrls = std::move(urls);
    ensureOnePaceManifestUrls(addonUrls);
    setOnePaceAddonUrls(addonUrls);
    addonsSel = std::max(0, std::min(addonsSel, static_cast<int>(addons.size()) - 1));
    // One Pace titles, details and the guide read the add-ons that just changed: reload them.
    onePaceCatalog.reset();
    startOnePaceCatalog();
    if (kAnimeEdition) {
        guidePace.reset();
        guideStatesDirty = true;
    }
    hudNotice = onlineList
                    ? ("Add-ons updated from the online list: " + std::to_string(addons.size()) + " loaded")
                    : ("Online list not reached. Add-ons refreshed: " + std::to_string(addons.size()) + " loaded");
    hudNoticeTimer = 4.0f;
    applog::info("addons", "update applied: " + std::to_string(addons.size()) + " add-ons (" +
                               (onlineList ? "online list" : "current list") + ")");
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
    if (tab < 0 || tab >= kAnimeTabCount || tab >= kAnimeMaxTabs) return;
    if (kAnimeTabs[tab].onePace) {
        startOnePaceCatalog();
        return;
    }
    const AnimeTab& spec = kAnimeTabs[tab];
    if (spec.namiIndex >= 0) {
        // Nami Catalogs tab: one of the add-on's catalogues (Kitsu-based lists).
        if (!namiAddonEnabled()) return;  // renderAnime shows the "add-on is off" notice
        if (spec.namiIndex >= static_cast<int>(namiCatalogs().size())) return;
        std::shared_ptr<AnimeState> state = std::make_shared<AnimeState>();
        animeStates[tab] = state;
        animeSel = 0;
        animeScroll = 0;
        const NamiCatalog catalog = namiCatalogs()[static_cast<size_t>(spec.namiIndex)];
        const std::string label = catalog.label;
        launch([this, state, catalog, label]() {
            std::vector<NamiItem> found = fetchNamiCatalog(http, catalog);
            std::vector<AnimeItem> items;
            items.reserve(found.size());
            for (const NamiItem& n : found) items.push_back(namiAsAnimeRow(n));
            const size_t count = items.size();
            std::lock_guard<std::mutex> lk(state->m);
            state->items = std::move(items);
            if (state->items.empty()) {
                state->error = "Could not load anime. Check the connection and try again.";
                applog::warn("nami", "catalogue \"" + label + "\" failed: no items");
            } else {
                applog::info("nami", "catalogue \"" + label + "\": " + std::to_string(count) + " items");
            }
            state->loading = false;
        });
        return;
    }
    if (!anilistAddonEnabled()) return;  // renderAnime shows the "add-on is off" notice
    std::shared_ptr<AnimeState> state = std::make_shared<AnimeState>();
    animeStates[tab] = state;
    animeSel = 0;
    animeScroll = 0;
    const std::string label = animeTabLabel(tab);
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
    if (tab < 0 || tab >= kAnimeTabCount || tab >= kAnimeMaxTabs) return false;
    if (kAnimeTabs[tab].onePace) return onePaceCatalog != nullptr;
    return animeStates[tab] != nullptr;
}

// One Pace section: reads the catalogues of both bundled One Pace addons (source one first).
void App::Impl::startOnePaceCatalog() {
    if (onePaceCatalog) return;  // cached until the viewer retries with A on the error
    std::shared_ptr<OnePaceCatalogState> state = std::make_shared<OnePaceCatalogState>();
    onePaceCatalog = state;
    launch([this, state]() {
        std::vector<OnePaceTitle> items = fetchOnePaceTitles(http);
        std::lock_guard<std::mutex> lk(state->m);
        state->items = std::move(items);
        if (state->items.empty()) {
            state->error = "Could not load One Pace. Check the connection and try again.";
            applog::warn("onepace", "catalogue failed: no titles from either One Pace addon");
        } else {
            applog::info("onepace", "catalogue: " + std::to_string(state->items.size()) + " titles");
        }
        state->loading = false;
    });
}

bool App::Impl::onePaceSourceEnabled(const std::string& baseUrl) const {
    for (const AddonEntry& e : addons) {
        if (e.manifest.baseUrl == baseUrl) return e.enabled;
    }
    return true;  // not listed yet: let the open go ahead
}

// One Pace title details: the addon's own meta (arcs as seasons, episodes with their video id).
void App::Impl::startOnePaceDetail(const OnePaceTitle& title) {
    std::shared_ptr<DetailState> state = std::make_shared<DetailState>();
    detailState = state;
    detailOnePaceAddon = title.addonName;
    const std::string id = title.item.id;
    const std::string base = title.baseUrl.empty() ? onePaceBaseUrlFor(id) : title.baseUrl;
    launch([this, state, id, base]() {
        OnePaceMeta meta = fetchOnePaceMeta(http, base, id);
        if (!meta.valid) {
            // The other bundled One Pace source may serve this title.
            for (const OnePaceSource& s : onePaceSources()) {
                if (s.baseUrl == base || s.baseUrl.empty()) continue;
                meta = fetchOnePaceMeta(http, s.baseUrl, id);
                if (meta.valid) break;
            }
        }
        std::lock_guard<std::mutex> lk(state->m);
        state->episodes = meta.episodes;
        state->seasonNames = meta.seasonNames;
        state->title = meta.valid ? meta.name : std::string();
        state->poster = meta.poster;
        state->description = meta.description;
        if (!meta.valid || state->episodes.empty()) {
            state->error = "Could not load One Pace episodes. Check the connection and try again.";
            applog::warn("onepace", "meta failed for " + id);
        } else {
            applog::info("onepace", "detail ready for " + id + ": " + std::to_string(state->episodes.size()) +
                                        " episodes, " + std::to_string(state->seasonNames.size()) + " arcs");
        }
        state->loading = false;
    });
}

void App::Impl::openOnePace(const OnePaceTitle& title, int startArc) {
    if (title.item.id.empty()) return;
    if (!onePaceSourceEnabled(title.baseUrl)) {
        hudNotice = "The " + title.addonName + " add-on is off. Turn it on in Library > Add-ons.";
        hudNoticeTimer = 4.0f;
        return;
    }
    applog::info("onepace", "open detail: \"" + title.item.name + "\" (" + title.item.id + ")");
    detailReturn = screen;
    detailAnime = false;
    detailOnePace = true;
    detailOnePaceApplied = false;
    detailAnimeInfo = AnimeItem();
    animeDetailState.reset();
    animeMatchState.reset();
    linkViewOpen = false;
    matchPickerOpen = false;
    matchPickerState.reset();
    matchApplyState.reset();
    detailItem = title.item;
    detailItem.type = "series";
    // Drop the " - Source One" / " - Source Two" suffix the catalogue card carries; the details
    // header shows the clean title and the source label sits in the meta line.
    for (const OnePaceSource& s : onePaceSources()) {
        if (s.label != title.addonName) continue;
        const std::string suffix = " - " + s.shortLabel;
        if (detailItem.name.size() > suffix.size() &&
            detailItem.name.compare(detailItem.name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            detailItem.name = detailItem.name.substr(0, detailItem.name.size() - suffix.size());
        }
    }
    detailSel = 0;
    detailScroll = 0;
    detailSeason = 0;
    detailSeasonFocus = false;
    detailPendingArc = startArc;
    detailArcApplied = false;
    detailState.reset();
    screen = Screen::Detail;
    startOnePaceDetail(title);
}

void App::Impl::retryOnePaceDetail() {
    if (!detailOnePace || detailItem.id.empty()) return;
    OnePaceTitle t;
    t.item = detailItem;
    t.baseUrl = onePaceBaseUrlFor(detailItem.id);
    t.addonName = detailOnePaceAddon;
    detailOnePaceApplied = false;
    detailArcApplied = false;  // keep detailPendingArc: a guide arc still selects its season
    detailSeason = 0;
    detailSel = 0;
    detailScroll = 0;
    detailSeasonFocus = false;
    startOnePaceDetail(t);
}

// Season groups for the TV / One Pace detail page (a copy is taken under the lock).
std::vector<SeasonGroup> App::Impl::detailSeasonGroups(bool* loadingOut, std::string* errorOut,
                                                       std::vector<Episode>* episodesOut) const {
    std::vector<SeasonGroup> groups;
    bool loading = true;
    std::string error;
    std::shared_ptr<DetailState> st = detailState;
    if (st) {
        std::lock_guard<std::mutex> lk(st->m);
        loading = st->loading;
        error = st->error;
        groups = seasonGroupsForEpisodes(st->episodes, st->seasonNames);
        if (episodesOut) *episodesOut = st->episodes;
    }
    if (loadingOut) *loadingOut = loading;
    if (errorOut) *errorOut = error;
    return groups;
}

// Season groups for the AniList anime detail page (one group per season of the show).
std::vector<SeasonGroup> App::Impl::animeDetailSeasonGroups(std::vector<AnimeEpisode>* episodesOut) const {
    std::vector<AnimeEpisode> eps;
    if (animeDetailState) {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        eps = animeDetailState->detail.episodes;
    }
    std::vector<SeasonGroup> groups = animeSeasonGroups(eps);
    if (episodesOut) *episodesOut = std::move(eps);
    return groups;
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
    const KeyboardResult res = showKeyboard(kSearchPlaceholder, q, searchQuery);
    if (res == KeyboardResult::Ok) {
        screen = Screen::Search;
        if (!q.empty()) applySearch(q);
        return;
    }
    if (res == KeyboardResult::Cancelled) return;  // the viewer closed the system keyboard
    // The system keyboard did not open (it can fail in applet mode or in an emulator):
    // fall back to the in-app on-screen keyboard so Search always works.
    oskOpen = true;
    oskTitle = "Search";
    oskText = searchQuery.size() > 60 ? searchQuery.substr(0, 60) : searchQuery;
    oskRow = 0;
    oskCol = 0;
    oskLiveTimer = -1.0f;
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

bool App::Impl::anilistAddonEnabled() const {
    for (const AddonEntry& e : addons) {
        if (isAnilistAddonId(e.manifest.id)) return e.enabled;
    }
    return true;  // not listed yet (boot): let the Anime tab start loading
}

bool App::Impl::namiAddonEnabled() const {
    for (const AddonEntry& e : addons) {
        if (isNamiAddonId(e.manifest.id)) return e.enabled;
    }
    return true;  // not listed yet (boot): let the Nami tabs start loading
}

void App::Impl::toggleAddon(int index) {
    if (index < 0 || index >= static_cast<int>(addons.size())) return;
    AddonEntry& e = addons[static_cast<size_t>(index)];
    e.enabled = !e.enabled;
    applog::info("addons", e.manifest.name + (e.enabled ? " enabled" : " disabled"));
    if (isAnilistAddonId(e.manifest.id)) {
        // Catalogue lists belong to the add-on: drop them so the next visit reloads or shows
        // the "add-on is off" notice.
        for (auto& st : animeStates) st.reset();
    } else if (isNamiAddonId(e.manifest.id)) {
        // Nami tabs only: the AniList lists stay.
        for (int i = 0; i < kAnimeTabCount; ++i) {
            if (kAnimeTabs[i].namiIndex >= 0) animeStates[i].reset();
        }
    }
}

void App::Impl::handleSearchResult(const SearchResult& r) {
    if (r.anime) {
        openAnime(r.ani);
    } else if (!r.item.id.empty()) {
        openItem(r.item);
    }
}

void App::Impl::openAnime(const AnimeItem& item) {
    if (!item.namiId.empty()) {
        openNamiAnime(item);  // Nami Catalogs item: resolve the AniList id from its Nami meta first
        return;
    }
    if (item.id <= 0) return;
    if (!anilistAddonEnabled()) {
        hudNotice = "The AniList add-on is off. Turn it on in Library > Add-ons.";
        hudNoticeTimer = 3.5f;
        return;
    }
    applog::info("anime", "open detail: \"" + animeTitle(item) + "\" (AniList " + std::to_string(item.id) +
                              ")");
    detailReturn = screen;
    detailAnime = true;
    detailOnePace = false;
    detailOnePaceApplied = false;
    detailPendingArc = -1;
    detailArcApplied = false;
    detailAnimeInfo = item;
    detailItem = MediaItem();
    detailItem.name = animeTitle(item);
    detailItem.type = "anime";
    detailItem.poster = item.poster;
    detailSel = 0;
    detailScroll = 0;
    detailSeason = 0;
    detailSeasonFocus = false;
    detailTab = 0;
    detailLinkSel = 0;
    detailLinkScroll = 0;
    linkViewOpen = false;
    matchPickerOpen = false;
    matchPickSel = 0;
    matchPickerState.reset();
    matchApplyState.reset();
    animeDetailState = std::make_shared<AnimeDetailState>();
    animeMatchState = std::make_shared<AnimeMatchState>();
    screen = Screen::Detail;
    startAnimeDetail(item);
}

// Nami Catalogs title: the add-on meta gives the AniList id (details page, episodes and
// official links) and the exact IMDb id (stream match). The meta fetch runs in the
// background; applyNamiOpenResult opens the details page on the UI thread.
void App::Impl::openNamiAnime(const AnimeItem& item) {
    if (item.namiId.empty()) return;
    if (!namiAddonEnabled()) {
        hudNotice = "The Nami Catalogs add-on is off. Turn it on in Library > Add-ons.";
        hudNoticeTimer = 3.5f;
        return;
    }
    if (namiOpen) {
        bool waiting = false;
        {
            std::lock_guard<std::mutex> lk(namiOpen->m);
            waiting = !namiOpen->done;
        }
        if (waiting) return;  // one title opening at a time
    }
    std::shared_ptr<NamiOpenState> state = std::make_shared<NamiOpenState>();
    namiOpen = state;
    const std::string namiId = item.namiId;
    const bool wantMovie = item.isMovie;
    const std::string listTitle = animeTitle(item);
    applog::info("nami", "open detail: \"" + listTitle + "\" (" + namiId + ")");
    hudNotice = "Opening title...";
    hudNoticeTimer = 3.0f;
    launch([this, state, item, namiId, wantMovie, listTitle]() {
        const NamiMeta meta = fetchNamiMeta(http, namiId, wantMovie);
        // The meta links carry the AniList id; without one (meta failed or no link) the
        // AniList search supplies it by title.
        int anilistId = meta.valid ? meta.anilistId : 0;
        if (anilistId <= 0) {
            const std::string title = meta.valid && !meta.name.empty() ? meta.name : listTitle;
            const int year = meta.valid && meta.year > 0 ? meta.year : item.year;
            const std::vector<std::string> queries{title};
            const std::vector<AnimeItem> hits = searchAnime(http, title, 10);
            int bestScore = 0;
            for (const AnimeItem& h : hits) {
                if (h.id <= 0) continue;
                int score = animeMatchScore(h.title, h.year, queries, year);
                if (h.isMovie != wantMovie) score -= 40;  // the catalogue says film or series
                if (score > bestScore) {
                    bestScore = score;
                    anilistId = h.id;
                }
            }
            if (bestScore < 55) anilistId = 0;
        }
        AnimeItem resolved;
        if (anilistId > 0) {
            resolved.id = anilistId;
            resolved.title = meta.valid && !meta.name.empty() ? meta.name : listTitle;
            resolved.poster = meta.valid && !meta.poster.empty() ? meta.poster : item.poster;
            resolved.banner = meta.valid ? meta.background : std::string();
            resolved.description = meta.valid ? meta.description : item.description;
            resolved.year = meta.valid && meta.year > 0 ? meta.year : item.year;
            resolved.score = meta.valid && meta.rating > 0.0 ? meta.rating : item.score;
            resolved.isMovie = wantMovie;
            resolved.format = wantMovie ? "MOVIE" : "TV";
            resolved.imdbId = meta.valid ? meta.imdbId : std::string();
        }
        {
            std::lock_guard<std::mutex> lk(state->m);
            state->ok = anilistId > 0;
            state->anime = std::move(resolved);
            state->done = true;
        }
        if (anilistId > 0) {
            applog::info("nami", "resolved " + namiId + " -> AniList " + std::to_string(anilistId) +
                                     (meta.valid && !meta.imdbId.empty() ? " | imdb=" + meta.imdbId : ""));
        } else {
            applog::warn("nami", "open failed: no AniList id for " + namiId);
        }
    });
}

void App::Impl::applyNamiOpenResult() {
    std::shared_ptr<NamiOpenState> st = namiOpen;
    if (!st) return;
    bool done = false, ok = false;
    AnimeItem anime;
    {
        std::lock_guard<std::mutex> lk(st->m);
        done = st->done;
        if (!done) return;
        ok = st->ok;
        anime = st->anime;
    }
    namiOpen.reset();
    if (!ok || anime.id <= 0) {
        hudNotice = "Could not open this title. Check the connection and try again.";
        hudNoticeTimer = 3.5f;
        return;
    }
    if (screen != Screen::Anime) return;  // the viewer left the list while it loaded
    openAnime(anime);
}

void App::Impl::openAnimeById(int anilistId, const std::string& title, const std::string& poster) {
    if (anilistId <= 0) return;
    AnimeItem item;
    item.id = anilistId;
    item.title = title.empty() ? "Untitled" : title;
    item.poster = poster;
    openAnime(item);
}

void App::Impl::startAnimeDetail(const AnimeItem& item) {
    std::shared_ptr<AnimeDetailState> info = animeDetailState;
    std::shared_ptr<AnimeMatchState> match = animeMatchState;
    if (!info || !match) return;
    // A match picked earlier in "Change match" is used as is; no search runs for it.
    MediaItem savedMatch;
    bool hasSavedMatch = false;
    if (const AnimeMatchEntry* saved = animeMatches.get(item.id)) {
        savedMatch.id = saved->imdbId;
        savedMatch.type = saved->type;
        savedMatch.name = saved->name;
        savedMatch.poster = saved->poster;
        savedMatch.releaseInfo = saved->releaseInfo;
        savedMatch.description = saved->description;
        hasSavedMatch = !savedMatch.id.empty();
    }
    launch([this, item, info, match, savedMatch, hasSavedMatch]() {
        // The add-on's "meta" resource: episode list and official watch links from AniList.
        AnimeDetail detail = fetchAnimeDetail(http, item.id);
        const bool valid = detail.valid;
        const size_t epCount = detail.episodes.size();
        const size_t linkCount = detail.watchLinks.size();
        if (!detail.valid) detail.item = item;  // keep the list title and poster on screen
        AnimeItem media = detail.item;
        {
            std::lock_guard<std::mutex> lk(info->m);
            info->detail = detail;
            info->loading = false;
        }
        // Match to Cinemeta so the stream add-ons can find sources for the episodes. Both
        // NROs do this: Vidiio Anime streams AniList titles through the bundled stream add-ons
        // (PlavioHD, PenguPlay, Torrentio, ...); the AniList episodes and official links stay.
        // A title Cinemeta search misses gets one more try through TMDB for its IMDb id.
        // A match chosen in "Change match" is used first and is not searched again.
        MediaItem resolved;
        bool ok = false;
        if (hasSavedMatch) {
            resolved = savedMatch;
            ok = true;
            applog::info("anime", "stream match from saved choice: " + resolved.type + " " + resolved.id);
        } else {
            if (!item.imdbId.empty()) {
                // Nami Catalogs meta link: the exact IMDb id, so no title search is needed.
                resolved.id = item.imdbId;
                resolved.type = media.isMovie ? "movie" : "series";
                resolved.name = animeTitle(media);
                resolved.poster = media.poster;
                ok = true;
                applog::info("anime", "stream match from Nami: " + resolved.type + " " + resolved.id);
            } else {
                ok = resolveAnime(http, media, resolved);
            }
            if (!ok || resolved.id.empty() || resolved.type.empty()) {
                // Cinemeta search found no match: ask TMDB for the IMDb id, which the Cinemeta
                // episode list and the stream add-ons still use.
                MediaItem viaTmdb;
                if (resolveAnimeViaTmdb(http, tmdbApiKey(), media, viaTmdb)) {
                    resolved = std::move(viaTmdb);
                    ok = true;
                    applog::info("anime", "stream match via TMDB: " + resolved.type + " " + resolved.id);
                }
            }
        }
        std::vector<Episode> eps;
        if (ok && !resolved.id.empty() && resolved.type == "series") eps = fetchEpisodes(http, resolved.id);
        // AniList has one entry per season (Jujutsu Kaisen Season 2 is its own entry), while
        // the matched Cinemeta entry lists every season of the show. Rebuild the list from all
        // Cinemeta seasons and open the season of the AniList title that was picked. With no
        // Cinemeta episodes the AniList list stays, numbered with the season in the title
        // (else season 1), so the stream and subtitle add-ons get the right season.
        if (ok && !resolved.id.empty() && resolved.type == "series" && !media.isMovie) {
            int openedSeason = 1;
            bool merged = false;
            std::vector<AnimeEpisode> full = buildAnimeEpisodeList(detail, eps, &openedSeason, &merged);
            if (!full.empty()) {
                const size_t fullCount = full.size();
                int seasonCount = 0;
                int lastSeason = -1;
                for (const AnimeEpisode& ep : full) {
                    if (ep.season != lastSeason) {
                        ++seasonCount;
                        lastSeason = ep.season;
                    }
                }
                {
                    std::lock_guard<std::mutex> lk(info->m);
                    info->detail.episodes = std::move(full);
                    info->pendingSeason = openedSeason > 1 ? openedSeason : 0;
                    info->mergedFromCinemeta = merged;
                }
                applog::info("anime", "seasons for AniList " + std::to_string(media.id) + ": " +
                                          std::to_string(seasonCount) + " seasons, " +
                                          std::to_string(fullCount) + " episodes (Cinemeta " +
                                          resolved.id + ", opened season " + std::to_string(openedSeason) + ")");
            }
        }
        {
            std::lock_guard<std::mutex> lk(match->m);
            match->ok = ok;
            match->item = resolved;
            match->cinemetaEpisodes = std::move(eps);
            match->done = true;
        }
        applog::info("anime", "detail ready: \"" + animeTitle(media) + "\" (AniList " +
                                  std::to_string(media.id) + ") | anilist=" + (valid ? "ok" : "failed") +
                                  " episodes=" + std::to_string(epCount) + " links=" +
                                  std::to_string(linkCount) + " | stream match: " +
                                  (ok ? resolved.type + " " + resolved.id : std::string("none")));
    });
}

void App::Impl::openAnimeMatchPicker() {
    if (!detailAnime || detailOnePace || !animeDetailState) return;
    {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        if (animeDetailState->loading || !animeDetailState->detail.valid) {
            hudNotice = "Wait for the anime details to load.";
            hudNoticeTimer = 2.5f;
            return;
        }
    }
    const AnimeItem media = animeDetailItem();
    std::shared_ptr<AnimeMatchPickerState> st = std::make_shared<AnimeMatchPickerState>();
    matchPickerState = st;
    matchPickerOpen = true;
    matchPickSel = 0;
    applog::info("anime", "match picker opened for AniList " + std::to_string(media.id));
    launch([this, media, st]() {
        std::vector<TmdbCandidate> found = searchAnimeTmdbCandidates(http, tmdbApiKey(), media, 6);
        const size_t count = found.size();
        std::string error;
        if (found.empty()) {
            error = tmdbApiKey().empty() ? "This build has no TMDB key, so there are no TMDB results."
                                         : "No TMDB results. Check the connection and try again.";
        }
        {
            std::lock_guard<std::mutex> lk(st->m);
            st->candidates = std::move(found);
            st->error = error;
            st->loading = false;
        }
        applog::info("anime", "match picker for AniList " + std::to_string(media.id) + ": " +
                                  std::to_string(count) + " TMDB results");
    });
}

void App::Impl::chooseAnimeMatchPickerIndex(int index) {
    if (!matchPickerState) return;
    TmdbCandidate chosen;
    {
        std::lock_guard<std::mutex> lk(matchPickerState->m);
        if (index < 0 || index >= static_cast<int>(matchPickerState->candidates.size())) return;
        chosen = matchPickerState->candidates[static_cast<size_t>(index)];
    }
    chooseAnimeMatchCandidate(chosen);
}

void App::Impl::chooseAnimeMatchCandidate(const TmdbCandidate& candidate) {
    matchPickerOpen = false;
    if (matchApplyState) return;
    std::shared_ptr<AnimeMatchApplyState> result = std::make_shared<AnimeMatchApplyState>();
    matchApplyState = result;
    std::shared_ptr<AnimeDetailState> info = animeDetailState;
    hudNotice = "Loading the chosen match...";
    hudNoticeTimer = 2.0f;
    applog::info("anime", "chosen TMDB result: \"" + candidate.name + "\" (" +
                              (candidate.type == "movie" ? std::string("movie") : std::string("series")) +
                              " TMDB " + std::to_string(candidate.id) + ")");
    launch([this, candidate, result, info]() {
        MediaItem item;
        const bool ok = tmdbCandidateToMedia(http, tmdbApiKey(), candidate.id, candidate.type, item);
        std::vector<Episode> eps;
        std::vector<AnimeEpisode> full;
        int openedSeason = 1;
        bool merged = false;
        if (ok) {
            AnimeDetail detail;
            if (info) {
                std::lock_guard<std::mutex> lk(info->m);
                detail = info->detail;
            }
            if (item.type == "series") eps = fetchEpisodes(http, item.id);
            // Same merge as startAnimeDetail: the new Cinemeta entry lists every season, and
            // with no Cinemeta episodes the AniList list keeps the title's season number.
            if (item.type == "series" && detail.valid && !detail.item.isMovie) {
                full = buildAnimeEpisodeList(detail, eps, &openedSeason, &merged);
            }
            applog::info("anime", "chosen match ready: " + item.type + " " + item.id + " (" +
                                      std::to_string(eps.size()) + " Cinemeta episodes)");
        }
        {
            std::lock_guard<std::mutex> lk(result->m);
            result->ok = ok;
            result->item = item;
            result->episodes = std::move(eps);
            result->fullList = std::move(full);
            result->openedSeason = openedSeason;
            result->merged = merged;
            result->error = ok ? std::string() : std::string("That TMDB entry has no IMDb id. Pick another result.");
            result->done = true;
        }
    });
}

void App::Impl::applyAnimeMatchResult() {
    std::shared_ptr<AnimeMatchApplyState> st = matchApplyState;
    if (!st) return;
    bool done = false, ok = false, merged = false;
    MediaItem item;
    std::vector<Episode> eps;
    std::vector<AnimeEpisode> full;
    int openedSeason = 1;
    std::string error;
    {
        std::lock_guard<std::mutex> lk(st->m);
        done = st->done;
        if (!done) return;
        ok = st->ok;
        item = st->item;
        eps = std::move(st->episodes);
        full = std::move(st->fullList);
        openedSeason = st->openedSeason;
        merged = st->merged;
        error = st->error;
    }
    matchApplyState.reset();
    if (!detailAnime) return;
    if (!ok) {
        hudNotice = error.empty() ? "Could not use that match." : error;
        hudNoticeTimer = 3.5f;
        return;
    }
    const AnimeItem info = animeDetailItem();
    if (animeDetailState && !full.empty()) {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        animeDetailState->detail.episodes = std::move(full);
        animeDetailState->pendingSeason = openedSeason > 1 ? openedSeason : 0;
        animeDetailState->mergedFromCinemeta = merged;
    }
    if (animeMatchState) {
        std::lock_guard<std::mutex> lk(animeMatchState->m);
        animeMatchState->ok = true;
        animeMatchState->item = item;
        animeMatchState->cinemetaEpisodes = std::move(eps);
        animeMatchState->done = true;
    }
    detailTab = 0;
    detailSel = 0;
    detailScroll = 0;
    detailSeason = 0;
    detailSeasonFocus = false;
    // Save on the SD card so this AniList title opens with the same match next time.
    const bool stored = animeMatches.set(info.id, item, nowEpoch());
    const bool saved = stored && animeMatches.save(kAnimeMatchesPath);
    applog::info("anime", "chosen match for AniList " + std::to_string(info.id) + ": " + item.type + " " +
                              item.id + (saved ? " (saved on the SD card)" : " (not saved)"));
    hudNotice = saved ? ("Match saved: " + item.name) : "Match changed, but could not save it";
    hudNoticeTimer = 3.5f;
}

AnimeItem App::Impl::animeDetailItem() const {
    AnimeItem a = detailAnimeInfo;
    if (animeDetailState) {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        if (animeDetailState->detail.valid) a = animeDetailState->detail.item;
    }
    return a;
}

bool App::Impl::animeDetailFailed() const {
    if (!animeDetailState) return false;
    std::lock_guard<std::mutex> lk(animeDetailState->m);
    return !animeDetailState->loading && !animeDetailState->detail.valid;
}

int App::Impl::animeMatchStatus() const {
    if (!animeMatchState) return 0;
    std::lock_guard<std::mutex> lk(animeMatchState->m);
    if (!animeMatchState->done) return 0;
    return (animeMatchState->ok && !animeMatchState->item.id.empty()) ? 1 : 2;
}

bool App::Impl::animeResolvedItem(MediaItem& item) const {
    if (!animeMatchState) return false;
    std::lock_guard<std::mutex> lk(animeMatchState->m);
    if (!animeMatchState->done || !animeMatchState->ok || animeMatchState->item.id.empty()) return false;
    item = animeMatchState->item;
    return true;
}

bool App::Impl::animeMatch(MediaItem& item, std::vector<Episode>& cinemetaEpisodes) const {
    if (!animeMatchState) return false;
    std::lock_guard<std::mutex> lk(animeMatchState->m);
    if (!animeMatchState->done || !animeMatchState->ok || animeMatchState->item.id.empty()) return false;
    item = animeMatchState->item;
    cinemetaEpisodes = animeMatchState->cinemetaEpisodes;
    return true;
}

void App::Impl::activateAnimeTab(int tab) {
    if (tab < 0 || tab > 1 || tab == detailTab) return;
    detailTab = tab;
    detailSeasonFocus = false;
}

void App::Impl::toggleDetailFavorite() {
    MediaItem favItem = detailItem;
    if (detailAnime) {
        if (kAnimeEdition) {
            // Vidiio Anime: AniList titles go into My List by their AniList id (so they keep
            // opening the AniList Details page, not a movie / TV one).
            const AnimeItem info = animeDetailItem();
            favItem.id = std::to_string(info.id);
            favItem.type = "anime";
            favItem.name = animeTitle(info);
            favItem.poster = info.poster;
            favItem.description = info.description;
        } else if (!animeResolvedItem(favItem)) {
            hudNotice = "No stream match yet: My List needs a matched title";
            hudNoticeTimer = 3.0f;
            return;
        }
    }
    if (favItem.id.empty()) return;
    toggleFavorite(favItem);
    hudNotice = favorites.has(favItem.id) ? "Added to My List" : "Removed from My List";
    hudNoticeTimer = 2.0f;
}

void App::Impl::startAnimeMovieSources() {
    MediaItem resolved;
    std::vector<Episode> cine;
    if (!animeMatch(resolved, cine)) {
        hudNotice = "No stream match yet. Try the Official links tab.";
        hudNoticeTimer = 3.5f;
        return;
    }
    sourcesReturn = Screen::Detail;
    screen = Screen::Sources;
    // A picked series match for an AniList film keeps the series type of the match.
    startSources(resolved.type == "series" ? "series" : "movie", resolved.id, animeTitle(animeDetailItem()));
}

void App::Impl::playAnimeEpisode(int index) {
    AnimeEpisode ep;
    bool merged = false;
    if (animeDetailState) {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        merged = animeDetailState->mergedFromCinemeta;
        if (index >= 0 && index < static_cast<int>(animeDetailState->detail.episodes.size())) {
            ep = animeDetailState->detail.episodes[static_cast<size_t>(index)];
        }
    }
    if (ep.number <= 0) return;
    MediaItem resolved;
    std::vector<Episode> cine;
    if (!animeMatch(resolved, cine)) {
        hudNotice = "No stream match yet. The Official links tab has legal watch pages.";
        hudNoticeTimer = 4.0f;
        return;
    }
    // A picked film match for a series opens the film's Find sources page.
    if (resolved.type == "movie") {
        startAnimeMovieSources();
        return;
    }
    int season = ep.season > 0 ? ep.season : 1;
    int epNo = ep.number;
    std::string epName = ep.title;
    if (!cine.empty()) {
        // The merged list rows carry Cinemeta season/episode numbers, so the episode key
        // (also used for the subtitle add-ons) is the matched Cinemeta episode. A row that
        // is not in the Cinemeta catalogue gets no stream instead of another season's episode.
        const Episode* hit = animeEpisodePlay(cine, ep, merged);
        if (!hit) {
            applog::info("anime", "episode not in stream catalogue: " + resolved.id + ":" +
                                      std::to_string(season) + ":" + std::to_string(epNo) +
                                      " (AniList " + std::to_string(animeDetailItem().id) + ")");
            hudNotice = "This episode is not in the stream catalogue. See Official links.";
            hudNoticeTimer = 4.0f;
            return;
        }
        season = hit->season;
        epNo = hit->episode;
        if (!hit->name.empty()) epName = hit->name;
    }
    sourcesReturn = Screen::Detail;
    screen = Screen::Sources;
    startSources("series", ProgressStore::episodeKey(resolved.id, season, epNo), animeTitle(animeDetailItem()),
                 season, epNo, epName);
}

void App::Impl::openAnimeLink(int index) {
    if (!animeDetailState) return;
    AnimeWatchLink link;
    {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        if (index < 0 || index >= static_cast<int>(animeDetailState->detail.watchLinks.size())) return;
        link = animeDetailState->detail.watchLinks[static_cast<size_t>(index)];
    }
    if (link.url.empty()) return;
    detailLinkSel = index;
    linkViewOpen = true;
    linkViewSite = link.site;
    linkViewUrl = link.url;
    applog::info("anime", "official watch link: " + link.site + " " + link.url);
}

void App::Impl::startSearch(const std::string& query) {
    std::shared_ptr<SearchState> state = std::make_shared<SearchState>();
    state->query = query;
    searchState = state;
    searchSel = 0;
    searchScroll = 0;
    const bool animeOn = anilistAddonEnabled();  // add-on state is read on the UI thread
    launch([this, state, query, animeOn]() {
        applog::info("app", "search: \"" + query + "\"");
        std::vector<SearchResult> results;
#ifdef VIDIIO_ANIME_EDITION
        // Vidiio Anime: One Pace catalogue titles first, then AniList anime.
        std::vector<OnePaceTitle> pace;
        if (onePaceCatalog) {
            std::lock_guard<std::mutex> plk(onePaceCatalog->m);
            pace = onePaceCatalog->items;
        }
        pace = searchOnePaceTitles(pace, query);
        for (OnePaceTitle& t : pace) {
            SearchResult r;
            r.item = std::move(t.item);
            results.push_back(std::move(r));
        }
        const size_t paceCount = results.size();
        std::vector<AnimeItem> anime;
        if (animeOn) anime = searchAnime(http, query);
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
        applog::info("app", "search results: " + std::to_string(paceCount) + " One Pace, " +
                                 std::to_string(animeCount) + " anime");
#else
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
        std::vector<AnimeItem> anime;
        if (animeOn) anime = searchAnime(http, query);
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
#endif
        state->loading = false;
    });
}

// Run a new search and show the Search screen (both editions).
void App::Impl::applySearch(const std::string& query) {
    searchQuery = query;
    searchFilter = 0;
    searchSel = 0;
    searchScroll = 0;
    searchChipFocus = false;
    startSearch(query);
    screen = Screen::Search;
}

// Drop the current search and show the Search screen's idle prompt (both editions).
void App::Impl::clearSearch() {
    searchQuery.clear();
    searchState.reset();
    searchFilter = 0;
    searchSel = 0;
    searchScroll = 0;
    searchChipFocus = false;
}

// Close the in-app keyboard and keep the typed query. Start its search now if the live
// search has not run for it yet; an empty field goes back to idle (both editions).
void App::Impl::closeOsk() {
    const std::string q = strutil::trim(oskText);
    oskOpen = false;
    oskLiveTimer = -1.0f;
    screen = Screen::Search;
    if (q.empty()) {
        if (!searchQuery.empty() || searchState) clearSearch();
    } else if (q != searchQuery || !searchState) {
        applySearch(q);
    }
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
                             int season, int episode, const std::string& episodeName,
                             const std::string& streamId) {
    sourceType = type;
    sourceId = id;
    sourceTitle = title;
    sourceSeason = season;
    sourceEpisode = episode;
    sourceStreamId = streamId;
    // Episode list for Up Next: use the Detail screen's list when it belongs to this series.
    // A series opened from Continue Watching fetches its list in the background and
    // syncSourceEpisodes() picks it up when it arrives.
    sourceEpisodes.clear();
    sourceSeasonNames.clear();
    if (type == "series" && detailState && !detailItem.id.empty() &&
        id.compare(0, detailItem.id.size() + 1, detailItem.id + ":") == 0) {
        std::lock_guard<std::mutex> lk(detailState->m);
        if (!detailState->loading) {
            sourceEpisodes = detailState->episodes;
            sourceSeasonNames = detailState->seasonNames;
        }
    }
    // Anime detail page: the matched Cinemeta episode list feeds Up Next / auto-next.
    if (type == "series" && sourceEpisodes.empty() && detailAnime) {
        MediaItem resolved;
        std::vector<Episode> cine;
        if (animeMatch(resolved, cine) && !resolved.id.empty() &&
            id.compare(0, resolved.id.size() + 1, resolved.id + ":") == 0) {
            sourceEpisodes = std::move(cine);
        }
    }

    std::shared_ptr<SourcesState> state = std::make_shared<SourcesState>();
    state->pageState.assign(1, 0);
    state->pageOneAt =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(kAnimePage1SettleMs);
    sourcesState = state;
    sourcesSel = 0;
    sourcesScroll = 0;
    sourcesPage = 0;
    // Vidiio Anime: auto-play the best working stream when the checks finish, and sort the
    // list for the current Subbed / Dubbed choice.
    animeAutoPending = kAnimeEdition && animePrefs.bestStream != AnimeBestStream::Off;
    animeAutoTrying = false;
    animeAutoSession = false;
    animeAutoAudioChecked = false;
    animeAutoTried.clear();
    playingSourceUrl.clear();
    clearStallState();
    resetPlayFailover();
    stallBudget.reset();
    const bool animeSort = kAnimeEdition;
    const AnimeAudio audioPref = animePrefs.audio;

    std::string onePaceSeries;
    if (type == "series") {
        const std::string sid = id.substr(0, id.find(':'));
        if (isOnePaceId(sid)) onePaceSeries = sid;
    }
    // Vidiio Anime: remember when the viewer turned a One Pace add-on off. One Pace
    // episodes refresh both One Pace manifests from their own URLs on every request, so
    // the turn-off state comes from the loaded add-on list.
    bool onePaceOneDisabled = false;
    bool onePaceTwoDisabled = false;
    if (!onePaceSeries.empty()) {
        for (const AddonEntry& e : addons) {
            if (!isOnePaceAddonUrl(e.manifest.manifestUrl)) continue;
            const std::string lowerUrl = strutil::toLower(e.manifest.manifestUrl);
            if (strutil::contains(lowerUrl, "onepacestremio")) onePaceOneDisabled = !e.enabled;
            else if (strutil::contains(lowerUrl, "onepace.e6ip.com")) onePaceTwoDisabled = !e.enabled;
        }
    }
    std::vector<AddonManifest> enabled;
    std::string enabledNames;
    for (const AddonEntry& e : addons) {
        if (!e.enabled) continue;
        // One Pace streams live in the One Pace addons only.
        if (!onePaceSeries.empty() && !isOnePaceAddonUrl(e.manifest.manifestUrl)) continue;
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

    launch([this, state, enabled, type, id, streamId, onePaceSeries, animeSort, audioPref,
            onePaceOneDisabled, onePaceTwoDisabled]() {
        // One Pace episodes: streams are requested with the add-on video id ("RO_1"), not the
        // progress key ("pp_onepace:1:1"). Resolve it from the One Pace meta when the caller
        // did not pass it (for example after a restart).
        std::string requestId = streamId;
        if (requestId.empty() && !onePaceSeries.empty()) {
            std::string sid;
            int s = 0, ep = 0;
            if (parseEpisodeKey(id, sid, s, ep)) {
                const std::string primary = onePaceBaseUrlFor(onePaceSeries);
                requestId = onePaceVideoId(fetchOnePaceMeta(http, primary, onePaceSeries), s, ep);
                if (requestId.empty()) {
                    for (const OnePaceSource& src : onePaceSources()) {
                        if (src.baseUrl.empty() || src.baseUrl == primary) continue;
                        requestId = onePaceVideoId(fetchOnePaceMeta(http, src.baseUrl, onePaceSeries), s, ep);
                        if (!requestId.empty()) break;
                    }
                }
            }
        }
        if (requestId.empty()) requestId = id;
        if (requestId != id) applog::info("sources", "stream id for " + id + ": " + requestId);
        // Stage 1: ask every enabled addon for streams. Every addon runs at once and its links
        // join the list the moment it answers, so the Sources screen fills in while the slow
        // addons are still working. Vidiio Anime: links of a page that is already queued,
        // checking or checked keep their place; new links are merged into the pages after it.
        const auto onAddon = [state, animeSort, audioPref](
                                 const std::vector<StreamSource>& addonStreams, int done, int total) {
            std::vector<StreamSource> batch = addonStreams;
            for (StreamSource& s : batch) s.health = SourceHealth::checking();
            if (animeSort) sortSourcesForAudio(batch, audioPref);
            else sortSources(batch);
            std::lock_guard<std::mutex> lk(state->m);
            state->addonsDone = done;
            state->addonsTotal = total;
            if (batch.empty()) return;
            const int oldTotal = static_cast<int>(state->sources.size());
            if (!animeSort || state->lockedPages <= 0) {
                state->sources.insert(state->sources.end(), batch.begin(), batch.end());
                if (animeSort) sortSourcesForAudio(state->sources, audioPref);
                else sortSources(state->sources);
            } else {
                const size_t lockAt = std::min(
                    state->sources.size(),
                    static_cast<size_t>(state->lockedPages) * kAnimeSourcesPageSize);
                std::vector<StreamSource> tail(
                    state->sources.begin() + static_cast<std::ptrdiff_t>(lockAt), state->sources.end());
                tail.insert(tail.end(), batch.begin(), batch.end());
                sortSourcesForAudio(tail, audioPref);
                state->sources.resize(lockAt);
                state->sources.insert(state->sources.end(), tail.begin(), tail.end());
            }
            if (!animeSort) return;
            syncSourcePages(*state);
            // A checked last page that was not full now has new links: check it again when
            // it is shown (or when auto-play needs it).
            if (oldTotal > 0 && oldTotal % kAnimeSourcesPageSize != 0) {
                const int last = (oldTotal - 1) / kAnimeSourcesPageSize;
                if (last < static_cast<int>(state->pageState.size()) &&
                    state->pageState[static_cast<size_t>(last)] == 2) {
                    state->pageState[static_cast<size_t>(last)] = 0;
                }
            }
        };
        // Vidiio Anime: One Pace episodes always use the two bundled One Pace add-ons.
        // Refresh their manifests from the canonical One Pace URLs on every request, so a
        // stale cached add-on list or a manifest that failed at boot never leaves One Pace
        // with no sources. An add-on the viewer turned off stays off, and the manifest
        // loaded at boot is used when a refresh fails.
        std::vector<AddonManifest> ask = enabled;
        if (!onePaceSeries.empty()) {
            const std::vector<std::string>& paceUrls = onePaceManifestUrls();
            std::vector<AddonManifest> fresh = loadAddonManifests(http, paceUrls);
            ask.clear();
            for (size_t k = 0; k < paceUrls.size(); ++k) {
                if (k == 0 ? onePaceOneDisabled : onePaceTwoDisabled) continue;
                const std::string needle = k == 0 ? "onepacestremio" : "onepace.e6ip.com";
                bool added = false;
                for (AddonManifest& m : fresh) {
                    if (!strutil::contains(strutil::toLower(m.manifestUrl), needle)) continue;
                    ask.push_back(std::move(m));
                    added = true;
                    break;
                }
                if (added) continue;
                for (const AddonManifest& m : enabled) {
                    if (!strutil::contains(strutil::toLower(m.manifestUrl), needle)) continue;
                    ask.push_back(m);
                    break;
                }
            }
            applog::info("onepace", "manifests: " + std::to_string(fresh.size()) + " of " +
                                        std::to_string(paceUrls.size()) + " refreshed for " + requestId +
                                        " (" + std::to_string(ask.size()) + " asked)");
            if (ask.empty() && (!onePaceOneDisabled || !onePaceTwoDisabled)) {
                std::lock_guard<std::mutex> lk(state->m);
                state->error =
                    "Could not load the One Pace add-ons. Check the connection and press Y to try again.";
            }
        }
        std::vector<StreamSource> fetched =
            fetchStreams(http, ask, type, requestId, nullptr, onAddon);
        applog::info("sources", "fetched " + std::to_string(fetched.size()) + " sources for " + requestId);
        if (fetched.empty()) applog::warn("sources", "no sources returned by enabled addons");

        if (animeSort) {
            // Vidiio Anime: each page of 10 links is checked on its own (requestSourcePage).
            std::lock_guard<std::mutex> lk(state->m);
            state->fetchDone = true;
            state->stage = SourcesState::Done;
            return;
        }

        std::vector<StreamSource> streams;
        {
            std::lock_guard<std::mutex> lk(state->m);
            streams = state->sources;
            state->stage = SourcesState::Verifying;
            state->progressDone = 0;
            state->progressTotal = static_cast<int>(streams.size());
        }

        // Stage 2 (Vidiio): verify on a private copy, then publish the sorted result in one
        // step. (The UI reads state->sources under the same mutex, so the worker must not
        // hand it a vector that other workers are still mutating.)
        std::vector<StreamSource> verified = streams;
        const auto onProgress = [state](int done, int total) {
            std::lock_guard<std::mutex> lk(state->m);
            state->progressDone = done;
            state->progressTotal = total;
        };
        verifySources(http, verified, onProgress);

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

// Vidiio Anime: queue one page of 10 links for checking and start the worker when it is
// idle. UI thread only.
void App::Impl::requestSourcePage(int page) {
    std::shared_ptr<SourcesState> st = sourcesState;
    if (!st) return;
    bool startTask = false;
    {
        std::lock_guard<std::mutex> lk(st->m);
        syncSourcePages(*st);
        const int total = static_cast<int>(st->sources.size());
        if (total <= 0 || page < 0 || page >= sourcePages(*st)) return;
        if (sourcePageState(*st, page) != 0) return;
        st->pageState[static_cast<size_t>(page)] = 1;
        // The links of this page keep their place in the list from now on, and their rows
        // read "Checking" until the probes answer.
        st->lockedPages = std::max(st->lockedPages, page + 1);
        const int first = sourcePageFirst(page, total);
        const int last = std::min(total, first + kAnimeSourcesPageSize);
        for (int i = first; i < last; ++i) {
            st->sources[static_cast<size_t>(i)].health = SourceHealth::checking();
        }
        if (!st->checkRunning) {
            st->checkRunning = true;
            startTask = true;
        }
    }
    if (startTask) launchSourceCheck(st);
}

// Vidiio Anime: check queued pages, 10 links at a time. A page is probed in parallel (one
// probe per link) and every answer is published at once, so the rows fill in live. A page
// is sorted and marked checked after the first pass; inconclusive links get one more probe
// in the background, without holding up auto-play or the next page.
void App::Impl::launchSourceCheck(const std::shared_ptr<SourcesState>& st) {
    const AnimeAudio audioPref = animePrefs.audio;
    launch([this, st, audioPref]() {
        for (;;) {
            int pageNo = -1;
            int first = 0;
            std::vector<StreamSource> page;
            {
                std::lock_guard<std::mutex> lk(st->m);
                syncSourcePages(*st);
                for (int p = 0; p < static_cast<int>(st->pageState.size()); ++p) {
                    if (st->pageState[static_cast<size_t>(p)] == 1) {
                        pageNo = p;
                        break;
                    }
                }
                if (pageNo < 0) {
                    st->checkRunning = false;
                    break;
                }
                const int total = static_cast<int>(st->sources.size());
                first = sourcePageFirst(pageNo, total);
                const int last = std::min(total, first + kAnimeSourcesPageSize);
                if (first < last) {
                    page.assign(st->sources.begin() + first, st->sources.begin() + last);
                }
            }
            if (page.empty()) {
                std::lock_guard<std::mutex> lk(st->m);
                if (sourcePageState(*st, pageNo) == 1) {
                    st->pageState[static_cast<size_t>(pageNo)] = 2;
                }
                continue;
            }
            const auto onResult = [st, first](int, const StreamSource& checked) {
                std::lock_guard<std::mutex> lk(st->m);
                applyPageResult(*st, first, checked);
            };
            // First pass: probe every link of the page once (up to 10 workers in parallel).
            std::vector<int> retryIdx = checkSourcePage(http, page, onResult);
            std::vector<std::string> retryUrls;
            for (int idx : retryIdx) {
                if (idx >= 0 && idx < static_cast<int>(page.size())) {
                    retryUrls.push_back(page[static_cast<size_t>(idx)].url);
                }
            }
            sortSourcesForAudio(page, audioPref);
            int working = 0;
            for (const StreamSource& s : page) {
                if (s.health.status == SourceStatus::WORKING) ++working;
            }
            {
                std::lock_guard<std::mutex> lk(st->m);
                const int total = static_cast<int>(st->sources.size());
                const int last = std::min(total, first + kAnimeSourcesPageSize);
                if (first < last) {
                    std::vector<StreamSource> current(st->sources.begin() + first,
                                                      st->sources.begin() + last);
                    sortSourcesForAudio(current, audioPref);
                    std::copy(current.begin(), current.end(), st->sources.begin() + first);
                }
                if (sourcePageState(*st, pageNo) == 1) {
                    // A last page that grew while it was checked has new links in it: check
                    // the page again when it is shown.
                    const bool grown = last > first + static_cast<int>(page.size());
                    st->pageState[static_cast<size_t>(pageNo)] = grown ? 0 : 2;
                    if (grown) retryUrls.clear();
                }
                if (!retryUrls.empty()) ++st->retryJobs;
            }
            applog::info("sources", "page " + std::to_string(pageNo + 1) + " checked: " +
                                        std::to_string(page.size()) + " sources, " +
                                        std::to_string(working) + " working");
            if (retryUrls.empty()) continue;
            launch([this, st, first, retryUrls, audioPref]() {
                // Second pass: one more probe for links whose answer was inconclusive.
                std::this_thread::sleep_for(std::chrono::milliseconds(kAnimeRetryDelayMs));
                std::vector<StreamSource> slice;
                std::vector<int> indexes;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    const int total = static_cast<int>(st->sources.size());
                    const int last = std::min(total, first + kAnimeSourcesPageSize);
                    if (first >= 0 && first < last) {
                        slice.assign(st->sources.begin() + first, st->sources.begin() + last);
                    }
                    for (int i = 0; i < static_cast<int>(slice.size()); ++i) {
                        const StreamSource& s = slice[static_cast<size_t>(i)];
                        if (!shouldRetry(s.health)) continue;
                        if (std::find(retryUrls.begin(), retryUrls.end(), s.url) != retryUrls.end()) {
                            indexes.push_back(i);
                        }
                    }
                }
                if (!indexes.empty()) {
                    const auto onRetry = [st, first](int, const StreamSource& checked) {
                        std::lock_guard<std::mutex> lk(st->m);
                        applyPageResult(*st, first, checked);
                    };
                    retrySourcePage(http, slice, indexes, onRetry);
                    std::lock_guard<std::mutex> lk(st->m);
                    const int total = static_cast<int>(st->sources.size());
                    const int last = std::min(total, first + kAnimeSourcesPageSize);
                    if (first >= 0 && first < last) {
                        std::vector<StreamSource> current(st->sources.begin() + first,
                                                          st->sources.begin() + last);
                        sortSourcesForAudio(current, audioPref);
                        std::copy(current.begin(), current.end(), st->sources.begin() + first);
                    }
                }
                std::lock_guard<std::mutex> lk(st->m);
                --st->retryJobs;
            });
        }
    });
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void App::Impl::openItem(const MediaItem& item) {
    if (item.type == "anime") {
        // Rows from the Home "Trending Anime" shelf carry the AniList id.
        openAnimeById(std::atoi(item.id.c_str()), item.name, item.poster);
        return;
    }
    if (isOnePaceId(item.id)) {
        // One Pace titles (My List, search results, Continue Watching) open through the
        // One Pace addon meta: arcs as seasons, episodes with their add-on video id.
        OnePaceTitle t;
        t.item = item;
        t.item.type = "series";
        t.baseUrl = onePaceBaseUrlFor(item.id);
        for (const OnePaceSource& s : onePaceSources()) {
            if (s.baseUrl == t.baseUrl) t.addonName = s.label;
        }
        if (t.addonName.empty()) t.addonName = "One Pace";
        openOnePace(t);
        return;
    }
    applog::info("app", "open " + item.type + " " + item.id + " \"" + item.name + "\"");
    // Like the Android app, every title opens a details page first (with the favorite button);
    // movies go on to sources from there, series pick an episode.
    detailReturn = screen;
    detailAnime = false;
    detailOnePace = false;
    detailOnePaceApplied = false;
    detailPendingArc = -1;
    detailArcApplied = false;
    detailAnimeInfo = AnimeItem();
    animeDetailState.reset();
    animeMatchState.reset();
    linkViewOpen = false;
    matchPickerOpen = false;
    matchPickerState.reset();
    matchApplyState.reset();
    detailItem = item;
    detailSel = 0;
    detailScroll = 0;
    detailSeason = 0;
    detailSeasonFocus = false;
    detailState.reset();
    screen = Screen::Detail;
    if (item.type == "series") startEpisodes(item.id);
}

void App::Impl::setThemeIndex(int index) {
    const int count = editionThemeCount();
    if (count <= 0) return;
    index = ((index % count) + count) % count;
    themeIndex = index;
    applyTheme(themeIndex);
    saveThemeIndex(kThemePath, themeIndex);
    applog::info("ui", std::string("theme -> ") + themeAt(themeIndex).name);
}

void App::Impl::changeTheme(int delta) {
    setThemeIndex(themeIndex + delta);
    hudNotice = std::string("Theme: ") + themeAt(themeIndex).name;
    hudNoticeTimer = 2.0f;
}

void App::Impl::toggleAnimeAudio(int delta) {
#ifdef VIDIIO_ANIME_EDITION
    // Three choices: Left/Right and A cycle Subbed -> Dubbed -> Both -> Subbed.
    animePrefs.audio = nextAnimeAudio(animePrefs.audio, delta);
    saveAnimePrefs(kAnimePrefsPath, animePrefs);
    hudNotice = std::string("Anime audio: ") + animeAudioLabel(animePrefs.audio) + " (" +
                animeAudioDetail(animePrefs.audio) + ")";
    hudNoticeTimer = 3.0f;
    applog::info("app", std::string("anime audio -> ") + animeAudioLabel(animePrefs.audio));
#else
    (void)delta;
#endif
}

void App::Impl::cycleAnimeBestStream(int delta) {
#ifdef VIDIIO_ANIME_EDITION
    // Off -> Best subbed -> Best dubbed -> Off.
    animePrefs.bestStream = nextAnimeBestStream(animePrefs.bestStream, delta);
    saveAnimePrefs(kAnimePrefsPath, animePrefs);
    hudNotice = std::string("Best stream: ") + animeBestStreamLabel(animePrefs.bestStream) + " (" +
                animeBestStreamDetail(animePrefs.bestStream) + ")";
    hudNoticeTimer = 3.0f;
    applog::info("app", std::string("anime best stream -> ") + animeBestStreamLabel(animePrefs.bestStream));
#else
    (void)delta;
#endif
}

bool App::Impl::isOnePacePlayback() const {
    if (sourceId.empty()) return false;
    return isOnePaceId(sourceId.substr(0, sourceId.find(':')));
}

// Audio for the next stream to try: the Best stream target while auto-play waits for a page,
// tests a stream, or plays an auto-started stream; the Audio setting otherwise (manual
// playback and its failover).
AnimeAudio App::Impl::animePickAudio() const {
    if (kAnimeEdition && animePrefs.bestStream != AnimeBestStream::Off &&
        (animeAutoPending || animeAutoTrying || animeAutoSession)) {
        const AnimeAudio want = animeBestStreamAudio(animePrefs.bestStream);
        // One Pace has no English dub, only subbed torrents (Japanese audio, English
        // subtitles). Best dubbed plays One Pace with Both so the audio check passes and
        // English subtitles stay on instead of giving up on every One Pace episode.
        if (want == AnimeAudio::Dubbed && isOnePacePlayback()) return AnimeAudio::Both;
        return want;
    }
    return animePrefs.audio;
}

void App::Impl::applyPlayerLanguageMode() {
    if (kAnimeEdition) player.setAnimeLanguageMode(playbackAudio);
}

std::vector<SettingRow> App::Impl::settingsRows() const {
    std::vector<SettingRow> rows;
    rows.push_back({"Theme", themeAt(themeIndex).name});
    if (kAnimeEdition) {
        rows.push_back({"Audio", std::string(animeAudioLabel(animePrefs.audio)) + ": " +
                                     animeAudioDetail(animePrefs.audio)});
        rows.push_back({"Best stream", std::string(animeBestStreamLabel(animePrefs.bestStream)) + ": " +
                                           animeBestStreamDetail(animePrefs.bestStream)});
    }
    rows.push_back({"Mode", appletMode
                                ? "Applet mode (no sound). Quit, hold R on a game, open Home Menu."
                                : "Full mode (application)"});
    std::string playerMode = "mpv: hardware decode auto (nvtegra), audio ao_hos, stereo, English tracks first";
    if (kAnimeEdition) {
        playerMode = "mpv: hardware decode auto (nvtegra), audio ao_hos, stereo, ";
        if (animePrefs.audio == AnimeAudio::Subbed) playerMode += "Japanese audio + English subtitles";
        else if (animePrefs.audio == AnimeAudio::Dubbed) playerMode += "English audio, subtitles off";
        else playerMode += "Japanese or English audio, English subtitles";
    }
    rows.push_back({"Player", playerMode});
    rows.push_back({"Video", "FFmpeg demuxers and decoders: MKV, MP4, AVI, MOV, MPEG-TS, FLV, WMV and more"});
    rows.push_back({"Fallback",
                    "No picture after 15 s (45 s torrent): retry with software decode; 60 s more, then error"});
    rows.push_back({"Torrents", "Magnets stream to the player through 127.0.0.1 (HTTP(S) and UDP trackers)"});
    rows.push_back({"Downloads", vidiio::downloads::storageDir()});
    rows.push_back({"Progress", kProgressPath});
    rows.push_back({"My List", kFavoritesPath});
    rows.push_back({"Controls", "A Select / Play   B Back   X Search / Subtitles / Download   Y Info / Refresh"});
    rows.push_back({"Minus / LB / RB", "Minus Favorite or player lock   LB / RB Sections (player: Skip Intro / Next)"});
    rows.push_back({"D-pad", "Move focus, hold to repeat   Player: Left/Right seek 10 s, Up/Down volume"});
    rows.push_back({"Touch", "Tap cards and buttons, swipe to move, tap X on a Continue Watching card to remove it"});
    rows.push_back({"Unlock / Plus", std::string("Player: hold A or touch 1.5 s to unlock   Plus: quit ") + kAppName});
    return rows;
}

void App::Impl::saveFavoritesNow() {
    if (!favoritesDirty) return;
    if (favorites.save(kFavoritesPath)) favoritesDirty = false;
}

void App::Impl::toggleFavorite(const MediaItem& item) {
    if (item.id.empty()) return;
    if (favorites.has(item.id)) {
        favorites.remove(item.id);
    } else {
        FavoriteEntry e = favoriteFromItem(item);
        favorites.add(e, nowEpoch());
    }
    favoritesDirty = true;
    saveFavoritesNow();
}

void App::Impl::removeProgressEntry(const std::string& key) {
    if (key.empty()) return;
    progress.remove(key);
    if (progress.save(kProgressPath)) progressDirty = false;
    applog::info("progress", "removed from Continue Watching: " + key);
}

void App::Impl::openProgressEntry(const ProgressEntry& e) {
    detailAnime = false;
    detailAnimeInfo = AnimeItem();
    animeDetailState.reset();
    animeMatchState.reset();
    linkViewOpen = false;
    matchPickerOpen = false;
    matchPickerState.reset();
    matchApplyState.reset();
    std::string seriesId;
    int season = 0, episode = 0;
    if (parseEpisodeKey(e.key, seriesId, season, episode)) {
        // Load the series' episode list in the background so Up Next and Skip Intro work.
        detailItem = MediaItem();
        detailItem.id = seriesId;
        detailItem.type = "series";
        detailItem.name = e.title;
        detailState.reset();
        detailSel = 0;
        detailScroll = 0;
        detailSeason = 0;
        detailSeasonFocus = false;
        if (isOnePaceId(seriesId)) {
            detailOnePace = true;
            detailOnePaceApplied = false;
            OnePaceTitle t;
            t.item = detailItem;
            t.baseUrl = onePaceBaseUrlFor(seriesId);
            for (const OnePaceSource& s : onePaceSources()) {
                if (s.baseUrl == t.baseUrl) t.addonName = s.label;
            }
            if (t.addonName.empty()) t.addonName = "One Pace";
            startOnePaceDetail(t);
        } else {
            detailOnePace = false;
            detailOnePaceApplied = false;
            startEpisodes(seriesId);
        }
        sourcesReturn = Screen::Home;
        screen = Screen::Sources;
        startSources("series", e.key, e.title, season, episode);
    } else if (!e.key.empty()) {
        detailItem = MediaItem();
        detailItem.id = e.key;
        detailItem.type = "movie";
        detailItem.name = e.title;
        sourcesReturn = Screen::Home;
        screen = Screen::Sources;
        startSources("movie", e.key, e.title);
    }
}

MediaItem App::Impl::currentTitleItem() const {
    MediaItem it = detailItem;
    if (sourceType == "movie") {
        if (it.id != sourceId) {
            it = MediaItem();
            it.id = sourceId;
            it.name = sourceTitle;
        }
        it.type = "movie";
    } else {
        const std::string sid = sourceId.substr(0, sourceId.find(':'));
        if (it.id != sid) {
            it = MediaItem();
            it.id = sid;
            it.name = sourceTitle;
        }
        it.type = "series";
    }
    if (it.name.empty()) it.name = sourceTitle;
    return it;
}

// Vidiio Anime: Continue Watching lists One Pace progress only (the anime NRO plays One
// Pace); the main app keeps every movie, series and anime entry.
std::vector<ProgressEntry> App::Impl::continueEntries() const {
    std::vector<ProgressEntry> recent = progress.recent(20);
    if (!kAnimeEdition) return recent;
    std::vector<ProgressEntry> out;
    for (ProgressEntry& e : recent) {
        std::string sid;
        int s = 0, ep = 0;
        if (parseEpisodeKey(e.key, sid, s, ep) && isOnePaceId(sid)) out.push_back(std::move(e));
    }
    return out;
}

bool App::Impl::homeShelfAvailable(int kind) const {
    if (kind == 1) return !continueEntries().empty();
#ifdef VIDIIO_ANIME_EDITION
    // Vidiio Anime shelves: 0 Featured (One Pace), 1 Continue Watching, 2 Trending Anime,
    // 3 Popular Anime, 4 One Pace, 5 My List.
    if (kind == 0 || kind == 4) {
        std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
        if (!pc) return false;
        std::lock_guard<std::mutex> lk(pc->m);
        return !pc->items.empty();
    }
    if (kind == 2 || kind == 3) {
        std::shared_ptr<AnimeState> st = animeStates[kind == 2 ? kAnimeTrendingTab : 2];
        if (!st) return false;
        std::lock_guard<std::mutex> lk(st->m);
        return !st->items.empty();
    }
    if (kind == 5) return editionFavoriteCount() > 0;
    return false;
#else
    if (kind == 2 || kind == 0) {
        std::shared_ptr<BrowseState> st = browseStates[0][0];
        if (!st) return false;
        std::lock_guard<std::mutex> lk(st->m);
        return !st->items.empty();
    }
    if (kind == 3) {
        std::shared_ptr<BrowseState> st = browseStates[1][0];
        if (!st) return false;
        std::lock_guard<std::mutex> lk(st->m);
        return !st->items.empty();
    }
    if (kind == 4) {
        std::shared_ptr<AnimeState> st = animeStates[kAnimeTrendingTab];
        if (!st) return false;
        std::lock_guard<std::mutex> lk(st->m);
        return !st->items.empty();
    }
    if (kind == 5) return editionFavoriteCount() > 0;
    return false;
#endif
}

std::vector<MediaItem> App::Impl::homeShelfItems(int kind) {
    std::vector<MediaItem> out;
    if (kind == 1) {
        for (const ProgressEntry& e : continueEntries()) {
            MediaItem it;
            it.id = e.key;
            it.name = e.title.empty() ? e.key : e.title;
            std::string sid;
            int s = 0, ep = 0;
            if (parseEpisodeKey(e.key, sid, s, ep)) {
                it.type = "series";
                it.name += " " + upnext::seasonEpisodeCode(s, ep);
            } else {
                it.type = "movie";
            }
            it.releaseInfo = "Resume " + fmtTime(e.positionSec) + " / " + fmtTime(e.durationSec);
            out.push_back(std::move(it));
        }
        return out;
    }
    if (kind == 0 || kind == 2) {
#ifdef VIDIIO_ANIME_EDITION
        if (kind == 0) {
            // Featured hero: the first One Pace titles.
            std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
            if (pc) {
                std::lock_guard<std::mutex> lk(pc->m);
                const size_t n = std::min<size_t>(5, pc->items.size());
                for (size_t i = 0; i < n; ++i) out.push_back(pc->items[i].item);
            }
        } else {
            // Trending Anime: the AniList Trending tab.
            std::shared_ptr<AnimeState> st = animeStates[kAnimeTrendingTab];
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                const size_t n = std::min<size_t>(20, st->items.size());
                for (size_t i = 0; i < n; ++i) out.push_back(animeAsRow(st->items[i]));
            }
        }
#else
        std::shared_ptr<BrowseState> st = browseStates[0][0];
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            const size_t want = kind == 0 ? 5u : 20u;
            const size_t n = std::min(want, st->items.size());
            out.assign(st->items.begin(), st->items.begin() + static_cast<std::ptrdiff_t>(n));
        }
#endif
    } else if (kind == 3) {
#ifdef VIDIIO_ANIME_EDITION
        // Popular Anime: the AniList Popular tab (tab 2).
        std::shared_ptr<AnimeState> st = animeStates[2];
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            const size_t n = std::min<size_t>(20, st->items.size());
            for (size_t i = 0; i < n; ++i) out.push_back(animeAsRow(st->items[i]));
        }
#else
        std::shared_ptr<BrowseState> st = browseStates[1][0];
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            const size_t n = std::min<size_t>(20, st->items.size());
            out.assign(st->items.begin(), st->items.begin() + static_cast<std::ptrdiff_t>(n));
        }
#endif
    } else if (kind == 4) {
#ifdef VIDIIO_ANIME_EDITION
        // One Pace rail: every title of the two bundled One Pace addons.
        std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
        if (pc) {
            std::lock_guard<std::mutex> lk(pc->m);
            const size_t n = std::min<size_t>(20, pc->items.size());
            for (size_t i = 0; i < n; ++i) out.push_back(pc->items[i].item);
        }
#else
        std::shared_ptr<AnimeState> st = animeStates[kAnimeTrendingTab];
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            const size_t n = std::min<size_t>(20, st->items.size());
            for (size_t i = 0; i < n; ++i) out.push_back(animeAsRow(st->items[i]));
        }
#endif
    } else if (kind == 5) {
        for (const FavoriteEntry& f : favorites.recent()) {
            if (!favoriteInAnimeEdition(f)) continue;
            out.push_back(mediaFromFavorite(f));
        }
    }
    return out;
}

std::vector<SearchResult> App::Impl::visibleSearchResults() const {
    std::vector<SearchResult> visible;
    std::shared_ptr<SearchState> st = searchState;
    if (!st) return visible;
    std::lock_guard<std::mutex> lk(st->m);
    visible.reserve(st->results.size());
    for (const SearchResult& r : st->results) {
        if (searchResultMatches(searchFilter, r)) visible.push_back(r);
    }
    return visible;
}

std::vector<FavoriteEntry> App::Impl::filteredFavorites() const {
    std::vector<FavoriteEntry> out;
    for (const FavoriteEntry& f : favorites.recent()) {
        if (!favoriteInAnimeEdition(f)) continue;
        if (favoriteMatchesFilter(favFilter, f)) out.push_back(f);
    }
    return out;
}

// Entries My List can show in this edition: all favorites in Vidiio, One Pace and AniList
// favorites only in Vidiio Anime.
int App::Impl::editionFavoriteCount() const {
    int n = 0;
    for (const FavoriteEntry& f : favorites.recent()) {
        if (favoriteInAnimeEdition(f)) ++n;
    }
    return n;
}

void App::Impl::registerTouch(int x, int y, int w, int h, int action, int a, int b) {
    TouchTarget t;
    t.x = x;
    t.y = y;
    t.w = w;
    t.h = h;
    t.action = action;
    t.a = a;
    t.b = b;
    touchTargets.push_back(t);
}

void App::Impl::oskActivate(int row, int col) {
    if (row < 0) return;
    if (row < kOskLetterRows) {
        if (col >= 0 && col < oskRowLen(row) && oskText.size() < 80) {
            oskText.push_back(kOskRows[row][col]);
            oskLiveTimer = kOskSearchDelay;
        }
        return;
    }
    if (col < 0 || col >= kOskActionCount) return;
    switch (col) {
        case 0:
            if (oskText.size() < 80) {
                oskText.push_back(' ');
                oskLiveTimer = kOskSearchDelay;
            }
            break;
        case 1:
            if (!oskText.empty()) {
                oskText.pop_back();
                oskLiveTimer = kOskSearchDelay;
            }
            break;
        case 2:
            oskText.clear();
            oskLiveTimer = kOskSearchDelay;
            break;
        case 3: {
            const std::string q = strutil::trim(oskText);
            if (!q.empty()) {
                oskOpen = false;
                oskLiveTimer = -1.0f;
                if (q != searchQuery || !searchState) applySearch(q);
                else screen = Screen::Search;
            }
            break;
        }
        default:
            closeOsk();
            break;
    }
}

void App::Impl::handleTap(float tx, float ty) {
    const int x = static_cast<int>(tx);
    const int y = static_cast<int>(ty);
    if (x < 0 || y < 0 || x >= kScreenW || y >= kScreenH) return;
    if (screen == Screen::Player && playerLocked) return;
    if (linkViewOpen) {
        linkViewOpen = false;  // tap anywhere closes the official link card
        return;
    }
    if (matchPickerOpen) {
        // "Change match" card: taps on its rows pick, the Close button or anywhere else closes.
        for (int i = static_cast<int>(touchTargets.size()) - 1; i >= 0; --i) {
            const TouchTarget& t = touchTargets[static_cast<size_t>(i)];
            if (t.action != TA_AnimeMatchPickRow && t.action != TA_AnimeMatchClose) continue;
            if (x < t.x || y < t.y || x >= t.x + t.w || y >= t.y + t.h) continue;
            if (t.action == TA_AnimeMatchPickRow) chooseAnimeMatchPickerIndex(t.a);
            else matchPickerOpen = false;
            return;
        }
        matchPickerOpen = false;
        return;
    }
    for (int i = static_cast<int>(touchTargets.size()) - 1; i >= 0; --i) {
        const TouchTarget& t = touchTargets[static_cast<size_t>(i)];
        if (x < t.x || y < t.y || x >= t.x + t.w || y >= t.y + t.h) continue;
        if (oskOpen) {
            if (t.action == TA_OskKey) oskActivate(t.a, t.b);
            else if (t.action == TA_OskAction) oskActivate(kOskLetterRows, t.a);
            return;
        }
        switch (t.action) {
            case TA_Nav:
                enterSection(t.a);
                return;
            case TA_SearchBar:
                openSearchKeyboard();
                return;
            case TA_HomeCard: {
                // a = index in the shelf (or hero slide), b = shelf kind (0..5).
                const int kind = t.b;
                const int idx = t.a;
                if (kind == 1) {
                    std::vector<ProgressEntry> recent = continueEntries();
                    if (idx >= 0 && idx < static_cast<int>(recent.size())) {
                        homeSel[1] = idx;
                        openProgressEntry(recent[static_cast<size_t>(idx)]);
                    }
                } else if (kind >= 0 && kind < 6) {
                    std::vector<MediaItem> items = homeShelfItems(kind);
                    if (idx >= 0 && idx < static_cast<int>(items.size())) {
                        homeRowKind = kind;
                        homeSel[kind] = idx;
                        openItem(items[static_cast<size_t>(idx)]);
                    }
                }
                return;
            }
            case TA_RemoveProgress: {
                std::vector<ProgressEntry> recent = continueEntries();
                if (t.a >= 0 && t.a < static_cast<int>(recent.size())) {
                    removeProgressEntry(recent[static_cast<size_t>(t.a)].key);
                    hudNotice = "Removed from Continue Watching";
                    hudNoticeTimer = 2.5f;
                }
                return;
            }
            case TA_BrowseTab: {
                const int kind = screen == Screen::Movies ? 0 : (screen == Screen::TvShows ? 1 : -1);
                if (kind < 0) return;
                const int tabCount = kind == 0 ? kMovieTabCount : kSeriesTabCount;
                if (t.a >= 0 && t.a < tabCount) {
                    browseTab[kind] = t.a;
                    browseSel[kind] = 0;
                    browseScroll[kind] = 0;
                    browseChipFocus[kind] = false;
                    ensureSection(screen);
                }
                return;
            }
            case TA_BrowseCard: {
                const int kind = screen == Screen::Movies ? 0 : (screen == Screen::TvShows ? 1 : -1);
                if (kind < 0) return;
                std::shared_ptr<BrowseState> st = browseStates[kind][browseTab[kind]];
                if (!st) return;
                MediaItem item;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (t.a >= 0 && t.a < static_cast<int>(st->items.size())) {
                        item = st->items[static_cast<size_t>(t.a)];
                    }
                }
                if (item.id.empty()) return;
                browseSel[kind] = t.a;
                openItem(item);
                return;
            }
            case TA_AnimeTab: {
                if (t.a >= 0 && t.a < kAnimeTabCount) {
                    animeTab = t.a;
                    animeSel = 0;
                    animeScroll = 0;
                    animeChipFocus = false;
                    ensureSection(Screen::Anime);
                }
                return;
            }
            case TA_AnimeCard: {
                const int tabIdx = std::max(0, std::min(kAnimeTabCount - 1, animeTab));
                if (kAnimeTabs[tabIdx].onePace) {
                    std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
                    OnePaceTitle picked;
                    bool ok = false;
                    if (pc) {
                        std::lock_guard<std::mutex> lk(pc->m);
                        if (t.a >= 0 && t.a < static_cast<int>(pc->items.size())) {
                            picked = pc->items[static_cast<size_t>(t.a)];
                            ok = true;
                        }
                    }
                    if (ok && !picked.item.id.empty()) {
                        animeSel = t.a;
                        openOnePace(picked);
                    }
                    return;
                }
                std::shared_ptr<AnimeState> st = animeStates[animeTab];
                AnimeItem picked;
                if (st) {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (t.a >= 0 && t.a < static_cast<int>(st->items.size())) {
                        picked = st->items[static_cast<size_t>(t.a)];
                    }
                }
                if (picked.id > 0 || !picked.namiId.empty()) {
                    animeSel = t.a;
                    openAnime(picked);
                }
                return;
            }
            case TA_SearchFilter: {
                if (t.a >= 0 && t.a < kSearchFilterCount) {
                    searchFilter = t.a;
                    searchSel = 0;
                    searchScroll = 0;
                    searchChipFocus = false;
                }
                return;
            }
            case TA_SearchCard: {
                const std::vector<SearchResult> vis = visibleSearchResults();
                if (t.a >= 0 && t.a < static_cast<int>(vis.size())) {
                    searchSel = t.a;
                    handleSearchResult(vis[static_cast<size_t>(t.a)]);
                }
                return;
            }
            case TA_DetailFavorite: {
                toggleDetailFavorite();
                return;
            }
            case TA_AnimeMatchPick:
                openAnimeMatchPicker();
                return;
            case TA_DetailPlay: {
                if (detailAnime) {
                    startAnimeMovieSources();
                    return;
                }
                if (detailItem.type == "series") {
                    std::shared_ptr<DetailState> st = detailState;
                    const std::vector<SeasonGroup> groups = detailSeasonGroups();
                    Episode ep;
                    bool ok = false;
                    if (st && !groups.empty()) {
                        const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
                        const std::vector<int>& idxs = groups[static_cast<size_t>(gi)].episodeIndexes;
                        if (!idxs.empty()) {
                            const int localSel = std::max(0, std::min(static_cast<int>(idxs.size()) - 1, detailSel));
                            std::lock_guard<std::mutex> lk(st->m);
                            const int idx = idxs[static_cast<size_t>(localSel)];
                            if (idx >= 0 && idx < static_cast<int>(st->episodes.size())) {
                                ep = st->episodes[static_cast<size_t>(idx)];
                                ok = true;
                            }
                        }
                    }
                    if (ok && !detailItem.id.empty()) {
                        sourcesReturn = Screen::Detail;
                        screen = Screen::Sources;
                        startSources("series", ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode),
                                     detailItem.name, ep.season, ep.episode, ep.name, ep.id);
                    }
                } else if (!detailItem.id.empty()) {
                    sourcesReturn = Screen::Detail;
                    screen = Screen::Sources;
                    startSources("movie", detailItem.id, detailItem.name);
                }
                return;
            }
            case TA_DetailEpisode: {
                if (detailAnime) {
                    std::vector<AnimeEpisode> animeEps;
                    std::vector<SeasonGroup> groups = animeDetailSeasonGroups(&animeEps);
                    if (groups.empty()) return;
                    const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
                    const SeasonGroup& g = groups[static_cast<size_t>(gi)];
                    if (t.a < 0 || t.a >= static_cast<int>(g.episodeIndexes.size())) return;
                    detailSeason = gi;
                    detailSel = t.a;
                    detailSeasonFocus = false;
                    playAnimeEpisode(g.episodeIndexes[static_cast<size_t>(t.a)]);
                    return;
                }
                std::shared_ptr<DetailState> st = detailState;
                std::vector<SeasonGroup> groups = detailSeasonGroups();
                if (groups.empty()) return;
                const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
                const SeasonGroup& g = groups[static_cast<size_t>(gi)];
                if (t.a < 0 || t.a >= static_cast<int>(g.episodeIndexes.size())) return;
                Episode ep;
                bool ok = false;
                if (st) {
                    std::lock_guard<std::mutex> lk(st->m);
                    const int idx = g.episodeIndexes[static_cast<size_t>(t.a)];
                    if (idx >= 0 && idx < static_cast<int>(st->episodes.size())) {
                        ep = st->episodes[static_cast<size_t>(idx)];
                        ok = true;
                    }
                }
                if (!ok || detailItem.id.empty()) return;
                detailSeason = gi;
                detailSel = t.a;
                detailSeasonFocus = false;
                sourcesReturn = Screen::Detail;
                screen = Screen::Sources;
                startSources("series", ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode),
                             detailItem.name, ep.season, ep.episode, ep.name, ep.id);
                return;
            }
            case TA_DetailSeason: {
                // t.a > 0: next season, t.a < 0: previous season.
                if (detailAnime) {
                    std::vector<SeasonGroup> groups = animeDetailSeasonGroups();
                    if (groups.size() < 2) return;
                    const int n = static_cast<int>(groups.size());
                    detailSeason = (detailSeason + (t.a >= 0 ? 1 : n - 1)) % n;
                } else {
                    if (detailItem.type != "series") return;
                    std::vector<SeasonGroup> groups = detailSeasonGroups();
                    if (groups.size() < 2) return;
                    const int n = static_cast<int>(groups.size());
                    detailSeason = (detailSeason + (t.a >= 0 ? 1 : n - 1)) % n;
                }
                detailSel = 0;
                detailScroll = 0;
                detailSeasonFocus = true;
                return;
            }
            case TA_DetailWatched:
                if (kAnimeEdition && detailOnePace) toggleOnePaceEpisode();
                return;
            case TA_DetailArcWatched:
                if (kAnimeEdition && detailOnePace) toggleOnePaceArc();
                return;
            case TA_DetailTab:
                activateAnimeTab(t.a);
                return;
            case TA_DetailLink:
                openAnimeLink(t.a);
                return;
            case TA_LibraryRow: {
                if (t.a == 0) {
                    favSel = 0;
                    favScroll = 0;
                    favFilter = 0;
                    favChipFocus = false;
                    screen = Screen::Favorites;
                } else if (t.a == 1) {
                    dlSel = 0;
                    dlScroll = 0;
                    refreshDownloads();
                    dlRefreshTimer = 0.4f;
                    screen = Screen::Downloads;
                } else if (t.a == 2) {
                    addonsSel = 0;
                    addonsScroll = 0;
                    screen = Screen::Addons;
                } else {
                    settingsSel = 0;
                    settingsScroll = 0;
                    screen = Screen::Settings;
                }
                return;
            }
            case TA_FavFilter: {
                if (t.a >= 0 && t.a < 3) {
                    favFilter = t.a;
                    favSel = 0;
                    favScroll = 0;
                    favChipFocus = false;
                }
                return;
            }
            case TA_FavCard: {
                const std::vector<FavoriteEntry> filtered = filteredFavorites();
                if (t.a >= 0 && t.a < static_cast<int>(filtered.size())) {
                    favSel = t.a;
                    openItem(mediaFromFavorite(filtered[static_cast<size_t>(t.a)]));
                }
                return;
            }
            case TA_FavRemove: {
                const std::vector<FavoriteEntry> filtered = filteredFavorites();
                const int idx = t.a >= 0 ? t.a : favSel;
                if (idx >= 0 && idx < static_cast<int>(filtered.size())) {
                    favorites.remove(filtered[static_cast<size_t>(idx)].id);
                    favoritesDirty = true;
                    saveFavoritesNow();
                    hudNotice = "Removed from My List";
                    hudNoticeTimer = 2.0f;
                }
                return;
            }
            case TA_DlRow: {
                if (t.a >= 0 && t.a < static_cast<int>(dlEntries.size())) {
                    dlSel = t.a;
                    const DownloadEntry e = dlEntries[static_cast<size_t>(t.a)];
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
                return;
            }
            case TA_AddonRow: {
                if (t.a >= 0 && t.a < static_cast<int>(addons.size())) {
                    addonsSel = t.a;
                    toggleAddon(t.a);
                }
                return;
            }
            case TA_UpdateAddons:
                updateAddons();
                return;
            case TA_SourcesCard: {
                std::shared_ptr<SourcesState> st = sourcesState;
                StreamSource src;
                bool ok = false;
                if (st) {
                    std::lock_guard<std::mutex> lk(st->m);
                    if (t.a >= 0 && t.a < static_cast<int>(st->sources.size())) {
                        src = st->sources[static_cast<size_t>(t.a)];
                        ok = true;
                    }
                }
                if (ok && !src.url.empty()) {
                    sourcesSel = t.a;
                    if (kAnimeEdition) {
                        sourcesPage = sourcesSel / kAnimeSourcesPageSize;
                        animeAutoPending = false;
                        animeAutoTrying = false;
                        animeAutoSession = false;
                        animeAutoTried.clear();
                    }
                    clearStallState();
                    resetPlayFailover();
                    stallBudget.reset();
                    if (src.isTorrent || src.url.compare(0, 7, "magnet:") == 0) beginPlayTorrent(src);
                    else beginPlay(src);
                }
                return;
            }
            case TA_SourcesPage: {
                if (kAnimeEdition && sourcesState) {
                    int count = 0;
                    {
                        std::lock_guard<std::mutex> lk(sourcesState->m);
                        count = static_cast<int>(sourcesState->sources.size());
                    }
                    if (count > 0) goToSourcePage(sourcesSel, sourcesPage, count, sourcesPage + (t.a < 0 ? -1 : 1));
                }
                return;
            }
            case TA_RefreshSources:
                autoPlayNextSource = false;
                startSources(sourceType, sourceId, sourceTitle, sourceSeason, sourceEpisode, std::string(),
                             sourceStreamId);
                return;
            case TA_SettingsRow:
                settingsSel = std::max(0, t.a);
                if (kAnimeEdition && t.a == 1) toggleAnimeAudio(1);
                else if (kAnimeEdition && t.a == 2) cycleAnimeBestStream(1);
                else if (t.a == 0) changeTheme(1);
                return;
            case TA_ThemePick:
                settingsSel = 0;
                setThemeIndex(t.a);
                hudNotice = std::string("Theme: ") + themeAt(themeIndex).name;
                hudNoticeTimer = 2.0f;
                return;
            case TA_TorrentFile:
                if (screen == Screen::Player && torrentPickOpen) {
                    torrentPickSel = std::max(0, t.a);
                    confirmTorrentFile(torrentPickSel);
                }
                return;
            case TA_TorrentFileCancel:
                if (screen == Screen::Player && torrentPickOpen) {
                    if (torrentPickInPlayback) {
                        torrentPickOpen = false;
                        torrentPickInPlayback = false;
                        applog::info("torrent", "file picker closed");
                    } else {
                        cancelTorrentPlayback();
                    }
                }
                return;
            case TA_PlayerFiles:
                if (screen == Screen::Player && torrentActive && torrentLoaded && !torrentPickOpen) {
                    openTorrentPickerInPlayback();
                }
                return;
            case TA_PlayerToggleHud:
                if (subMenuOpen || audioMenuOpen) {
                    subMenuOpen = false;
                    audioMenuOpen = false;
                    return;
                }
                showHud = !showHud;
                return;
            case TA_PlayerPlay:
                player.togglePause();
                showHud = true;
                return;
            case TA_PlayerBack:
                saveProgressNow(true);
                autoPlayNextSource = false;
                upNext.stop();
                skipIntro.reset();
                clearStallState();
                stallBudget.reset();
                player.stop();
                stopTorrent();
                screen = playerReturn;
                return;
            case TA_PlayerSubtitles:
                openSubtitleMenu();
                return;
            case TA_PlayerAudio:
                openAudioMenu();
                return;
            case TA_PlayerLock:
                playerLocked = true;
                showHud = false;
                subMenuOpen = false;
                audioMenuOpen = false;
                unlockHold = 0.0f;
                lockMsgTimer = 3.0f;
                pendingSwipeX = 0;
                pendingSwipeY = 0;
                tapPending = false;
                applog::info("play", "screen locked (touch)");
                return;
            case TA_PlayerBack10:
                player.seekRelative(-10.0);
                resetAnimeStall();
                showHud = true;
                return;
            case TA_PlayerFwd10:
                player.seekRelative(10.0);
                resetAnimeStall();
                showHud = true;
                return;
            case TA_PlayerSkipIntro:
                if (skipIntro.visible()) {
                    player.seekAbsolute(skipIntro.skip(player.position(), player.duration()));
                    resetAnimeStall();
                    hudNotice = "Skipped intro";
                    hudNoticeTimer = 2.0f;
                }
                return;
            case TA_PlayerNext:
                goToNextEpisode();
                return;
            case TA_SubRow:
                chooseSubtitleRow(t.a);
                hudNotice = "Subtitles: " + subtitleLabel;
                hudNoticeTimer = 3.0f;
                return;
            case TA_SubClose:
                subMenuOpen = false;
                return;
            case TA_AudioRow:
                chooseAudioRow(t.a);
                hudNotice = "Audio: " + audioLabel;
                hudNoticeTimer = 3.0f;
                return;
            case TA_AudioClose:
                audioMenuOpen = false;
                return;
            case TA_UpNextPlay:
                goToNextEpisode();
                return;
            case TA_UpNextDismiss:
                upNext.dismiss();
                hudNotice = "Up Next cancelled";
                hudNoticeTimer = 3.0f;
                return;
            case TA_OpenGuide:
                openGuide();
                return;
            case TA_GuideRow:
                if (kAnimeEdition && t.a >= 0 && t.a < watchGuideArcCount()) {
                    // First tap selects the arc; a tap on the selected arc opens it, like A.
                    if (t.a == guideSel) {
                        guideOpenArc(t.a);
                    } else {
                        guideSel = t.a;
                    }
                }
                return;
            case TA_GuideStart:
                if (kAnimeEdition) {
                    guideSel = 0;
                    guideScroll = 0;
                }
                return;
            default:
                return;
        }
    }
}

void App::Impl::applySwipe(int sx, int sy) {
    if (oskOpen) return;
    if (screen == Screen::Player) {
        if (playerLocked || subMenuOpen || audioMenuOpen || torrentPickOpen) return;
        if (sx != 0) {
            player.seekRelative(sx > 0 ? 10.0 : -10.0);
            resetAnimeStall();
            showHud = true;
        }
        return;
    }
    const int dirX = sx > 0 ? 1 : (sx < 0 ? -1 : 0);
    const int dirY = sy > 0 ? 1 : (sy < 0 ? -1 : 0);
    switch (screen) {
        case Screen::Home: {
            std::vector<int> avail;
            for (int k = 0; k < 6; ++k) {
                if (homeShelfAvailable(k)) avail.push_back(k);
            }
            if (avail.empty()) break;
            if (dirY != 0) {
                auto it = std::find(avail.begin(), avail.end(), homeRowKind);
                int idx = static_cast<int>(it - avail.begin());
                idx = std::max(0, std::min(static_cast<int>(avail.size()) - 1, idx + dirY));
                homeRowKind = avail[static_cast<size_t>(idx)];
            }
            if (dirX != 0) {
                const int count = static_cast<int>(homeShelfItems(homeRowKind).size());
                if (count > 0) {
                    homeSel[homeRowKind] = std::max(0, std::min(count - 1, homeSel[homeRowKind] + dirX));
                }
            }
            break;
        }
        case Screen::Movies:
        case Screen::TvShows: {
            const int kind = screen == Screen::Movies ? 0 : 1;
            const int tabCount = kind == 0 ? kMovieTabCount : kSeriesTabCount;
            std::shared_ptr<BrowseState> st = browseStates[kind][browseTab[kind]];
            int count = 0;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                count = static_cast<int>(st->items.size());
            }
            if (browseChipFocus[kind] && dirX != 0) {
                browseTab[kind] = (browseTab[kind] + (dirX > 0 ? 1 : tabCount - 1)) % tabCount;
                browseSel[kind] = 0;
                browseScroll[kind] = 0;
                browseChipFocus[kind] = false;
                ensureSection(screen);
                break;
            }
            if (count <= 0) break;
            if (dirY != 0) {
                const int nsel = browseSel[kind] + dirY * kGridCols;
                if (nsel < 0) browseChipFocus[kind] = true;
                else browseSel[kind] = std::max(0, std::min(count - 1, nsel));
            }
            if (dirX != 0) browseSel[kind] = std::max(0, std::min(count - 1, browseSel[kind] + dirX));
            break;
        }
        case Screen::Anime: {
            int count = 0;
            if (kAnimeTabs[std::max(0, std::min(kAnimeTabCount - 1, animeTab))].onePace) {
                std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
                if (pc) {
                    std::lock_guard<std::mutex> lk(pc->m);
                    count = static_cast<int>(pc->items.size());
                }
            } else {
                std::shared_ptr<AnimeState> st = animeStates[animeTab];
                if (st) {
                    std::lock_guard<std::mutex> lk(st->m);
                    count = static_cast<int>(st->items.size());
                }
            }
            if (animeChipFocus && dirX != 0) {
                animeTab = (animeTab + (dirX > 0 ? 1 : kAnimeTabCount - 1)) % kAnimeTabCount;
                animeSel = 0;
                animeScroll = 0;
                animeChipFocus = false;
                ensureSection(Screen::Anime);
                break;
            }
            if (count <= 0) break;
            if (dirY != 0) {
                const int nsel = animeSel + dirY * kGridCols;
                if (nsel < 0) animeChipFocus = true;
                else animeSel = std::max(0, std::min(count - 1, nsel));
            }
            if (dirX != 0) animeSel = std::max(0, std::min(count - 1, animeSel + dirX));
            break;
        }
        case Screen::Search: {
            const int count = static_cast<int>(visibleSearchResults().size());
            if (searchChipFocus && dirX != 0) {
                searchFilter = (searchFilter + (dirX > 0 ? 1 : kSearchFilterCount - 1)) % kSearchFilterCount;
                searchSel = 0;
                searchScroll = 0;
                searchChipFocus = false;
                break;
            }
            if (count <= 0) break;
            if (dirY != 0) {
                const int nsel = searchSel + dirY * kGridCols;
                if (nsel < 0) searchChipFocus = true;
                else searchSel = std::max(0, std::min(count - 1, nsel));
            }
            if (dirX != 0) searchSel = std::max(0, std::min(count - 1, searchSel + dirX));
            break;
        }
        case Screen::Favorites: {
            const std::vector<FavoriteEntry> filtered = filteredFavorites();
            const int count = static_cast<int>(filtered.size());
            if (favChipFocus && dirX != 0) {
                favFilter = (favFilter + (dirX > 0 ? 1 : 2)) % 3;
                favSel = 0;
                favScroll = 0;
                favChipFocus = false;
                break;
            }
            if (count <= 0) break;
            if (dirY != 0) {
                const int nsel = favSel + dirY * kGridCols;
                if (nsel < 0) favChipFocus = true;
                else favSel = std::max(0, std::min(count - 1, nsel));
            }
            if (dirX != 0) favSel = std::max(0, std::min(count - 1, favSel + dirX));
            break;
        }
        case Screen::Detail: {
            if (detailItem.type != "series") break;
            if (detailAnime) {
                if (animeDetailItem().isMovie || detailTab != 0) break;
                std::vector<SeasonGroup> groups = animeDetailSeasonGroups();
                if (groups.empty()) break;
                const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
                const int groupSize = static_cast<int>(groups[static_cast<size_t>(gi)].episodeIndexes.size());
                if (dirX != 0 && groups.size() > 1 && detailSeasonFocus) {
                    const int n = static_cast<int>(groups.size());
                    detailSeason = (detailSeason + (dirX > 0 ? 1 : n - 1)) % n;
                    detailSel = 0;
                    detailScroll = 0;
                } else if (dirY != 0 && groupSize > 0) {
                    if (detailSeasonFocus) {
                        if (dirY > 0) detailSeasonFocus = false;
                    } else if (groups.size() > 1 && dirY < 0 && detailSel == 0) {
                        detailSeasonFocus = true;
                    } else {
                        moveSel(detailSel, detailScroll, groupSize, dirY, kRowsEpisodes);
                    }
                }
                break;
            }
            std::vector<SeasonGroup> groups = detailSeasonGroups();
            if (groups.empty()) break;
            const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
            const int groupSize = static_cast<int>(groups[static_cast<size_t>(gi)].episodeIndexes.size());
            if (dirX != 0 && groups.size() > 1 && detailSeasonFocus) {
                const int n = static_cast<int>(groups.size());
                detailSeason = (detailSeason + (dirX > 0 ? 1 : n - 1)) % n;
                detailSel = 0;
                detailScroll = 0;
            } else if (dirY != 0 && groupSize > 0) {
                if (detailSeasonFocus) {
                    if (dirY > 0) detailSeasonFocus = false;
                } else if (groups.size() > 1 && dirY < 0 && detailSel == 0) {
                    detailSeasonFocus = true;
                } else {
                    moveSel(detailSel, detailScroll, groupSize, dirY, kRowsEpisodes);
                }
            }
            break;
        }
        case Screen::Sources: {
            std::shared_ptr<SourcesState> st = sourcesState;
            int count = 0;
            if (st) {
                std::lock_guard<std::mutex> lk(st->m);
                count = static_cast<int>(st->sources.size());
            }
            if (kAnimeEdition) {
                // Vidiio Anime: 10 links per page. Up/Down moves (and follows the page),
                // Left/Right swipes flip the page.
                if (count > 0) {
                    if (dirY != 0) moveSourceSelection(sourcesSel, sourcesPage, count, dirY);
                    if (dirX != 0) goToSourcePage(sourcesSel, sourcesPage, count, sourcesPage + dirX);
                }
            } else if (dirY != 0 && count > 0) {
                moveSel(sourcesSel, sourcesScroll, count, dirY, kRowsSources);
            }
            break;
        }
        case Screen::Downloads:
            if (dirY != 0 && !dlEntries.empty()) {
                moveSel(dlSel, dlScroll, static_cast<int>(dlEntries.size()), dirY, kRowsDownloads);
            }
            break;
        case Screen::Addons:
            if (dirY != 0 && !addons.empty()) {
                moveSel(addonsSel, addonsScroll, static_cast<int>(addons.size()), dirY, kRowsAddons);
            }
            break;
        case Screen::Library:
            if (dirY != 0) moveSel(librarySel, libraryScroll, 4, dirY, kRowsLibrary);
            break;
        case Screen::Guide:
            if (kAnimeEdition && dirY != 0) {
                guideSel = std::max(0, std::min(watchGuideArcCount() - 1, guideSel + dirY));
            }
            break;
        default:
            break;
    }
}

void App::Impl::beginPlay(const StreamSource& src) {
    // A web page or broken playlist never loads in mpv ("Unrecognized file format"); say so
    // on the Sources screen instead of opening the player.
    if (isNonVideoSource(src)) {
        hudNotice = src.health.note == "Bad playlist"
                        ? "This playlist is broken. Pick another source."
                        : "This link is a web page, not a video. Pick another source.";
        hudNoticeTimer = 3.5f;
        applog::info("play", "blocked " + src.serverName + ": " + src.health.note);
        return;
    }
    playbackAudio = animePickAudio();
    applog::info("play", "start: " + src.serverName + " | addon=" + src.sourceName + " | quality=" +
                             src.quality + " | host=" + applog::urlHost(src.url) +
                             (src.isM3u8 ? " | HLS" : "") + " | headers=" +
                             std::to_string(src.headers.size()) +
                             (kAnimeEdition ? std::string(" | audio=") + animeAudioLabel(playbackAudio)
                                            : std::string()));
    stopTorrent();
    playerReturn = Screen::Sources;
    playingSourceUrl = src.url;
    animeAutoAudioChecked = false;
    endStallBuffering();
    resetAnimeStall();
    if (!playerReady) {
        playerReady = player.init(kScreenW, kScreenH);
        if (playerReady) player.setVolume(volume);
    }
    playerError.clear();
    animeFailCause = FailCause::Failed;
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
    playerLocked = false;
    unlockHold = 0.0f;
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
    audioMenuOpen = false;
    subDownload.reset();
    subtitlePending = -2;

    // Resume where the viewer stopped (Android: 30 s minimum, not near the end). After a
    // stall, the live stall position wins over the last saved point.
    double resume = progress.resumePosition(playKey);
    // A stall position is kept while failover loads sources: if a source fails to load,
    // the next one still starts there. Drop it only when another episode starts.
    if (stallResumePos >= 0.0 && stallResumeKey == playKey) {
        resume = stallResumePos;
        applog::info("play", "stall failover: start " + src.serverName + " at " + fmtTime(resume));
    } else {
        clearStallResume();
    }
    if (resume > 0.0) {
        hudNotice = "Resumed at " + fmtTime(resume);
        hudNoticeTimer = 4.0f;
    }
    applyPlayerLanguageMode();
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

// Vidiio Anime: index of the best checked stream for the chosen audio (a working direct
// link first, then a torrent), skipping the URLs in tried. When none is ready, queue the
// next unchecked page and set waiting while a page check, a retry or an addon is still
// left. Returns -1 when no stream can be played yet.
int App::Impl::nextAnimeStream(const std::vector<std::string>& tried, bool& waiting) {
#ifdef VIDIIO_ANIME_EDITION
    waiting = false;
    std::shared_ptr<SourcesState> st = sourcesState;
    if (!st) return -1;
    int queuePage = -1;
    int idx = -1;
    {
        std::lock_guard<std::mutex> lk(st->m);
        idx = pickBestStreamIndex(st->sources, animePickAudio(), tried);
        if (idx < 0) {
            syncSourcePages(*st);
            for (int p = 0; p < static_cast<int>(st->pageState.size()); ++p) {
                const unsigned char ps = st->pageState[static_cast<size_t>(p)];
                if (ps == 2) continue;
                if (ps == 0) queuePage = p;
                break;
            }
            waiting = queuePage >= 0 || !st->fetchDone || sourceCheckBusy(*st);
        }
    }
    if (queuePage >= 0) requestSourcePage(queuePage);
    return idx;
#else
    (void)tried;
    (void)waiting;
    return -1;
#endif
}

// Vidiio Anime: start the stream at index idx (already picked by nextAnimeStream).
void App::Impl::startAnimeAutoStream(int idx) {
#ifdef VIDIIO_ANIME_EDITION
    std::shared_ptr<SourcesState> st = sourcesState;
    if (!st || idx < 0) return;
    StreamSource src;
    {
        std::lock_guard<std::mutex> lk(st->m);
        if (idx >= static_cast<int>(st->sources.size())) return;
        src = st->sources[static_cast<size_t>(idx)];
    }
    if (src.url.empty()) return;
    animeAutoTried.push_back(src.url);
    sourcesSel = idx;
    sourcesPage = idx / kAnimeSourcesPageSize;
    const bool torrent = src.isTorrent || src.url.compare(0, 7, "magnet:") == 0;
    applog::info("play", "auto best: trying " + std::string(torrent ? "torrent " : "") +
                             src.serverName + " | " + sourceStatusLabel(src.health.status) +
                             (src.health.note.empty() ? std::string() : " " + src.health.note) +
                             " | audio=" + animeAudioLabel(animePickAudio()));
    if (torrent) beginPlayTorrent(src);
    else beginPlay(src);
#else
    (void)idx;
#endif
}

// Vidiio Anime: stop the player and go back to Sources while auto-play waits for the next
// page check. The tried URLs are kept so a failed link is not picked again.
void App::Impl::parkAnimeAuto(const std::string& notice) {
#ifdef VIDIIO_ANIME_EDITION
    animeAutoPending = true;
    animeAutoTrying = false;
    animeAutoAudioChecked = false;
    playerError.clear();
    animeFailCause = FailCause::Failed;
    playerLocked = false;
    unlockHold = 0.0f;
    // Auto-play continues after the page check: keep the live stall position and the
    // failover budget for the next stream, and only end the buffering log and reset the
    // guard.
    endStallBuffering();
    resetAnimeStall();
    player.stop();
    stopTorrent();
    screen = Screen::Sources;
    hudNotice = notice;
    hudNoticeTimer = 3.0f;
#else
    (void)notice;
#endif
}

// Vidiio Anime auto-play: try the next untried working source for the chosen audio (direct
// links first, then torrents). When the checked pages run out of working links, the next
// unchecked page is checked and auto-play resumes on Sources. Returns false when no stream
// is left.
bool App::Impl::tryNextAutoStream() {
#ifdef VIDIIO_ANIME_EDITION
    if (!animeAutoTrying) return false;
    bool waiting = false;
    const int idx = nextAnimeStream(animeAutoTried, waiting);
    if (idx >= 0) {
        startAnimeAutoStream(idx);
        return true;
    }
    if (!waiting) return false;
    parkAnimeAuto(std::string(animeSwitchReason()) + " Checking the next page for a " +
                  animeAudioLabel(animePickAudio()) + " stream...");
    applog::info("play", "auto best: no working link on the checked pages; checking the next page");
    return true;
#else
    return false;
#endif
}

void App::Impl::autoPlayGiveUp(const std::string& notice) {
#ifdef VIDIIO_ANIME_EDITION
    animeAutoPending = false;
    autoPlayNextSource = false;
    animeAutoTrying = false;
    animeAutoSession = false;
    animeAutoAudioChecked = false;
    animeAutoTried.clear();
    playerError.clear();
    animeFailCause = FailCause::Failed;
    playerLocked = false;
    unlockHold = 0.0f;
    clearStallState();
    stallBudget.reset();
    player.stop();
    stopTorrent();
    screen = Screen::Sources;
    hudNotice = notice;
    hudNoticeTimer = 4.0f;
    applog::info("play", "auto best: stopped: " + notice);
#else
    (void)notice;
#endif
}

// Vidiio Anime: the stall and buffering failover budget is used up. Stop and return to the
// Sources list with a clear notice instead of checking more sources and pages.
void App::Impl::animeStallBudgetStop() {
#ifdef VIDIIO_ANIME_EDITION
    const std::string notice = "Streams kept stalling or buffering. Pick another source.";
    animeAutoPending = false;
    autoPlayNextSource = false;
    animeAutoTrying = false;
    animeAutoSession = false;
    animeAutoAudioChecked = false;
    animeAutoTried.clear();
    playerError.clear();
    animeFailCause = FailCause::Failed;
    clearStallState();
    playerLocked = false;
    unlockHold = 0.0f;
    player.stop();
    stopTorrent();
    screen = Screen::Sources;
    hudNotice = notice;
    hudNoticeTimer = 5.0f;
    applog::warn("play", "stall budget: stopped after " +
                             std::to_string(stallBudget.switches()) +
                             " stalled/buffering switches: " + notice);
    stallBudget.reset();
#endif
}

// Vidiio Anime: short HUD text that says why the player switched away from a stream.
const char* App::Impl::animeSwitchReason() const {
#ifdef VIDIIO_ANIME_EDITION
    if (animeFailCause == FailCause::Stalled) return "Stream stalled.";
    if (animeFailCause == FailCause::BufferedTooLong) return "Stream buffered too long.";
    if (animeFailCause == FailCause::AudioMismatch) return "Audio does not match.";
#endif
    return "Stream failed.";
}

// Start a fresh failure-failover session: the next stream the viewer picks may auto-switch.
void App::Impl::resetPlayFailover() {
    playFailoverTried.clear();
    playFailoverCount = 0;
    mainFailover.reset();
}

// Stall detection (both editions): start fresh after a seek or a new stream.
void App::Impl::resetAnimeStall() {
    animeStall.reset();
}

// Drop the live stall position kept for the next failover start (both editions).
void App::Impl::clearStallResume() {
    stallResumePos = -1.0;
    stallResumeKey.clear();
}

// Close an open buffering log line and clear the cache-wait state (both editions).
void App::Impl::endStallBuffering() {
    if (stallBuffering) {
        char secs[32];
        std::snprintf(secs, sizeof(secs), "%.1f", stallBufferingSec);
        applog::info("play", "stall guard: buffering ended after " + std::string(secs) +
                                 " s at " + fmtTime(player.position()) + " (" + playerTitle + ")");
    }
    stallBuffering = false;
    stallBufferingSec = 0.0;
}

// Clear all stall state when playback ends, a new episode starts, or the viewer picks a
// source: close the buffering log line, reset the guard, and drop the kept stall position.
void App::Impl::clearStallState() {
    endStallBuffering();
    resetAnimeStall();
    clearStallResume();
}

// The current stream failed in the player (network, bad container, unsupported codec, no
// video track, dead torrent). Switch to the next working source instead of stopping on an
// error card. Vidiio Anime: when the checked pages have no working link left, check
// the next unchecked page and resume auto-play on Sources. Returns false when no candidate
// is left (then the card is shown).
bool App::Impl::tryNextSourceAfterError() {
    if (playingSourceUrl.empty()) return false;
#ifdef VIDIIO_ANIME_EDITION
    // Vidiio Anime: a stalled or long-buffering stream counts against the failover budget.
    // Once the budget is used up, stop with a notice instead of checking more pages.
    if (kAnimeEdition && !stallBudget.takeSwitch(animeFailCause)) {
        animeStallBudgetStop();
        return true;
    }
#endif
    std::shared_ptr<SourcesState> st = sourcesState;
    StreamSource src;
    int idx = -1;
#ifdef VIDIIO_ANIME_EDITION
    if (kAnimeEdition) {
        bool waiting = false;
        if (animeAutoTried.empty() || animeAutoTried.back() != playingSourceUrl) {
            animeAutoTried.push_back(playingSourceUrl);
        }
        idx = nextAnimeStream(animeAutoTried, waiting);
        if (idx < 0) {
            if (!waiting) return false;
            // Check the next unchecked page, then let auto-play on Sources start the stream.
            resetPlayFailover();
            parkAnimeAuto(std::string(animeSwitchReason()) + " Checking the next page for a " +
                          animeAudioLabel(animePickAudio()) + " stream...");
            applog::warn("play",
                         "failover: no working link on the checked pages; checking the next page");
            return true;
        }
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            if (idx < static_cast<int>(st->sources.size())) {
                src = st->sources[static_cast<size_t>(idx)];
            }
        }
    } else
#endif
    {
        // Vidiio (main build): at most 3 automatic switches in all, stalls and long
        // buffering included (the player loop feeds them into this error flow). One
        // stream that plays with progress for 60 s clears the count (MainFailoverCounter).
        // Vidiio Anime has no 3-switch cap: animeAutoTried and the checked pages decide,
        // with a separate budget for stalls and long buffering (stallBudget).
        if (mainFailover.exhausted()) return false;
        if (playFailoverTried.empty() || playFailoverTried.back() != playingSourceUrl) {
            playFailoverTried.push_back(playingSourceUrl);
        }
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            idx = nextWorkingDirectIndex(st->sources, playFailoverTried);
            if (idx >= 0) src = st->sources[static_cast<size_t>(idx)];
        }
    }
    if (idx < 0 || src.url.empty()) return false;
    if (kAnimeEdition) {
        animeAutoTried.push_back(src.url);
        ++playFailoverCount;
    } else {
        // Count the switch in the main failover counter (the cap was checked above).
        if (!mainFailover.takeSwitch()) return false;
        playFailoverTried.push_back(src.url);
    }
    sourcesSel = idx;
    if (kAnimeEdition) sourcesPage = idx / kAnimeSourcesPageSize;
    else sourcesScroll = std::max(0, idx - kRowsSources / 2);
    // Main build shows "n/3"; Vidiio Anime has no fixed cap, so it shows just the count.
    const std::string failoverTries =
        kAnimeEdition ? std::to_string(playFailoverCount)
                      : std::to_string(mainFailover.switches()) + "/" +
                            std::to_string(kMaxMainFailovers);
    applog::warn("play", "failover " + failoverTries + ": " + playerTitle +
                             " failed; trying " + src.serverName + " | " +
                             sourceStatusLabel(src.health.status));
    const std::string switchNotice = animeSwitchReason();
    if (src.isTorrent || src.url.compare(0, 7, "magnet:") == 0) beginPlayTorrent(src);
    else beginPlay(src);
    hudNotice = switchNotice + " Trying another source (" + failoverTries + ")";
    hudNoticeTimer = 3.5f;
    return true;
}

void App::Impl::stopTorrent() {
    torrentPickOpen = false;
    torrentPickResolved = false;
    torrentPickInPlayback = false;
    torrentPickCurrent = -1;
    torrentHasMultiFiles = false;
    torrentPickFiles.clear();
    torrentSwitchTo = -1;
    torrentSwitchName.clear();
    if (!torrentActive && !torrentLoaded) return;
    TorrentStream::instance().stop();
    torrentActive = false;
    torrentLoaded = false;
    torrentResumeSec = 0.0;
    applog::info("torrent", "stream stopped");
}

void App::Impl::openTorrentPicker(const std::vector<TorrentStream::FileEntry>& files, int defaultFileIndex) {
    torrentPickFiles = files;
    torrentPickOpen = true;
    torrentPickDefault = defaultFileIndex;
    torrentPickSel = 0;
    for (int i = 0; i < static_cast<int>(torrentPickFiles.size()); ++i) {
        if (torrentPickFiles[static_cast<size_t>(i)].index == defaultFileIndex) {
            torrentPickSel = i;
            break;
        }
    }
    // Keep the selected row visible: put it in the middle of the list when possible.
    const int maxScroll = std::max(0, static_cast<int>(torrentPickFiles.size()) - kRowsTorrentFiles);
    torrentPickScroll = std::max(0, std::min(torrentPickSel - kRowsTorrentFiles / 2, maxScroll));
    applog::info("torrent", "file picker: " + std::to_string(torrentPickFiles.size()) +
                                " video files, default index " + std::to_string(defaultFileIndex));
}

void App::Impl::confirmTorrentFile(int pickIndex) {
    if (!torrentPickOpen) return;
    if (pickIndex < 0 || pickIndex >= static_cast<int>(torrentPickFiles.size())) return;
    const TorrentStream::FileEntry picked = torrentPickFiles[static_cast<size_t>(pickIndex)];
    const bool inPlayback = torrentPickInPlayback;
    torrentPickOpen = false;
    torrentPickInPlayback = false;
    const size_t slash = picked.path.find_last_of('/');
    const std::string baseName = slash == std::string::npos ? picked.path : picked.path.substr(slash + 1);
    if (inPlayback) {
        const int cur = torrentPickCurrent;
        torrentPickCurrent = -1;
        if (picked.index == cur) {
            applog::info("torrent", "file picker: kept playing file " + std::to_string(picked.index));
            return;
        }
        if (!TorrentStream::instance().selectFile(picked.index)) {
            applog::warn("torrent", "file picker: selectFile refused for file " + std::to_string(picked.index));
            hudNotice = "Could not switch file";
            hudNoticeTimer = 2.5f;
            return;
        }
        // Stop mpv on the old file. The update loop loads the stream again once the engine
        // serves the chosen file (same local URL, new file behind it).
        upNext.stop();
        upNextStarted = false;
        skipIntro.reset();
        eofTimer = 0.0f;
        subMenuOpen = false;
        audioMenuOpen = false;
        clearStallState();
        player.stop();
        torrentLoaded = false;
        torrentResumeSec = 0.0;
        torrentPickResolved = true;
        torrentSwitchTo = picked.index;
        torrentSwitchTick = 0.0f;
        torrentSwitchName = baseName;
        hudNotice = "Switching file...";
        hudNoticeTimer = 2.5f;
        applog::info("torrent", "file picker: switching to file " + std::to_string(picked.index) + " (" +
                                    picked.path + ", " + std::to_string(picked.size) + " bytes)");
        return;
    }
    torrentPickResolved = true;
    torrentSwitchTo = -1;
    torrentSwitchName.clear();
    if (picked.index != torrentPickDefault) {
        if (TorrentStream::instance().selectFile(picked.index)) {
            torrentSwitchTo = picked.index;
            torrentSwitchTick = 0.0f;
            hudNotice = "Switching file...";
            hudNoticeTimer = 2.5f;
        } else {
            applog::warn("torrent", "file picker: selectFile refused for file " + std::to_string(picked.index));
        }
    }
    applog::info("torrent", "file picker: chose file " + std::to_string(picked.index) + " (" + picked.path +
                                ", " + std::to_string(picked.size) + " bytes)");
}

// Open the file picker while a torrent video is playing (ZR or the Files button).
void App::Impl::openTorrentPickerInPlayback() {
    if (!torrentActive || !torrentLoaded) return;
    const std::vector<TorrentStream::FileEntry> all = TorrentStream::instance().files();
    const std::vector<TorrentStream::FileEntry> playable = torrentPlayableFiles(all);
    if (playable.size() <= 1) {
        hudNotice = "This torrent has one video file";
        hudNoticeTimer = 2.5f;
        return;
    }
    const TorrentStream::Status ts = TorrentStream::instance().status();
    const int cur = ts.fileIndex;
    openTorrentPicker(playable, cur);
    torrentPickInPlayback = true;
    torrentPickCurrent = cur;
    subMenuOpen = false;
    audioMenuOpen = false;
    showHud = true;
    applog::info("torrent", "file picker opened during playback (current file " + std::to_string(cur) + ")");
}

void App::Impl::cancelTorrentPlayback() {
    applog::info("torrent", "file picker: cancelled");
    torrentPickOpen = false;
    torrentPickResolved = false;
    torrentPickInPlayback = false;
    torrentPickCurrent = -1;
    torrentSwitchTo = -1;
    playerLocked = false;
    unlockHold = 0.0f;
    subMenuOpen = false;
    audioMenuOpen = false;
    upNext.stop();
    skipIntro.reset();
    clearStallState();
    stallBudget.reset();
    player.stop();
    stopTorrent();
    screen = playerReturn;
}

void App::Impl::refreshDownloads() {
    dlEntries = vidiio::downloads::snapshot();
}

void App::Impl::beginPlayTorrent(const StreamSource& src) {
    playbackAudio = animePickAudio();
    applog::info("play", "start torrent: " + src.serverName + " | addon=" + src.sourceName +
                             " | quality=" + src.quality + " | seeders=" + std::to_string(src.seeders) +
                             " | fileIdx=" + std::to_string(src.fileIndex) +
                             (kAnimeEdition ? std::string(" | audio=") + animeAudioLabel(playbackAudio)
                                            : std::string()));
    stopTorrent();
    playerReturn = Screen::Sources;
    playingSourceUrl = src.url;
    clearStallState();
    if (!playerReady) {
        playerReady = player.init(kScreenW, kScreenH);
        if (playerReady) player.setVolume(volume);
    }
    playerError.clear();
    animeFailCause = FailCause::Failed;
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
    playerLocked = false;
    unlockHold = 0.0f;
    eofTimer = 0.0f;
    hudNotice.clear();
    hudNoticeTimer = 0.0f;
    playKey = sourceId;
    playTitle = sourceTitle;
    // Resume where the viewer stopped (same rule as direct streams). A manual file switch in
    // playback clears torrentResumeSec; the next file then starts at 0.
    double resume = progress.resumePosition(playKey);
    if (stallResumePos >= 0.0 && stallResumeKey == playKey) {
        resume = stallResumePos;
        applog::info("play", "stall failover: start torrent " + src.serverName + " at " +
                                 fmtTime(resume));
    } else {
        clearStallResume();
    }
    torrentResumeSec = resume;
    if (resume > 0.0) {
        applog::info("play", "torrent resume at " + fmtTime(resume) + " for " + playKey);
    }
    progressTick = 0.0f;
    progressSaveTick = 0.0f;
    audioWarnLogged = false;
    animeAutoAudioChecked = false;
    subtitleApplyAttempts = 0;
    subMenuOpen = false;
    audioMenuOpen = false;
    subDownload.reset();
    subtitlePending = -2;
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    startSubtitles();
    applyPlayerLanguageMode();
    std::string err;
    if (!TorrentStream::instance().start(src.url, src.fileIndex, err)) {
        playerError = "Torrent failed: " + (err.empty() ? std::string("could not start") : err);
        applog::error("play", "torrent start failed: " + err);
        screen = Screen::Player;
        return;
    }
    torrentActive = true;
    torrentLoaded = false;
    torrentPickOpen = false;
    torrentPickResolved = false;
    torrentPickSel = 0;
    torrentPickScroll = 0;
    torrentPickDefault = -1;
    torrentSwitchTo = -1;
    torrentPickInPlayback = false;
    torrentPickCurrent = -1;
    torrentHasMultiFiles = false;
    torrentSwitchName.clear();
    torrentPickFiles.clear();
    hudNotice = "Connecting to torrent peers...";
    hudNoticeTimer = 6.0f;
    applog::info("play", "torrent engine started; showing the player screen");
    screen = Screen::Player;
}

void App::Impl::beginPlayLocal(const std::string& path, const std::string& title) {
    applog::info("play", "start local file: " + path);
    stopTorrent();
    playingSourceUrl.clear();
    resetPlayFailover();
    stallBudget.reset();
    clearStallState();
    playerReturn = Screen::Downloads;
    if (!playerReady) {
        playerReady = player.init(kScreenW, kScreenH);
        if (playerReady) player.setVolume(volume);
    }
    playerError.clear();
    animeFailCause = FailCause::Failed;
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
    playerLocked = false;
    unlockHold = 0.0f;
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
    audioMenuOpen = false;
    audioMenuTracks.clear();
    audioLabel.clear();
    subtitleState.reset();
    subtitleTracks.clear();
    subtitleListSynced = false;
    embeddedSubs.clear();
    embeddedSynced = false;
    embeddedSubId = -1;
    subtitleIndex = -1;
    subtitleLabel.clear();
    subDownload.reset();
    subtitlePending = -2;
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    playbackAudio = animePrefs.audio;
    applyPlayerLanguageMode();
    if (!player.load(path, {}, 0.0)) {
        playerError = "Could not open the downloaded file.";
        applog::error("play", "local load failed: " + path);
    }
    screen = Screen::Player;
}

void App::Impl::startSubtitles() {
    subtitleTracks.clear();
    subtitleListSynced = false;
    embeddedSubs.clear();
    embeddedSynced = false;
    embeddedSubId = -1;
    subtitleIndex = -1;
    subtitleLabel.clear();
    subMenuOpen = false;
    audioMenuOpen = false;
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
    const int total = subtitleAddonCount(enabled, type);
    launch([this, st, enabled, type, id, total]() {
        int failed = 0;
        std::vector<SubtitleTrack> tracks = fetchSubtitles(http, enabled, type, id, nullptr, &failed);
        std::lock_guard<std::mutex> lk(st->m);
        st->tracks = std::move(tracks);
        st->failed = failed;
        st->total = total;
        st->done = true;
    });
}

bool App::Impl::applySubtitle(int index) {
    if (index < 0 || index >= static_cast<int>(subtitleTracks.size())) {
        // Off: drop any download in flight and turn subtitles off.
        subDownload.reset();
        subtitlePending = -2;
        subtitleIndex = -1;
        embeddedSubId = -1;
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
        std::string(kDataDir) + "/subtitle_" + (subSlotFlip ? "b" : "a") + subtitleFileExt(track.url);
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
    if (!player.addSubtitle(path, label, subtitleLanguageName(t.lang))) {
        subtitleLabel = "Unavailable";
        return false;
    }
    // The external file is selected now: no embedded track is active any more.
    embeddedSubId = -1;
    subtitleIndex = index;
    subtitleLabel = label;
    return true;
}

// Read the subtitle tracks stored inside the loaded stream from mpv. Runs once per stream,
// after mpv has read the file. When the stream auto-selected an embedded track (from
// slang=eng,en), that track becomes the active subtitle until the viewer picks another.
void App::Impl::syncEmbeddedSubtitles() {
    if (embeddedSynced) return;
    if (!player.isFileLoaded()) return;  // wait until mpv has read the stream
    embeddedSynced = true;
    embeddedSubs.clear();
    // Vidiio Anime Dubbed stream (Dubbed choice or Best dubbed): English audio by default,
    // so no subtitle on load. If mpv still picked an embedded track, turn it off until the
    // viewer chooses one in the menu.
    const bool noAutoSubs = kAnimeEdition && playbackAudio == AnimeAudio::Dubbed;
    bool mpvPicked = false;
    for (const Player::SubtitleTrackInfo& t : player.subtitleTracks()) {
        if (t.external) continue;
        EmbeddedSubtitle e;
        e.id = t.id;
        e.lang = t.lang;
        e.title = t.title;
        e.codec = t.codec;
        embeddedSubs.push_back(e);
        if (t.selected && subtitleIndex < 0 && subtitlePending == -2) {
            if (noAutoSubs) mpvPicked = true;
            else embeddedSubId = e.id;
        }
    }
    if (mpvPicked) player.disableSubtitles();
    if (embeddedSubId >= 0) {
        for (const EmbeddedSubtitle& e : embeddedSubs) {
            if (e.id == embeddedSubId) {
                subtitleLabel = embeddedSubtitleLabel(e);
                break;
            }
        }
    }
    if (!embeddedSubs.empty()) {
        applog::info("subtitles", "embedded tracks in the stream: " +
                                      std::to_string(embeddedSubs.size()) +
                                      (embeddedSubId >= 0 ? " | playing: " + subtitleLabel
                                                          : std::string()));
    }
    if (subMenuOpen) {
        const int total = subtitleRowCount();
        if (subMenuSel >= total) subMenuSel = total - 1;
        if (subMenuSel < 0) subMenuSel = 0;
    }
}

// Best embedded track when the addons have none to offer: plain English first, then any
// English track, then any non-forced track, then the first track. -1 when there is none.
int App::Impl::bestEmbeddedSubtitle() const {
    int firstNonForced = -1;
    int firstEnglish = -1;
    int firstPlainEnglish = -1;
    for (size_t i = 0; i < embeddedSubs.size(); ++i) {
        const EmbeddedSubtitle& s = embeddedSubs[i];
        const std::string title = strutil::toLower(s.title);
        const bool forced = title.find("forced") != std::string::npos;
        const bool sdh = title.find("sdh") != std::string::npos;
        if (!forced && firstNonForced < 0) firstNonForced = static_cast<int>(i);
        if (subtitleLanguageName(s.lang) == "English") {
            if (firstEnglish < 0) firstEnglish = static_cast<int>(i);
            if (!forced && !sdh && firstPlainEnglish < 0) firstPlainEnglish = static_cast<int>(i);
        }
    }
    if (firstPlainEnglish >= 0) return firstPlainEnglish;
    if (firstEnglish >= 0) return firstEnglish;
    if (firstNonForced >= 0) return firstNonForced;
    return embeddedSubs.empty() ? -1 : 0;
}

void App::Impl::autoSelectEmbeddedSubtitle() {
    if (embeddedSubId >= 0) return;  // mpv already shows an embedded track
    const int best = bestEmbeddedSubtitle();
    if (best < 0) return;
    const EmbeddedSubtitle sub = embeddedSubs[static_cast<size_t>(best)];
    if (player.selectSubtitle(sub.id)) {
        embeddedSubId = sub.id;
        subtitleLabel = embeddedSubtitleLabel(sub);
        applog::info("subtitles", "embedded subtitle selected automatically: " + subtitleLabel);
    }
}

int App::Impl::subtitleRowCount() const {
    return 1 + static_cast<int>(embeddedSubs.size()) + static_cast<int>(subtitleTracks.size());
}

int App::Impl::activeSubtitleRow() const {
    if (embeddedSubId >= 0) {
        for (size_t i = 0; i < embeddedSubs.size(); ++i) {
            if (embeddedSubs[i].id == embeddedSubId) return 1 + static_cast<int>(i);
        }
    }
    if (subtitleIndex >= 0) {
        return 1 + static_cast<int>(embeddedSubs.size()) + subtitleIndex;
    }
    return 0;
}

std::string App::Impl::subtitleRowLabel(int row) const {
    if (row <= 0) return "Off";
    const int embCount = static_cast<int>(embeddedSubs.size());
    if (row <= embCount) return embeddedSubtitleLabel(embeddedSubs[static_cast<size_t>(row - 1)]);
    const int idx = row - 1 - embCount;
    if (idx >= 0 && idx < static_cast<int>(subtitleTracks.size())) {
        return formatSubtitleLabel(subtitleTracks[static_cast<size_t>(idx)]);
    }
    return "Subtitle";
}

void App::Impl::markSubtitleChosen() {
    if (!subtitleState) return;
    std::lock_guard<std::mutex> lk(subtitleState->m);
    subtitleState->applied = true;  // a manual choice wins over the automatic first track
}

void App::Impl::chooseSubtitleRow(int row) {
    subMenuOpen = false;
    markSubtitleChosen();
    const int embCount = static_cast<int>(embeddedSubs.size());
    if (row <= 0) {
        subDownload.reset();
        subtitlePending = -2;
        subtitleIndex = -1;
        embeddedSubId = -1;
        applySubtitle(-1);
        return;
    }
    if (row <= embCount) {
        // A track inside the stream: switch mpv to it directly.
        const EmbeddedSubtitle sub = embeddedSubs[static_cast<size_t>(row - 1)];
        subDownload.reset();
        subtitlePending = -2;
        subtitleIndex = -1;
        if (player.selectSubtitle(sub.id)) {
            embeddedSubId = sub.id;
            subtitleLabel = embeddedSubtitleLabel(sub);
        } else {
            subtitleLabel = "Unavailable";
        }
        return;
    }
    applySubtitle(row - 1 - embCount);
}

// Open the subtitle picker and, when there is nothing to list, say why. Embedded tracks
// of the stream and addon tracks are listed together; "No subtitles found" is shown only
// when every addon answered and none had a track.
void App::Impl::openSubtitleMenu() {
    syncEmbeddedSubtitles();
    audioMenuOpen = false;
    subMenuOpen = true;
    subMenuSel = activeSubtitleRow();
    subMenuScroll = std::max(0, subMenuSel - 7);
    showHud = true;
    if (subtitleRowCount() > 1) return;  // the picker lists the tracks
    if (!subtitleState) return;          // local file: no addon search at all
    bool done = false;
    int failed = 0;
    int total = 0;
    {
        std::lock_guard<std::mutex> lk(subtitleState->m);
        done = subtitleState->done;
        failed = subtitleState->failed;
        total = subtitleState->total;
    }
    if (!done) {
        hudNotice = "Looking for subtitles...";
        hudNoticeTimer = 2.5f;
    } else if (total == 0) {
        hudNotice = "No subtitle add-ons are enabled.";
        hudNoticeTimer = 3.0f;
    } else if (failed >= total) {
        hudNotice = "Could not load subtitles. Check the connection.";
        hudNoticeTimer = 3.5f;
    } else if (failed > 0) {
        hudNotice = "No subtitles found. Some subtitle add-ons did not answer.";
        hudNoticeTimer = 3.5f;
    } else {
        hudNotice = "No subtitles found for this stream";
        hudNoticeTimer = 3.0f;
    }
}

int App::Impl::audioMenuRowCount() const {
    return 1 + static_cast<int>(audioMenuTracks.size());
}

int App::Impl::audioMenuActiveRow() const {
    for (size_t i = 0; i < audioMenuTracks.size(); ++i) {
        if (audioMenuTracks[i].selected) return 1 + static_cast<int>(i);
    }
    return 0;
}

std::string App::Impl::audioMenuRowLabel(int row) const {
    if (row <= 0) return "Auto";
    const int idx = row - 1;
    if (idx >= 0 && idx < static_cast<int>(audioMenuTracks.size())) {
        return audioTrackLabel(audioMenuTracks[static_cast<size_t>(idx)], idx);
    }
    return "Audio";
}

// Pick an audio track from the player menu: row 0 is Auto (the app's audio mode chooses
// with alang); row 1..N selects that mpv track. The change applies to the current stream
// only; the next stream starts from Auto again (Player::load resets aid).
void App::Impl::chooseAudioRow(int row) {
    audioMenuOpen = false;
    if (row <= 0) {
        const bool ok = player.selectAudio(-1);
        audioLabel = ok ? std::string("Auto") : std::string("Unavailable");
        applog::info("play", std::string("audio pick: ") + (ok ? "Auto" : "Auto failed"));
        return;
    }
    const int idx = row - 1;
    if (idx < 0 || idx >= static_cast<int>(audioMenuTracks.size())) return;
    const Player::AudioTrackInfo t = audioMenuTracks[static_cast<size_t>(idx)];
    audioLabel = audioTrackLabel(t, idx);
    const bool ok = player.selectAudio(t.id);
    if (!ok) audioLabel = "Unavailable";
    applog::info("play", "audio pick: " + audioLabel + " (mpv track " + std::to_string(t.id) +
                           ", lang=" + (t.lang.empty() ? std::string("und") : t.lang) + ")" +
                           (ok ? std::string() : std::string(" failed")));
}

// Open the audio picker on the audio tracks of the loaded stream. The track that is
// playing is marked in the list.
void App::Impl::openAudioMenu() {
    audioMenuTracks = player.audioTracks();
    if (audioMenuTracks.empty()) {
        hudNotice = player.isFileLoaded() ? "No audio tracks found" : "Audio tracks are not ready yet";
        hudNoticeTimer = 2.5f;
        return;
    }
    subMenuOpen = false;
    audioMenuOpen = true;
    audioMenuSel = audioMenuActiveRow();
    audioMenuScroll = std::max(0, audioMenuSel - 7);
    showHud = true;
    std::string tracks;
    for (size_t i = 0; i < audioMenuTracks.size(); ++i) {
        if (!tracks.empty()) tracks += " | ";
        tracks += audioTrackLabel(audioMenuTracks[i], static_cast<int>(i));
        if (audioMenuTracks[i].selected) tracks += " (playing)";
    }
    applog::info("play", "audio menu: " + std::to_string(audioMenuTracks.size()) + " tracks: " + tracks);
}

void App::Impl::syncSourceEpisodes() {
    if (sourceType != "series" || !sourceEpisodes.empty() || !detailState || detailItem.id.empty()) return;
    const std::string seriesId = sourceId.substr(0, sourceId.find(':'));
    if (seriesId.empty() || detailItem.id != seriesId) return;
    std::lock_guard<std::mutex> lk(detailState->m);
    if (!detailState->loading && !detailState->episodes.empty()) {
        sourceEpisodes = detailState->episodes;
        sourceSeasonNames = detailState->seasonNames;
    }
}

void App::Impl::recordPlaybackProgress(double pos, double dur) {
    if (playKey.empty() || pos <= 0.0 || dur <= 0.0) return;
    progress.update(playKey, playTitle, pos, dur, nowEpoch());
    progressDirty = true;
    // Vidiio Anime: an episode past the finish line (92%) counts as finished for its arc.
    if (kAnimeEdition && pos / dur > ProgressStore::kCompleteFraction) markOnePaceFinished(playKey);
}

void App::Impl::saveProgressNow(bool fromPlayer) {
    if (fromPlayer && !playKey.empty() && playerReady) {
        recordPlaybackProgress(player.position(), player.duration());
    }
    if (progressDirty) {
        if (progress.save(kProgressPath)) progressDirty = false;
    }
}

std::vector<ArcProgress> App::Impl::onePaceArcs(
    const std::string& seriesId, const std::vector<Episode>& episodes,
    const std::vector<std::pair<int, std::string>>& seasonNames) const {
    if (!kAnimeEdition) return std::vector<ArcProgress>();
    return arcProgressFor(seriesId, episodes, seasonNames, finishedEpisodes);
}

void App::Impl::markOnePaceFinished(const std::string& key) {
    if (!kAnimeEdition || !isOnePaceEpisodeKey(key)) return;
    if (!finishedEpisodes.mark(key)) return;
    guideStatesDirty = true;  // the Watch Guide marks refresh on the next draw
    if (finishedEpisodes.save(kArcProgressPath)) {
        applog::info("onepace", "arc progress: finished " + key + " (" +
                                    std::to_string(finishedEpisodes.size()) + " finished episodes)");
    } else {
        applog::warn("onepace", std::string("arc progress: could not save ") + kArcProgressPath);
    }
    // Log when this episode completes its whole arc (uses the loaded One Pace list).
    std::string seriesId;
    int s = 0, ep = 0;
    if (!parseEpisodeKey(key, seriesId, s, ep)) return;
    if (detailState && detailItem.id == seriesId) {
        std::lock_guard<std::mutex> lk(detailState->m);
        const std::vector<ArcProgress> arcs =
            onePaceArcs(seriesId, detailState->episodes, detailState->seasonNames);
        for (const ArcProgress& a : arcs) {
            if (a.season == s && a.finished) {
                applog::info("onepace", "arc finished: " + a.name + " (" + seriesId + " season " +
                                            std::to_string(a.season) + ", " + std::to_string(a.episodeCount) +
                                            " episodes)");
                break;
            }
        }
    }
}

// Vidiio Anime: X (or the episode button) on the One Pace Details page marks the selected
// episode watched when it is not marked, or unwatched when it is (fixing a wrong mark).
// A saved resume point for the episode goes away, so it replays from the start.
void App::Impl::toggleOnePaceEpisode() {
    if (!kAnimeEdition || !detailOnePace || detailItem.id.empty()) return;
    std::vector<Episode> episodes;
    std::vector<SeasonGroup> groups = detailSeasonGroups(nullptr, nullptr, &episodes);
    if (groups.empty() || episodes.empty()) return;
    const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
    const SeasonGroup& g = groups[static_cast<size_t>(gi)];
    if (g.episodeIndexes.empty()) return;
    const int ei = std::max(0, std::min(static_cast<int>(g.episodeIndexes.size()) - 1, detailSel));
    const int idx = g.episodeIndexes[static_cast<size_t>(ei)];
    if (idx < 0 || idx >= static_cast<int>(episodes.size())) return;
    const Episode& ep = episodes[static_cast<size_t>(idx)];
    const std::string key = ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode);
    const bool watched = !finishedEpisodes.contains(key);
    if (watched) {
        finishedEpisodes.mark(key);
    } else {
        finishedEpisodes.unmark(key);
    }
    // A finished episode is not in Continue Watching; an unwatched one starts clean.
    if (progress.get(key) != nullptr) {
        progress.remove(key);
        progressDirty = true;
    }
    if (progressDirty && progress.save(kProgressPath)) progressDirty = false;
    guideStatesDirty = true;
    char code[24];
    std::snprintf(code, sizeof(code), "E%02d", ep.episode);
    if (finishedEpisodes.save(kArcProgressPath)) {
        applog::info("onepace", "arc progress: " + key + (watched ? " marked watched (" : " marked unwatched (") +
                                    std::to_string(finishedEpisodes.size()) + " finished episodes)");
        hudNotice = std::string("Episode ") + code + (watched ? " marked watched" : " marked unwatched");
    } else {
        applog::warn("onepace", std::string("arc progress: could not save ") + kArcProgressPath);
        hudNotice = "Could not save arc progress";
    }
    hudNoticeTimer = 2.5f;
}

// Vidiio Anime: Y (or the arc button) marks the selected One Pace arc watched when it is
// not finished (every episode marked), or unwatched when it is finished (every finished
// mark and saved resume point of the arc removed, so the arc replays from a clean state).
void App::Impl::toggleOnePaceArc() {
    if (!kAnimeEdition || !detailOnePace || detailItem.id.empty()) return;
    std::vector<Episode> episodes;
    std::vector<SeasonGroup> groups = detailSeasonGroups(nullptr, nullptr, &episodes);
    if (groups.empty() || episodes.empty()) return;
    const int gi = std::max(0, std::min(static_cast<int>(groups.size()) - 1, detailSeason));
    const SeasonGroup& g = groups[static_cast<size_t>(gi)];
    if (g.episodeIndexes.empty()) return;
    int total = 0, done = 0;
    for (int idx : g.episodeIndexes) {
        if (idx < 0 || idx >= static_cast<int>(episodes.size())) continue;
        ++total;
        const Episode& ep = episodes[static_cast<size_t>(idx)];
        if (finishedEpisodes.contains(ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode))) ++done;
    }
    if (total <= 0) return;
    const bool watched = done < total;  // finished arc: unwatch all; else: mark every episode watched
    int changed = 0;
    for (int idx : g.episodeIndexes) {
        if (idx < 0 || idx >= static_cast<int>(episodes.size())) continue;
        const Episode& ep = episodes[static_cast<size_t>(idx)];
        const std::string key = ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode);
        if (watched) {
            if (finishedEpisodes.mark(key)) ++changed;
        } else {
            if (finishedEpisodes.unmark(key)) ++changed;
        }
        if (progress.get(key) != nullptr) {
            progress.remove(key);
            progressDirty = true;
        }
    }
    if (progressDirty && progress.save(kProgressPath)) progressDirty = false;
    guideStatesDirty = true;
    if (finishedEpisodes.save(kArcProgressPath)) {
        applog::info("onepace", "arc progress: arc " + g.name + (watched ? " marked watched (" : " marked unwatched (") +
                                    std::to_string(changed) + " of " + std::to_string(total) +
                                    " episodes changed)");
        hudNotice = g.name + (watched ? " marked watched" : " marked unwatched");
    } else {
        applog::warn("onepace", std::string("arc progress: could not save ") + kArcProgressPath);
        hudNotice = "Could not save arc progress";
    }
    hudNoticeTimer = 2.5f;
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

// Vidiio Anime: true when the current stream is the last episode of a One Pace arc and a
// later arc exists. Fills the next arc's name and its first episode.
bool App::Impl::computeNextArc(std::string& arc, int& season, int& episode, std::string& name) const {
    if (!kAnimeEdition || sourceType != "series" || sourceEpisodes.empty()) return false;
    const std::string seriesId = sourceId.substr(0, sourceId.find(':'));
    if (!isOnePaceId(seriesId)) return false;
    if (!isArcEnd(sourceEpisodes, sourceSeason, sourceEpisode)) return false;
    const Episode* first = nextArcFirstEpisode(sourceEpisodes, sourceSeason);
    if (!first) return false;
    arc = arcName(sourceSeasonNames, first->season);
    season = first->season;
    episode = first->episode;
    name = first->name;
    return true;
}

void App::Impl::goToNextEpisode() {
    int ns = 0, ne = 0;
    std::string name, arc;
    const bool nextArc = computeNextArc(arc, ns, ne, name);
    if (!nextArc && !computeNextEpisode(ns, ne, name)) return;
    const std::string seriesId = sourceId.substr(0, sourceId.find(':'));
    if (seriesId.empty()) return;
    const std::string nextId = ProgressStore::episodeKey(seriesId, ns, ne);
    if (nextArc) {
        applog::info("play", "next arc: " + arc + " (" + upnext::seasonEpisodeCode(ns, ne) +
                                 (name.empty() ? std::string() : " \"" + name + "\"") + ")");
    } else {
        applog::info("play", "next episode: " + upnext::seasonEpisodeCode(ns, ne) +
                                 (name.empty() ? std::string() : " \"" + name + "\""));
    }
    saveProgressNow(true);
    clearStallState();
    stopTorrent();
    player.stop();
    upNext.stop();
    upNextStarted = false;
    skipIntro.reset();
    autoPlayNextSource = !kAnimeEdition;
    playerReturn = Screen::Sources;
    std::string streamId;
    if (isOnePaceId(seriesId) && detailState && detailItem.id == seriesId) {
        std::lock_guard<std::mutex> lk(detailState->m);
        streamId = onePaceVideoIdFromEpisodes(detailState->episodes, ns, ne);
    }
    startSources("series", nextId, sourceTitle, ns, ne, name, streamId);
    // Vidiio Anime: the next episode goes through the paged auto-play flow, which waits
    // for a checked working link and checks more pages when the checked pages have none.
    if (kAnimeEdition) animeAutoPending = true;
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
    frameDt = std::max(0.0f, std::min(0.1f, dt));
    reapTasks();
    syncSourceEpisodes();
    applyAnimeMatchResult();
    applyNamiOpenResult();
    pollAddonsUpdate();

    // Touch: run the pending tap on the targets drawn last frame, then any drag steps.
    if (tapPending) {
        tapPending = false;
        handleTap(tapX, tapY);
    }
    if (pendingSwipeX != 0 || pendingSwipeY != 0) {
        const int sx = -pendingSwipeX;
        const int sy = -pendingSwipeY;
        pendingSwipeX = 0;
        pendingSwipeY = 0;
        applySwipe(sx, sy);
    }
    if (favoritesDirty) saveFavoritesNow();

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
    bool plus = pressed(SDL_CONTROLLER_BUTTON_START);
    bool minus = pressed(SDL_CONTROLLER_BUTTON_BACK);  // physical Minus button
    // ZL/ZR are trigger axes on Switch: read both trigger axes and make one edge per press.
    const bool zlDown = pad && SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000;
    const bool zrDown = pad && SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
    bool zl = zlDown && !prevTriggerLeftDown;
    bool zr = zrDown && !prevTriggerDown;
    prevTriggerDown = zrDown;
    prevTriggerLeftDown = zlDown;
    // LB / RB are read in every screen: menus use them for sections and pages, the player
    // for Skip Intro / Next. The player lock below clears them while locked.
    bool lb = pressed(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    bool rb = pressed(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);

    if (inputLockTimer > 0.0f) {
        // The on-screen keyboard was just closed: ignore buttons until they are released.
        inputLockTimer -= dt;
        a = b = x = y = false;
    }
    if (a || b || x || y || plus || minus || lb || rb) {
        std::string buttons;
        if (a) buttons += "A";
        if (b) buttons += "B";
        if (x) buttons += "X";
        if (y) buttons += "Y";
        if (plus) buttons += "Plus";
        if (minus) buttons += "Minus";
        if (lb) buttons += "LB";
        if (rb) buttons += "RB";
        applog::info("input", std::string("screen=") + screenName(screen) + " button=" + buttons);
    }

    // Plus quits the app, except while the player is locked: there only the unlock gesture works.
    if (plus && !(screen == Screen::Player && playerLocked)) {
        SDL_Event q;
        std::memset(&q, 0, sizeof(q));
        q.type = SDL_QUIT;
        SDL_PushEvent(&q);
        return;
    }

    if (hudNoticeTimer > 0.0f) hudNoticeTimer -= dt;

    // Refresh the downloads list while its screens are open.
    if (screen == Screen::Downloads || screen == Screen::Library) {
        dlRefreshTimer -= dt;
        if (dlRefreshTimer <= 0.0f) {
            dlRefreshTimer = 0.4f;
            refreshDownloads();
        }
    }

    // LB / RB switch the top-level section in every menu screen.
    if ((lb || rb) && isSection(screen) && !oskOpen) {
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

    // Left/Right also repeats while held in menus, so long rails and grids are quick to
    // cross. In the player it stays one 10 s seek per press.
    int dirX = axisX();
    int stepX = 0;
    bool freshX = false;
    const bool repeatX = screen != Screen::Player;
    if (dirX != 0) {
        if (dirX != lastDirX) {
            stepX = dirX;
            freshX = true;
            holdX = kRepeatDelay;
        } else if (repeatX) {
            holdX -= dt;
            if (holdX <= 0.0f) {
                stepX = dirX;
                holdX = kRepeatRate;
            }
        }
    }
    lastDirX = dirX;
    if (freshX || freshY) {
        applog::info("input", std::string("screen=") + screenName(screen) + " direction x=" +
                                  std::to_string(freshX ? stepX : 0) + " y=" +
                                  std::to_string(freshY ? stepY : 0));
    }

    if (oskOpen) {
        // In-app on-screen keyboard: controller or touch. Live search runs after a short
        // pause in typing, so results are ready when the keyboard closes.
        if (oskLiveTimer >= 0.0f) {
            oskLiveTimer -= dt;
            if (oskLiveTimer < 0.0f) {
                oskLiveTimer = -1.0f;
                const std::string q = strutil::trim(oskText);
                if (q.empty()) {
                    if (!searchQuery.empty() || searchState) clearSearch();
                } else if (q != searchQuery || !searchState) {
                    applySearch(q);
                }
            }
        }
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
            closeOsk();
        } else if (x) {
            oskActivate(kOskLetterRows, 1);  // Backspace
        } else if (y) {
            oskActivate(kOskLetterRows, 0);  // Space
        } else if (a) {
            oskActivate(oskRow, oskCol);
        }
        return;
    }

    // Player screen lock: ignore every button, trigger, stick and tap except holding A or
    // touching the screen. The unlock frame also clears the inputs, so the held unlock press
    // does not reach the player (no pause, stop, seek or quit).
    if (screen == Screen::Player && playerLocked) {
        lockMsgTimer = std::max(0.0f, lockMsgTimer - dt);
        const bool padAHeld = pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B) == SDL_PRESSED;
        if (padAHeld || touchActive) {
            unlockHold += dt;
            if (unlockHold >= 1.5f) {
                playerLocked = false;
                unlockHold = 0.0f;
                lockMsgTimer = 0.0f;
                pendingSwipeX = 0;
                pendingSwipeY = 0;
                tapPending = false;
                showHud = true;
                hudNotice = "Screen unlocked";
                hudNoticeTimer = 2.0f;
                applog::info("play", "screen unlocked");
            }
        } else {
            unlockHold = 0.0f;
        }
        a = b = x = y = plus = minus = lb = rb = zl = zr = false;
        stepX = 0;
        stepY = 0;
    }

    switch (screen) {
        case Screen::Boot: {
            if (manifestsState && manifestsState->done.load()) {
                {
                    // The anime catalogue add-on is built in: the app calls the public AniList API
                    // directly. It sits with the other add-ons so it can be turned on or off.
                    AddonEntry builtin;
                    builtin.manifest = anilistAddonManifest();
                    builtin.enabled = true;
                    addons.push_back(builtin);
                    // Nami Catalogs: the anime catalogue add-on (catalogues plus meta links),
                    // bundled in memory so its server cold start never hides it from Add-ons.
                    AddonEntry nami;
                    nami.manifest = namiAddonManifest();
                    nami.enabled = true;
                    addons.push_back(nami);
                    std::lock_guard<std::mutex> lk(manifestsState->m);
                    for (const AddonManifest& m : manifestsState->manifests) {
                        AddonEntry e;
                        e.manifest = m;
                        e.enabled = true;
                        addons.push_back(e);
                    }
                    applog::info("app", "addons ready: " + std::to_string(addons.size()) +
                                            " (AniList Anime and Nami Catalogs add-ons are built in)");
                }
                manifestsState.reset();
#ifdef VIDIIO_ANIME_EDITION
                // Vidiio Anime opens on Home (featured banner and shelves). The shelves read
                // the One Pace catalogue and the AniList Trending (tab 1) and Popular (tab 2) tabs.
                screen = Screen::Home;
                ensureSection(Screen::Anime);
                if (!animeReady(kAnimeTrendingTab)) startAnime(kAnimeTrendingTab);
                if (!animeReady(2)) startAnime(2);
#else
                screen = Screen::Home;
                // Start loading the first tab of each section in the background.
                ensureSection(Screen::Movies);
                ensureSection(Screen::TvShows);
                ensureSection(Screen::Anime);
                // Home's "Trending Anime" shelf reads the AniList Trending tab (tab 1), not the
                // leading One Pace tab, so load that one at boot too.
                if (!animeReady(kAnimeTrendingTab)) startAnime(kAnimeTrendingTab);
#endif
            }
            break;
        }

        case Screen::Home: {
            // Android-style shelves: 0 hero, 1 Continue Watching, 2 Popular Movies,
            // 3 Popular TV Shows, 4 Trending Anime, 5 My List.
            std::vector<int> avail;
            for (int k = 0; k < 6; ++k) {
                if (homeShelfAvailable(k)) avail.push_back(k);
            }
            if (!avail.empty()) {
                // Keep the focus on the Featured hero while the first catalogs load.
                auto cur = std::find(avail.begin(), avail.end(), homeRowKind);
                if (cur == avail.end() && homeRowKind != 0) {
                    homeRowKind = avail.front();
                    cur = avail.begin();
                }
                if (stepY != 0) {
                    const int idx = cur == avail.end()
                                        ? (stepY > 0 ? -1 : static_cast<int>(avail.size()))
                                        : static_cast<int>(cur - avail.begin());
                    const int ni = std::max(0, std::min(static_cast<int>(avail.size()) - 1, idx + stepY));
                    homeRowKind = avail[static_cast<size_t>(ni)];
                }
                const std::vector<MediaItem> items = homeShelfItems(homeRowKind);
                const int count = static_cast<int>(items.size());
                if (count > 0) {
                    if (stepX != 0) homeSel[homeRowKind] += stepX;
                    homeSel[homeRowKind] = std::max(0, std::min(count - 1, homeSel[homeRowKind]));
                    const int vis = homeRowKind == 1 ? 5 : 8;
                    if (homeSel[homeRowKind] < homeScroll[homeRowKind]) homeScroll[homeRowKind] = homeSel[homeRowKind];
                    if (homeSel[homeRowKind] >= homeScroll[homeRowKind] + vis) {
                        homeScroll[homeRowKind] = homeSel[homeRowKind] - vis + 1;
                    }
                    homeScroll[homeRowKind] = std::max(0, std::min(homeScroll[homeRowKind], std::max(0, count - vis)));
                } else {
                    homeSel[homeRowKind] = 0;
                    homeScroll[homeRowKind] = 0;
                }
                const int sel = count > 0 ? std::max(0, std::min(count - 1, homeSel[homeRowKind])) : -1;
                if (a && sel >= 0) {
                    if (homeRowKind == 1) {
                        std::vector<ProgressEntry> recent = continueEntries();
                        if (sel < static_cast<int>(recent.size())) openProgressEntry(recent[static_cast<size_t>(sel)]);
                    } else {
                        openItem(items[static_cast<size_t>(sel)]);
                    }
                }
                if (y && homeRowKind == 1 && sel >= 0) {
                    std::vector<ProgressEntry> recent = continueEntries();
                    if (sel < static_cast<int>(recent.size())) {
                        removeProgressEntry(recent[static_cast<size_t>(sel)].key);
                        hudNotice = "Removed from Continue Watching";
                        hudNoticeTimer = 2.5f;
                    }
                }
                if (minus && sel >= 0 && homeRowKind != 1) {
                    toggleFavorite(items[static_cast<size_t>(sel)]);
                    hudNotice = favorites.has(items[static_cast<size_t>(sel)].id) ? "Added to My List"
                                                                                  : "Removed from My List";
                    hudNoticeTimer = 2.0f;
                }
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Movies:
        case Screen::TvShows: {
            const int kind = screen == Screen::Movies ? 0 : 1;
            const int tabCount = kind == 0 ? kMovieTabCount : kSeriesTabCount;
            if (stepX != 0 && browseChipFocus[kind]) {
                browseTab[kind] = (browseTab[kind] + (stepX > 0 ? 1 : tabCount - 1)) % tabCount;
                browseSel[kind] = 0;
                browseScroll[kind] = 0;
                browseChipFocus[kind] = false;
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
                int& sel = browseSel[kind];
                sel = std::max(0, std::min(count - 1, sel));
                if (browseChipFocus[kind]) {
                    if (stepY > 0) browseChipFocus[kind] = false;
                } else {
                    if (stepY != 0) {
                        const int nsel = sel + stepY * kGridCols;
                        if (nsel < 0) browseChipFocus[kind] = true;
                        else sel = std::max(0, std::min(count - 1, nsel));
                    }
                    if (stepX != 0) sel = std::max(0, std::min(count - 1, sel + stepX));
                }
            } else {
                browseSel[kind] = 0;
                browseScroll[kind] = 0;
                browseChipFocus[kind] = false;
            }
            if (st && count > 0 && !loading && error.empty()) {
                MediaItem item;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    const int sel = std::max(0, std::min(count - 1, browseSel[kind]));
                    if (sel < static_cast<int>(st->items.size())) item = st->items[static_cast<size_t>(sel)];
                }
                if (a && !item.id.empty()) openItem(item);
                if (minus && !item.id.empty()) {
                    toggleFavorite(item);
                    hudNotice = favorites.has(item.id) ? "Added to My List" : "Removed from My List";
                    hudNoticeTimer = 2.0f;
                }
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Anime: {
            if (kAnimeEdition && y) {
                openGuide();
                break;
            }
            if (stepX != 0 && animeChipFocus) {
                animeTab = (animeTab + (stepX > 0 ? 1 : kAnimeTabCount - 1)) % kAnimeTabCount;
                animeSel = 0;
                animeScroll = 0;
                animeChipFocus = false;
                ensureSection(Screen::Anime);
            }
            const int tabIdx = std::max(0, std::min(kAnimeTabCount - 1, animeTab));
            const bool onePace = kAnimeTabs[tabIdx].onePace;
            const bool namiTab = kAnimeTabs[tabIdx].namiIndex >= 0;
            if (!onePace && !(namiTab ? namiAddonEnabled() : anilistAddonEnabled())) {
                if (x) openSearchKeyboard();
                break;
            }
            int count = 0;
            bool loading = true;
            std::string error;
            std::string sourceError;
            if (onePace) {
                std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
                if (pc) {
                    std::lock_guard<std::mutex> lk(pc->m);
                    loading = pc->loading;
                    sourceError = pc->error;
                    count = static_cast<int>(pc->items.size());
                }
                if (pc && !loading && !sourceError.empty() && a) {
                    onePaceCatalog.reset();
                    startOnePaceCatalog();
                    count = 0;
                }
            } else {
                std::shared_ptr<AnimeState> st = animeStates[animeTab];
                if (st) {
                    std::lock_guard<std::mutex> lk(st->m);
                    loading = st->loading;
                    sourceError = st->error;
                    count = static_cast<int>(st->items.size());
                }
                if (st && !loading && !sourceError.empty() && a) {
                    animeStates[animeTab].reset();
                    startAnime(animeTab);
                    count = 0;
                }
            }
            error = sourceError;
            if (count > 0) {
                animeSel = std::max(0, std::min(count - 1, animeSel));
                if (animeChipFocus) {
                    if (stepY > 0) animeChipFocus = false;
                } else {
                    if (stepY != 0) {
                        const int nsel = animeSel + stepY * kGridCols;
                        if (nsel < 0) animeChipFocus = true;
                        else animeSel = std::max(0, std::min(count - 1, nsel));
                    }
                    if (stepX != 0) animeSel = std::max(0, std::min(count - 1, animeSel + stepX));
                }
            } else {
                animeSel = 0;
                animeScroll = 0;
                animeChipFocus = false;
            }
            if (a && count > 0 && !loading && error.empty()) {
                if (onePace) {
                    OnePaceTitle picked;
                    bool ok = false;
                    std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
                    if (pc) {
                        std::lock_guard<std::mutex> lk(pc->m);
                        if (animeSel >= 0 && animeSel < static_cast<int>(pc->items.size())) {
                            picked = pc->items[static_cast<size_t>(animeSel)];
                            ok = true;
                        }
                    }
                    if (ok && !picked.item.id.empty()) openOnePace(picked);
                } else {
                    AnimeItem picked;
                    bool ok = false;
                    std::shared_ptr<AnimeState> st = animeStates[animeTab];
                    if (st) {
                        std::lock_guard<std::mutex> lk(st->m);
                        if (animeSel >= 0 && animeSel < static_cast<int>(st->items.size())) {
                            picked = st->items[static_cast<size_t>(animeSel)];
                            ok = true;
                        }
                    }
                    if (ok && (picked.id > 0 || !picked.namiId.empty())) openAnime(picked);
                }
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Guide: {
            // Vidiio Anime: the One Piece watch guide list.
            const int count = watchGuideArcCount();
            if (kAnimeEdition && count > 0) {
                guideSel = std::max(0, std::min(count - 1, guideSel + stepY));
                if (stepX != 0) {
                    // Left/Right jump to the first arc of the previous / next saga.
                    int i = guideSel;
                    if (stepX < 0) {
                        while (i > 0 && !watchGuideIsSagaStart(static_cast<size_t>(i))) --i;
                        if (i == guideSel && i > 0) {
                            --i;
                            while (i > 0 && !watchGuideIsSagaStart(static_cast<size_t>(i))) --i;
                        }
                    } else {
                        int j = i + 1;
                        while (j < count && !watchGuideIsSagaStart(static_cast<size_t>(j))) ++j;
                        if (j < count) i = j;
                    }
                    guideSel = std::max(0, std::min(count - 1, i));
                }
                if (a) guideOpenArc(guideSel);
            }
            if (b || y) screen = Screen::Anime;
            break;
        }

        case Screen::Library: {
            // Hub for My List, Downloads, Add-ons and Settings (same rows as the Android Library tab).
            const int count = 4;
            moveSel(librarySel, libraryScroll, count, stepY, kRowsLibrary);
            if (b) screen = Screen::Home;
            if (a) {
                if (librarySel == 0) {
                    favSel = 0;
                    favScroll = 0;
                    favFilter = 0;
                    favChipFocus = false;
                    screen = Screen::Favorites;
                } else if (librarySel == 1) {
                    dlSel = 0;
                    dlScroll = 0;
                    refreshDownloads();
                    dlRefreshTimer = 0.4f;
                    screen = Screen::Downloads;
                } else if (librarySel == 2) {
                    addonsSel = 0;
                    addonsScroll = 0;
                    screen = Screen::Addons;
                } else {
                    settingsSel = 0;
                    settingsScroll = 0;
                    screen = Screen::Settings;
                }
            }
            break;
        }

        case Screen::Favorites: {
            const std::vector<FavoriteEntry> filtered = filteredFavorites();
            const int count = static_cast<int>(filtered.size());
            if (stepX != 0 && favChipFocus) {
                favFilter = (favFilter + (stepX > 0 ? 1 : 2)) % 3;
                favSel = 0;
                favScroll = 0;
                favChipFocus = false;
            }
            if (count > 0) {
                favSel = std::max(0, std::min(count - 1, favSel));
                if (favChipFocus) {
                    if (stepY > 0) favChipFocus = false;
                } else {
                    if (stepY != 0) {
                        const int nsel = favSel + stepY * kGridCols;
                        if (nsel < 0) favChipFocus = true;
                        else favSel = std::max(0, std::min(count - 1, nsel));
                    }
                    if (stepX != 0) favSel = std::max(0, std::min(count - 1, favSel + stepX));
                }
            } else {
                favSel = 0;
                favScroll = 0;
                favChipFocus = false;
            }
            if (a && count > 0) {
                openItem(mediaFromFavorite(filtered[static_cast<size_t>(favSel)]));
            }
            if ((y || minus) && count > 0) {
                const FavoriteEntry f = filtered[static_cast<size_t>(favSel)];
                favorites.remove(f.id);
                favoritesDirty = true;
                saveFavoritesNow();
                hudNotice = "Removed from My List";
                hudNoticeTimer = 2.0f;
            }
            if (b) screen = Screen::Library;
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
            const int count = static_cast<int>(settingsRows().size());
            if (count > 0) {
                moveSel(settingsSel, settingsScroll, count, stepY, kRowsSettings);
            } else {
                settingsSel = 0;
                settingsScroll = 0;
            }
            if (b) {
                screen = Screen::Library;
                break;
            }
            // The theme changes from any Settings row; the new colours show at once.
            // Vidiio Anime: row 1 (Audio) and row 2 (Best stream) react to Left/Right and A.
            if (stepX != 0) {
                if (kAnimeEdition && settingsSel == 1) toggleAnimeAudio(stepX);
                else if (kAnimeEdition && settingsSel == 2) cycleAnimeBestStream(stepX);
                else changeTheme(stepX);
            }
            if (a) {
                if (kAnimeEdition && settingsSel == 1) toggleAnimeAudio(1);
                else if (kAnimeEdition && settingsSel == 2) cycleAnimeBestStream(1);
                else changeTheme(1);
            }
            break;
        }

        case Screen::Search: {
            if (b) {
                screen = Screen::Home;
                break;
            }
            bool loading = false;
            bool hasState = false;
            if (searchState) {
                std::lock_guard<std::mutex> lk(searchState->m);
                loading = searchState->loading;
                hasState = true;
            }
            if (stepX != 0 && searchChipFocus) {
                searchFilter = (searchFilter + (stepX > 0 ? 1 : kSearchFilterCount - 1)) % kSearchFilterCount;
                searchSel = 0;
                searchScroll = 0;
                searchChipFocus = false;
                applog::info("app", std::string("search filter: ") + kSearchFilters[searchFilter]);
            }
            const std::vector<SearchResult> visible = visibleSearchResults();
            const int count = static_cast<int>(visible.size());
            if (count > 0) {
                searchSel = std::max(0, std::min(count - 1, searchSel));
                if (searchChipFocus) {
                    if (stepY > 0) searchChipFocus = false;
                } else {
                    if (stepY != 0) {
                        const int nsel = searchSel + stepY * kGridCols;
                        if (nsel < 0) searchChipFocus = true;
                        else searchSel = std::max(0, std::min(count - 1, nsel));
                    }
                    if (stepX != 0) searchSel = std::max(0, std::min(count - 1, searchSel + stepX));
                }
            } else {
                searchSel = 0;
                searchScroll = 0;
                searchChipFocus = false;
            }
            if (a) {
                if (count > 0 && !loading) {
                    const SearchResult& picked = visible[static_cast<size_t>(searchSel)];
                    if (minus && !picked.anime && !picked.item.id.empty()) {
                        toggleFavorite(picked.item);
                        hudNotice = favorites.has(picked.item.id) ? "Added to My List" : "Removed from My List";
                        hudNoticeTimer = 2.0f;
                    } else {
                        handleSearchResult(picked);
                    }
                } else if (!hasState || (!loading && count == 0)) {
                    openSearchKeyboard();
                }
            } else if (minus && count > 0 && !loading) {
                const SearchResult& picked = visible[static_cast<size_t>(searchSel)];
                if (!picked.anime && !picked.item.id.empty()) {
                    toggleFavorite(picked.item);
                    hudNotice = favorites.has(picked.item.id) ? "Added to My List" : "Removed from My List";
                    hudNoticeTimer = 2.0f;
                }
            }
            if (x) openSearchKeyboard();
            break;
        }

        case Screen::Detail: {
            if (linkViewOpen) {
                if (b || a || x) linkViewOpen = false;
                break;
            }
            if (detailAnime && matchPickerOpen) {
                // "Change match" card: Up/Down move, A picks, B or X closes.
                int count = 0;
                if (matchPickerState) {
                    std::lock_guard<std::mutex> lk(matchPickerState->m);
                    count = static_cast<int>(matchPickerState->candidates.size());
                }
                if (b || x) {
                    matchPickerOpen = false;
                } else if (count > 0) {
                    matchPickSel = std::max(0, std::min(count - 1, matchPickSel));
                    if (stepY != 0) matchPickSel = (matchPickSel + (stepY > 0 ? 1 : count - 1)) % count;
                    if (a) chooseAnimeMatchPickerIndex(matchPickSel);
                }
                break;
            }
            if (b) {
                screen = detailReturn;
                break;
            }
            if (detailAnime) {
                // Anime detail page: AniList episodes and official watch links, plus a
                // Cinemeta match for the stream add-ons.
                if (animeDetailFailed()) {
                    if (a) {
                        animeDetailState = std::make_shared<AnimeDetailState>();
                        animeMatchState = std::make_shared<AnimeMatchState>();
                        startAnimeDetail(detailAnimeInfo);
                    }
                    break;
                }
                if (x) {
                    openAnimeMatchPicker();
                    break;
                }
                const AnimeItem info = animeDetailItem();
                const bool isMovie = info.isMovie;
                if (stepX != 0) {
                    // Left/Right on the season selector switches seasons; elsewhere it switches tabs.
                    bool seasonSteers = false;
                    if (detailTab == 0 && !isMovie) {
                        std::vector<SeasonGroup> g = animeDetailSeasonGroups();
                        seasonSteers = detailSeasonFocus && g.size() > 1;
                    }
                    if (!seasonSteers) activateAnimeTab(1 - detailTab);
                }
                if (detailTab == 0) {
                    if (isMovie) {
                        if (a) startAnimeMovieSources();
                    } else {
                        std::vector<AnimeEpisode> animeEps;
                        std::vector<SeasonGroup> groups = animeDetailSeasonGroups(&animeEps);
                        const int groupCount = static_cast<int>(groups.size());
                        const bool hasSelect = groupCount > 1;
                        detailSeason = groupCount > 0 ? std::max(0, std::min(groupCount - 1, detailSeason)) : 0;
                        const int groupSize = groupCount > 0
                                                  ? static_cast<int>(groups[static_cast<size_t>(detailSeason)].episodeIndexes.size())
                                                  : 0;
                        if (!hasSelect) detailSeasonFocus = false;
                        if (stepX != 0 && hasSelect && detailSeasonFocus) {
                            detailSeason = (detailSeason + (stepX > 0 ? 1 : groupCount - 1)) % groupCount;
                            detailSel = 0;
                            detailScroll = 0;
                        } else if (stepY != 0 && groupSize > 0) {
                            if (detailSeasonFocus) {
                                if (stepY > 0) detailSeasonFocus = false;
                            } else if (hasSelect && stepY < 0 && detailSel == 0) {
                                detailSeasonFocus = true;
                            } else {
                                moveSel(detailSel, detailScroll, groupSize, stepY, kRowsEpisodes);
                            }
                        }
                        if (groupSize > 0) {
                            detailSel = std::max(0, std::min(groupSize - 1, detailSel));
                        } else {
                            detailSel = 0;
                            detailScroll = 0;
                        }
                        if (a && groupCount > 0) {
                            if (detailSeasonFocus) {
                                detailSeasonFocus = false;
                                detailSel = 0;
                                detailScroll = 0;
                            } else {
                                playAnimeEpisode(groups[static_cast<size_t>(detailSeason)]
                                                     .episodeIndexes[static_cast<size_t>(detailSel)]);
                            }
                        }
                    }
                } else {
                    int count = 0;
                    if (animeDetailState) {
                        std::lock_guard<std::mutex> lk(animeDetailState->m);
                        count = static_cast<int>(animeDetailState->detail.watchLinks.size());
                    }
                    if (count > 0) {
                        moveSel(detailLinkSel, detailLinkScroll, count, stepY, kRowsEpisodes);
                    } else {
                        detailLinkSel = 0;
                        detailLinkScroll = 0;
                    }
                    if (a && count > 0) openAnimeLink(detailLinkSel);
                }
                if (minus) toggleDetailFavorite();
                break;
            }
            if (detailItem.type != "series") {
                // Movie details page: favorite button (Minus) and Find sources (A).
                if (a && !detailItem.id.empty()) {
                    sourcesReturn = Screen::Detail;
                    screen = Screen::Sources;
                    startSources("movie", detailItem.id, detailItem.name);
                }
                if (minus) toggleDetailFavorite();
                break;
            }
            std::shared_ptr<DetailState> st = detailState;
            // One Pace: copy the addon's clean title, poster and synopsis once the meta is in.
            if (detailOnePace && !detailOnePaceApplied && st) {
                std::lock_guard<std::mutex> lk(st->m);
                if (!st->loading) {
                    detailOnePaceApplied = true;
                    if (!st->title.empty()) detailItem.name = st->title;
                    if (!st->poster.empty()) detailItem.poster = st->poster;
                    if (!st->description.empty()) detailItem.description = st->description;
                }
            }
            bool loading = true;
            std::string error;
            std::vector<SeasonGroup> groups = detailSeasonGroups(&loading, &error);
            const int groupCount = static_cast<int>(groups.size());
            const bool hasSelect = groupCount > 1;
            detailSeason = groupCount > 0 ? std::max(0, std::min(groupCount - 1, detailSeason)) : 0;
            // Vidiio Anime: the Watch Guide opened this One Pace title for one arc. Select
            // that arc's season once the meta is in, or say that the title lacks the arc.
            if (kAnimeEdition && detailOnePace && !loading && error.empty() && groupCount > 0 &&
                !detailArcApplied && detailPendingArc >= 0) {
                detailArcApplied = true;
                int match = -1;
                for (int gi = 0; gi < groupCount; ++gi) {
                    if (watchGuideArcIndexByName(groups[static_cast<size_t>(gi)].name) == detailPendingArc) {
                        match = gi;
                        break;
                    }
                }
                const std::vector<WatchGuideArc>& guide = watchGuideArcs();
                const bool known = detailPendingArc < static_cast<int>(guide.size());
                if (match >= 0) {
                    detailSeason = match;
                    detailSel = 0;
                    detailScroll = 0;
                    detailSeasonFocus = false;
                    if (known) {
                        applog::info("guide", "arc season selected: " +
                                                  guide[static_cast<size_t>(detailPendingArc)].name + " (season " +
                                                  std::to_string(groups[static_cast<size_t>(match)].season) + ")");
                    }
                } else if (known) {
                    hudNotice = guide[static_cast<size_t>(detailPendingArc)].name +
                                " is not in this One Pace title yet.";
                    hudNoticeTimer = 3.5f;
                }
                detailPendingArc = -1;
            }
            const int groupSize =
                groupCount > 0 ? static_cast<int>(groups[static_cast<size_t>(detailSeason)].episodeIndexes.size()) : 0;
            if (a && !loading && !error.empty() && groupCount == 0) {
                if (detailOnePace) retryOnePaceDetail();
                break;
            }
            if (!hasSelect) detailSeasonFocus = false;
            if (stepX != 0 && hasSelect && detailSeasonFocus) {
                detailSeason = (detailSeason + (stepX > 0 ? 1 : groupCount - 1)) % groupCount;
                detailSel = 0;
                detailScroll = 0;
            } else if (stepY != 0 && groupSize > 0) {
                if (detailSeasonFocus) {
                    if (stepY > 0) detailSeasonFocus = false;
                } else if (hasSelect && stepY < 0 && detailSel == 0) {
                    detailSeasonFocus = true;
                } else {
                    moveSel(detailSel, detailScroll, groupSize, stepY, kRowsEpisodes);
                }
            }
            if (groupSize > 0) {
                detailSel = std::max(0, std::min(groupSize - 1, detailSel));
            } else {
                detailSel = 0;
                detailScroll = 0;
            }
            if (a && st && groupCount > 0 && !loading) {
                if (detailSeasonFocus) {
                    detailSeasonFocus = false;
                    detailSel = 0;
                    detailScroll = 0;
                } else {
                    Episode ep;
                    {
                        std::lock_guard<std::mutex> lk(st->m);
                        const int idx = groups[static_cast<size_t>(detailSeason)]
                                            .episodeIndexes[static_cast<size_t>(detailSel)];
                        if (idx >= 0 && idx < static_cast<int>(st->episodes.size())) {
                            ep = st->episodes[static_cast<size_t>(idx)];
                        }
                    }
                    sourcesReturn = Screen::Detail;
                    screen = Screen::Sources;
                    startSources("series", ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode),
                                 detailItem.name, ep.season, ep.episode, ep.name, ep.id);
                }
            }
            // Vidiio Anime: X marks the selected One Pace episode watched / unwatched; Y
            // marks the whole arc watched, or unwatched when it is finished.
            if (kAnimeEdition && detailOnePace) {
                if (x) toggleOnePaceEpisode();
                if (y) toggleOnePaceArc();
            }
            if (minus) toggleDetailFavorite();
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
            if (a && addonsSel >= 0 && addonsSel < count) toggleAddon(addonsSel);
            if (y) updateAddons();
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
            if (count > 0) {
                if (kAnimeEdition) {
                    // 10 links per page: Up/Down moves and follows the page; Left/Right and
                    // LB/RB flip the page and select its first link.
                    if (stepY != 0) moveSourceSelection(sourcesSel, sourcesPage, count, stepY);
                    if (stepX != 0) goToSourcePage(sourcesSel, sourcesPage, count, sourcesPage + stepX);
                    if (lb) goToSourcePage(sourcesSel, sourcesPage, count, sourcesPage - 1);
                    if (rb) goToSourcePage(sourcesSel, sourcesPage, count, sourcesPage + 1);
                    sourcesSel = std::max(0, std::min(count - 1, sourcesSel));
                    sourcesPage = std::max(0, std::min(sourcePageCount(count) - 1, sourcesPage));
                } else {
                    moveSel(sourcesSel, sourcesScroll, count, stepY, kRowsSources);
                }
            } else {
                sourcesSel = 0;
                sourcesScroll = 0;
                sourcesPage = 0;
            }
            // Vidiio Anime: check page 1 on its own once the fast addons had a moment to fill
            // it (or when every addon answered), and any other page as soon as it is shown.
            if (kAnimeEdition && st) {
                int wantPage = -1;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    syncSourcePages(*st);
                    if (!st->sources.empty()) {
                        const int page = std::max(0, std::min(sourcePages(*st) - 1, sourcesPage));
                        const bool ready =
                            page != 0 || st->fetchDone ||
                            std::chrono::steady_clock::now() >= st->pageOneAt;
                        if (ready && sourcePageState(*st, page) == 0) wantPage = page;
                    }
                }
                if (wantPage >= 0) requestSourcePage(wantPage);
            }
            // Vidiio Anime: auto-play the best checked working stream for the Subbed / Dubbed
            // choice as soon as page 1 is checked. When the checked pages have no working
            // link, the next unchecked page is checked and auto-play keeps waiting; it gives
            // up only when every page is checked and no addon or retry is left.
            if (kAnimeEdition && animeAutoPending && st) {
                bool noSources = false;
                bool pageOneChecked = false;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    const int totalNow = static_cast<int>(st->sources.size());
                    noSources = totalNow == 0 && st->fetchDone && !sourceCheckBusy(*st);
                    pageOneChecked = totalNow > 0 && sourcePageState(*st, 0) == 2;
                }
                if (noSources) {
                    animeAutoPending = false;
                    animeAutoTrying = false;
                    animeAutoSession = false;
                    animeAutoTried.clear();
                } else if (pageOneChecked) {
                    bool waiting = false;
                    const int idx = nextAnimeStream(animeAutoTried, waiting);
                    if (idx >= 0) {
                        animeAutoPending = false;
                        resetPlayFailover();
                        animeAutoTrying = true;
                        animeAutoSession = true;
                        startAnimeAutoStream(idx);
                        break;
                    }
                    if (!waiting) {
                        const AnimeAudio want = animePickAudio();
                        animeAutoPending = false;
                        animeAutoTrying = false;
                        animeAutoSession = false;
                        animeAutoTried.clear();
                        hudNotice = std::string("No working ") + animeAudioLabel(want) +
                                    " stream found. Pick one from the list.";
                        hudNoticeTimer = 4.0f;
                    }
                }
            }
            // Vidiio (main build): Up Next / next episode starts the first direct source
            // once every source is checked. Vidiio Anime uses the auto-play flow above.
            if (autoPlayNextSource && st && stageDone) {
                autoPlayNextSource = false;
                StreamSource src;
                bool found = false;
                {
                    std::lock_guard<std::mutex> lk(st->m);
                    // Prefer a direct link; fall back to a torrent when nothing else is left.
                    for (const StreamSource& s : st->sources) {
                        if (!s.url.empty() && !s.isTorrent && !isNonVideoSource(s) &&
                            s.url.compare(0, 7, "magnet:") != 0) {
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
                    resetPlayFailover();
                    if (src.isTorrent || src.url.compare(0, 7, "magnet:") == 0) beginPlayTorrent(src);
                    else beginPlay(src);
                }
                break;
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
                    if (kAnimeEdition) {
                        animeAutoPending = false;
                        animeAutoTrying = false;
                        animeAutoSession = false;
                        animeAutoTried.clear();
                    }
                    clearStallState();
                    resetPlayFailover();
                    stallBudget.reset();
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
            if (minus && !sourceId.empty()) {
                const MediaItem favItem = currentTitleItem();
                toggleFavorite(favItem);
                hudNotice = favorites.has(favItem.id) ? "Added to My List" : "Removed from My List";
                hudNoticeTimer = 2.0f;
            }
            if (y) {
                autoPlayNextSource = false;
                animeAutoTrying = false;
                animeAutoTried.clear();
                startSources(sourceType, sourceId, sourceTitle, sourceSeason, sourceEpisode, std::string(),
                             sourceStreamId);
            }
            if (b) {
                autoPlayNextSource = false;
                animeAutoPending = false;
                animeAutoTrying = false;
                animeAutoSession = false;
                animeAutoTried.clear();
                screen = sourcesReturn;
            }
            break;
        }

        case Screen::Player: {
            std::string err = player.lastError();
            // Vidiio Anime auto-play: a failed load is not an error card; try the next best
            // stream instead.
            if (kAnimeEdition && animeAutoTrying && (!err.empty() || !playerError.empty())) {
                const std::string why = !err.empty() ? err : playerError;
                const std::string switchNotice = animeSwitchReason();
                applog::warn("play", "auto best: " + playerTitle + " failed: " + why);
                // A stalled or long-buffering stream counts against the failover budget.
                if (!stallBudget.takeSwitch(animeFailCause)) {
                    animeStallBudgetStop();
                    break;
                }
                if (tryNextAutoStream()) {
                    if (!animeAutoPending) {
                        hudNotice = switchNotice + " Trying another source";
                        hudNoticeTimer = 3.5f;
                    }
                    break;
                }
                autoPlayGiveUp("No stream loaded. Pick one from the list.");
                break;
            }
            if (!err.empty() && playerError.empty()) {
                playerError = err;
                animeFailCause = FailCause::Failed;
                applog::error("play", "playback failed: " + err);
                saveProgressNow(true);
                stopTorrent();
            }
            if (!playerError.empty()) {
                // The stream failed to load or failed while playing: try the next working
                // direct source before stopping on the error card.
                if (!b && tryNextSourceAfterError()) break;
                if (b) {
                    playerLocked = false;
                    unlockHold = 0.0f;
                    clearStallState();
                    stallBudget.reset();
                    player.stop();
                    stopTorrent();
                    playerError.clear();
                    animeFailCause = FailCause::Failed;
                    screen = playerReturn;
                }
                break;
            }

            // Vidiio Anime auto-play: once the file is open, check that its audio tracks
            // match the audio this stream was picked for (playbackAudio); if not, try the
            // next best stream.
            if (kAnimeEdition && animeAutoTrying && !animeAutoAudioChecked && player.isFileLoaded()) {
                animeAutoAudioChecked = true;
                std::vector<std::string> tags;
                std::string tagList;
                for (const Player::AudioTrackInfo& t : player.audioTracks()) {
                    tags.push_back(t.lang);
                    if (!tagList.empty()) tagList += ",";
                    tagList += t.lang.empty() ? std::string("und") : t.lang;
                }
                if (!audioMatchesPreference(tags, playbackAudio)) {
                    applog::info("play", "auto best: " + playerTitle + " audio [" + tagList +
                                             "] does not match " + animeAudioLabel(playbackAudio) +
                                             ": trying next");
                    animeFailCause = FailCause::AudioMismatch;
                    const std::string switchNotice = animeSwitchReason();
                    if (tryNextAutoStream()) {
                        if (!animeAutoPending) {
                            hudNotice = switchNotice + " Trying another source";
                            hudNoticeTimer = 3.5f;
                        }
                        break;
                    }
                    autoPlayGiveUp(std::string("No stream matched ") + animeAudioLabel(playbackAudio) +
                                   " audio. Pick one from the list.");
                    break;
                }
                animeAutoTrying = false;
                animeAutoTried.clear();
                applog::info("play", std::string("auto best: playing ") + playerTitle + " | audio [" +
                                         tagList + "] matches " + animeAudioLabel(playbackAudio));
                hudNotice = std::string("Auto: ") + animeAudioLabel(playbackAudio) + " stream";
                hudNoticeTimer = 3.0f;
            }

            // Minus locks the screen: playback continues, but controls do nothing until unlocked.
            if (minus && !playerLocked) {
                playerLocked = true;
                showHud = false;
                subMenuOpen = false;
                audioMenuOpen = false;
                unlockHold = 0.0f;
                lockMsgTimer = 3.0f;
                pendingSwipeX = 0;
                pendingSwipeY = 0;
                tapPending = false;
                applog::info("play", "screen locked");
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
                    // Multi-file torrents: once the metadata is known, let the user choose
                    // which video file to play instead of always streaming the largest one.
                    if (!torrentPickResolved) {
                        const std::vector<TorrentStream::FileEntry> all = TorrentStream::instance().files();
                        const std::vector<TorrentStream::FileEntry> playable = torrentPlayableFiles(all);
                        if (!all.empty() && playable.empty()) {
                            // Every file is over 4 GB: nothing in this torrent can play on the Switch.
                            playerError = "This torrent's video file is over 4 GB and cannot play on Switch.";
                            applog::warn("torrent", "no playable file under 4 GB (" + std::to_string(all.size()) +
                                                          " files, " + std::to_string(ts.totalBytes) + " bytes)");
                            stopTorrent();
                            break;
                        }
                        if (!playable.empty()) {
                            torrentHasMultiFiles = playable.size() > 1;
                            if (playable.size() <= 1) {
                                torrentPickResolved = true;
                                torrentPickOpen = false;
                            } else {
                                if (!torrentPickOpen) {
                                    int defaultIdx = ts.fileIndex;
                                    if (defaultIdx < 0) defaultIdx = TorrentStream::instance().status().fileIndex;
                                    openTorrentPicker(playable, defaultIdx);
                                }
                                const int count = static_cast<int>(torrentPickFiles.size());
                                moveSel(torrentPickSel, torrentPickScroll, count, stepY, kRowsTorrentFiles);
                                if (a) {
                                    confirmTorrentFile(torrentPickSel);
                                } else if (b) {
                                    cancelTorrentPlayback();
                                    break;
                                }
                            }
                        }
                    }
                    if (torrentPickOpen) break;  // wait for the file choice
                    // After a file switch, wait until the engine serves the chosen file.
                    // If the switch does not happen within 3 s, play what the engine has.
                    if (torrentSwitchTo >= 0) {
                        torrentSwitchTick += dt;
                        if (ts.fileIndex == torrentSwitchTo || torrentSwitchTick > 3.0f) {
                            if (ts.fileIndex != torrentSwitchTo) {
                                applog::warn("torrent", "file switch did not arrive in time; using current file");
                                torrentSwitchName.clear();
                            }
                            torrentSwitchTo = -1;
                        }
                    }
                    if (torrentPickResolved && torrentSwitchTo < 0) {
                        const std::string url = TorrentStream::instance().streamUrl();
                        if (!url.empty()) {
                            torrentLoaded = true;
                            // Resume the saved point on the first load only; a file picked in
                            // the picker (torrentSwitchName) starts at the beginning.
                            const double resume = torrentSwitchName.empty() ? torrentResumeSec : 0.0;
                            torrentResumeSec = 0.0;
                            applyPlayerLanguageMode();
                            if (!player.load(url, {}, resume)) {
                                playerError = "Could not start torrent playback.";
                                stopTorrent();
                            } else {
                                applog::info("torrent", "playing " + url + " | " + ts.name + " | " +
                                                           std::to_string(ts.totalBytes / (1024 * 1024)) + " MB" +
                                                           (resume > 0.0 ? " | resume at " + fmtTime(resume)
                                                                         : std::string()));
                                if (!torrentSwitchName.empty()) {
                                    // File switched while playing: mpv now plays the new file from
                                    // the start. Read its embedded tracks again and re-add the
                                    // addon subtitle that was selected.
                                    hudNotice = "Now playing: " + torrentSwitchName;
                                    torrentSwitchName.clear();
                                    embeddedSynced = false;
                                    embeddedSubs.clear();
                                    embeddedSubId = -1;
                                    subtitleApplyAttempts = 0;
                                    eofTimer = 0.0f;
                                    if (subtitleIndex >= 0) applySubtitle(subtitleIndex);
                                } else if (resume > 0.0) {
                                    hudNotice = "Resumed at " + fmtTime(resume);
                                } else {
                                    hudNotice = "Torrent stream ready: " + ts.name;
                                }
                                hudNoticeTimer = 4.0f;
                            }
                        }
                    }
                }
                if (!playerError.empty()) break;
            }

            // File picker opened during torrent playback: Up/Down + A switches the file in
            // place, B (or X) closes the picker and keeps the current video playing.
            if (torrentActive && torrentLoaded && torrentPickOpen) {
                const int count = static_cast<int>(torrentPickFiles.size());
                if (count <= 0) {
                    torrentPickOpen = false;
                    torrentPickInPlayback = false;
                } else {
                    moveSel(torrentPickSel, torrentPickScroll, count, stepY, kRowsTorrentFiles);
                    if (a) {
                        confirmTorrentFile(torrentPickSel);
                    } else if (b || x) {
                        torrentPickOpen = false;
                        torrentPickInPlayback = false;
                        applog::info("torrent", "file picker closed");
                    }
                    break;
                }
            }

            const double pos = player.position();
            const double dur = player.duration();
            const bool paused = player.isPaused();
#ifdef VIDIIO_ANIME_EDITION
            // Vidiio Anime: a stream that plays with progress for a while clears the stall
            // failover budget, so stalls far apart in a long episode do not add up.
            stallBudget.noteProgress(pos, dt);
#else
            // Vidiio (main): a stream that plays with progress for a while clears the
            // 3-switch failover count, so switches far apart in a long movie do not add up.
            mainFailover.noteProgress(pos, dt);
#endif
            // A stream that loaded, drew frames and makes no playback progress for a few
            // seconds counts as failed. While mpv waits for the network cache (slow Wi-Fi)
            // the 8 s stall timer pauses: the longer 45 s buffering timer runs instead, and
            // a mode change keeps the other timer rather than clearing it. The error flow
            // below then runs the failover checks: the main build
            // switches to the next working direct source (its 3-switch cap counts stalls and
            // long buffering too); Vidiio Anime runs auto-play / failover with the stall
            // budget and next-page checks.
            const bool buffering = player.isBuffering();
            // Log when mpv starts and stops waiting for the network cache, so a slow link
            // can be told apart from a frozen stream in the log.
            if (buffering != stallBuffering) {
                if (buffering) {
                    stallBuffering = true;
                    stallBufferingSec = 0.0;
                    applog::info("play", "stall guard: buffering started at " + fmtTime(pos) +
                                             " (" + playerTitle + ")");
                } else {
                    endStallBuffering();
                }
            }
            if (buffering) stallBufferingSec += dt;
            if (animeStall.update(!playingSourceUrl.empty() && player.isFileLoaded(),
                                  player.hasVideoFrame(), paused, player.isEof(), pos, dt,
                                  buffering)) {
                // Save progress at the live position before the error flow switches source.
                saveProgressNow(true);
                const double limit =
                    buffering ? StallGuard::kBufferingTimeoutSec : StallGuard::kTimeoutSec;
                // Keep the live stall position for the next source to start from (both
                // editions; beginPlay resumes from it).
                if (!playingSourceUrl.empty()) {
                    stallResumeKey = playKey;
                    stallResumePos = stallFailoverStart(pos, progress.resumePosition(playKey));
                }
#ifdef VIDIIO_ANIME_EDITION
                playerError = buffering ? "The stream buffered too long (no playback progress)."
                                        : "The stream stalled (no playback progress).";
                animeFailCause = buffering ? FailCause::BufferedTooLong : FailCause::Stalled;
                applog::warn("play",
                             std::string(buffering
                                             ? "stream buffering: no playback progress for "
                                             : "stream stalled: no playback progress for ") +
                                 std::to_string(static_cast<int>(limit)) + " s at " + fmtTime(pos) +
                                 " (" + playerTitle + "): treating as failed");
#else
                playerError = buffering ? "The stream stopped getting data."
                                        : "The stream made no progress.";
                applog::warn("play",
                             std::string(buffering ? "stall guard: buffering timeout after "
                                                   : "stall guard: no progress for ") +
                                 std::to_string(static_cast<int>(limit)) + " s at " + fmtTime(pos) +
                                 " (" + playerTitle + "): treating as failed");
#endif
                break;
            }
            // The kept stall position stays while the replacement stream loads. Once a source
            // is loaded and shows a frame, a position change means it plays: drop it. A source
            // that fails to load never gets here, so the next source still starts at the stall
            // position.
            if (!stallResumeKey.empty() && stallResumeKey == playKey && player.isFileLoaded() &&
                player.hasVideoFrame() &&
                std::fabs(pos - stallResumePos) > StallGuard::kMinProgressSec) {
                clearStallResume();
            }
            int ns = 0, ne = 0;
            std::string nName;
            const bool hasNext = computeNextEpisode(ns, ne, nName);
            // Vidiio Anime: the last episode of a One Pace arc shows the Next Arc card.
            std::string nextArcName;
            int nextArcSeason = 0, nextArcEpisode = 0;
            std::string nextArcEpisodeName;
            const bool nextIsArc = computeNextArc(nextArcName, nextArcSeason, nextArcEpisode, nextArcEpisodeName);

            // Subtitle tracks inside the stream file (mpv track-list) are read once the
            // file has loaded. The addon tracks arrive from the background fetch; the first
            // track (English first) is selected once the file has loaded; a failed download
            // is retried a few times before giving up.
            if (!embeddedSynced) syncEmbeddedSubtitles();
            if (subtitleState) {
                bool done = false, applied = true;
                std::vector<SubtitleTrack> tracks;
                {
                    std::lock_guard<std::mutex> lk(subtitleState->m);
                    done = subtitleState->done;
                    applied = subtitleState->applied;
                    if (done && !subtitleListSynced) tracks = subtitleState->tracks;
                }
                if (done && !subtitleListSynced) {
                    subtitleListSynced = true;
                    subtitleTracks = std::move(tracks);
                }
                if (done && !applied && dur > 0.0 && subtitlePending == -2 && !subDownload) {
                    if (kAnimeEdition && playbackAudio == AnimeAudio::Dubbed) {
                        // Vidiio Anime Dubbed stream: English audio by default, so leave
                        // subtitles off until the viewer turns one on in the subtitle menu (X).
                        std::lock_guard<std::mutex> lk(subtitleState->m);
                        subtitleState->applied = true;
                    } else if (!subtitleTracks.empty()) {
                        applySubtitle(0);  // Android: best track = first of the sorted list
                    } else if (embeddedSynced) {
                        // No addon track: use the best track inside the stream file instead.
                        // Wait for the stream's track list first: mpv can report a duration
                        // before the file-loaded event is handled. Once the stream is read,
                        // an empty track list is final.
                        autoSelectEmbeddedSubtitle();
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
                        // An embedded track that was playing keeps playing; show its label again.
                        bool embeddedPlaying = false;
                        for (const EmbeddedSubtitle& e : embeddedSubs) {
                            if (e.id == embeddedSubId) {
                                subtitleLabel = embeddedSubtitleLabel(e);
                                embeddedPlaying = true;
                                break;
                            }
                        }
                        if (!embeddedPlaying) subtitleLabel = "Unavailable";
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

            if (subMenuOpen || audioMenuOpen) {
                // Picker overlay: subtitle rows, or the audio tracks of the loaded stream
                // with Auto first.
                const bool audioMenu = audioMenuOpen;
                const int total = audioMenu ? audioMenuRowCount() : subtitleRowCount();
                const int visible = std::min(total, 8);
                int& sel = audioMenu ? audioMenuSel : subMenuSel;
                int& scroll = audioMenu ? audioMenuScroll : subMenuScroll;
                if (sel >= total) sel = total - 1;
                if (sel < 0) sel = 0;
                if (stepY != 0) {
                    sel = std::max(0, std::min(total - 1, sel + stepY));
                }
                if (sel < scroll) scroll = sel;
                if (sel >= scroll + visible) scroll = sel - visible + 1;
                if (scroll < 0) scroll = 0;
                if (zl) {
                    if (audioMenu) audioMenuOpen = false;
                    else openAudioMenu();
                } else if (a) {
                    if (audioMenu) {
                        chooseAudioRow(sel);
                        hudNotice = "Audio: " + audioLabel;
                    } else {
                        chooseSubtitleRow(sel);
                        hudNotice = "Subtitles: " + subtitleLabel;
                    }
                    hudNoticeTimer = 3.0f;
                } else if (b || x) {
                    subMenuOpen = false;
                    audioMenuOpen = false;
                }
            } else {
                if (a) player.togglePause();
                if (b) {
                    saveProgressNow(true);
                    autoPlayNextSource = false;
                    animeAutoTrying = false;
                    animeAutoTried.clear();
                    upNext.stop();
                    skipIntro.reset();
                    playerLocked = false;
                    unlockHold = 0.0f;
                    clearStallState();
                    stallBudget.reset();
                    player.stop();
                    stopTorrent();
                    screen = playerReturn;
                    break;
                }
                if (x) openSubtitleMenu();
                if (zl) openAudioMenu();
                if (zr) {
                    openTorrentPickerInPlayback();
                    break;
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
                if (stepX != 0) {
                    player.seekRelative(stepX > 0 ? 10.0 : -10.0);
                    resetAnimeStall();
                }
                if (stepY != 0) {
                    volume -= stepY * 5;
                    if (volume < 0) volume = 0;
                    if (volume > 100) volume = 100;
                    player.setVolume(volume);
                    hudNotice = "Volume " + std::to_string(volume);
                    hudNoticeTimer = 1.5f;
                }
                if (lb && skipIntro.visible()) {
                    player.seekAbsolute(skipIntro.skip(pos, dur));
                    resetAnimeStall();
                    hudNotice = "Skipped intro";
                    hudNoticeTimer = 2.0f;
                }
                if (rb && hasNext) {
                    goToNextEpisode();
                    break;
                }
            }

            if (!paused && !player.isEof() && dur > 0.0) {
                if (hasNext) {
                    if (!upNextStarted) {
                        upNext.start(dur);
                        upNextStarted = true;
                    }
                    if (upNext.tick(pos, dt) == upnext::Phase::Due) {
                        if (nextIsArc) {
                            applog::info("play", "next arc countdown finished: " + nextArcName);
                        } else {
                            applog::info("play", "up next countdown finished");
                        }
                        markOnePaceFinished(playKey);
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
                    recordPlaybackProgress(pos, dur);
                }
            }
            progressSaveTick += dt;
            if (progressDirty && progressSaveTick >= 20.0f) {
                progressSaveTick = 0.0f;
                saveProgressNow(false);
            }
            if (player.isEof() && !paused) {
                markOnePaceFinished(playKey);
                if (hasNext) {
                    applog::info("play", nextIsArc ? "end of file: playing next arc"
                                                    : "end of file: playing next episode");
                    goToNextEpisode();
                    break;
                }
                eofTimer += dt;
                if (eofTimer > 1.0f) {
                    applog::info("play", "end of file: back to sources");
                    saveProgressNow(true);
                    clearStallState();
                    stallBudget.reset();
                    player.stop();
                    stopTorrent();
                    screen = playerReturn;
                }
            }
            break;
        }
    }

    // Ease the Home shelves toward the target offset so shelf changes glide.
    homeViewY += (homeViewTargetY - homeViewY) * std::min(1.0f, dt * 12.0f);
    if (std::fabs(homeViewTargetY - homeViewY) < 0.5f) homeViewY = homeViewTargetY;

    // Fade the new screen in for a moment after a screen change (never over the player).
    if (screen != lastScreen) {
        lastScreen = screen;
        screenFade = (screen == Screen::Player) ? 0.0f : 1.0f;
    }
    if (screenFade > 0.0f) {
        screenFade -= dt / kScreenFadeSec;
        if (screenFade < 0.0f) screenFade = 0.0f;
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

namespace {

void drawPlayTriangle(Ui& ui, int x, int y, int w, int h, SDL_Color c) {
    for (int dx = 0; dx < w; ++dx) {
        const int hh = static_cast<int>((static_cast<long long>(h) * (dx + 1)) / (2 * w));
        ui.rect(x + dx, y + h / 2 - hh, 1, 2 * hh + 1, c);
    }
}

// One part of the hint line: an optional controller badge ("A", "Minus", "Up/Down") and
// the action text after it.
struct HintPart {
    std::string badge;
    std::string label;
};

// Split a hint string ("A Open   B Back   Plus Quit") into badge and label parts. Known
// button names at the start of a part become badges; other parts stay plain text.
std::vector<HintPart> parseHints(const std::string& hints) {
    static const char* const kTokens[] = {
        "Left/Right", "Up/Down", "LB / RB", "B / Tap", "A / X", "LB/RB", "Y/Min", "Minus", "Touch",
        "Plus",       "A",      "B",       "X",      "Y",     "LB",    "RB",
    };
    std::vector<HintPart> parts;
    size_t pos = 0;
    while (pos < hints.size()) {
        while (pos < hints.size() && hints[pos] == ' ') ++pos;
        if (pos >= hints.size()) break;
        const size_t end = hints.find("  ", pos);
        std::string seg = (end == std::string::npos) ? hints.substr(pos) : hints.substr(pos, end - pos);
        pos = (end == std::string::npos) ? hints.size() : end;
        seg = strutil::trim(seg);
        if (seg.empty()) continue;
        HintPart part;
        for (const char* tok : kTokens) {
            const std::string t(tok);
            if (seg.size() > t.size() && seg.compare(0, t.size(), t) == 0 && seg[t.size()] == ' ') {
                part.badge = t;
                part.label = strutil::trim(seg.substr(t.size() + 1));
                break;
            }
        }
        if (part.badge.empty()) part.label = seg;
        parts.push_back(part);
    }
    return parts;
}

}  // namespace

int App::Impl::activeTabIndex() const {
    Screen s = screen;
    if (s == Screen::Detail) s = detailReturn;
    else if (s == Screen::Sources) s = sourcesReturn == Screen::Detail ? detailReturn : sourcesReturn;
    else if (s == Screen::Guide) s = Screen::Anime;
    else if (s == Screen::Downloads || s == Screen::Addons || s == Screen::Settings || s == Screen::Favorites) {
        s = Screen::Library;
    }
    for (int i = 0; i < kTabCount; ++i) {
        if (kTabs[i].screen == s) return i;
    }
    return -1;
}

void App::Impl::drawNavIcon(Screen s, int cx, int cy, SDL_Color c, SDL_Color bgc) {
    switch (s) {
        case Screen::Home:  // roof + body
            ui.triangle(cx, cy - 12, 26, 12, c);
            ui.roundRect(cx - 11, cy, 22, 13, 2, c);
            ui.rect(cx - 3, cy + 5, 6, 8, bgc);
            break;
        case Screen::Movies:  // screen with a play mark
            ui.roundRect(cx - 13, cy - 10, 26, 20, 4, c);
            drawPlayTriangle(ui, cx - 5, cy - 6, 10, 12, bgc);
            break;
        case Screen::TvShows:  // screen + stand
            ui.roundRect(cx - 13, cy - 11, 26, 18, 3, c);
            ui.rect(cx - 4, cy + 9, 8, 3, c);
            ui.rect(cx - 9, cy + 12, 18, 2, c);
            ui.rect(cx - 9, cy - 7, 18, 10, bgc);
            break;
        case Screen::Anime:  // sparkle
            ui.line(cx, cy - 12, cx, cy + 12, 3, c);
            ui.line(cx - 12, cy, cx + 12, cy, 3, c);
            ui.line(cx - 7, cy - 7, cx + 7, cy + 7, 2, c);
            ui.line(cx - 7, cy + 7, cx + 7, cy - 7, 2, c);
            break;
        case Screen::Search:  // magnifier
            ui.circle(cx - 2, cy - 3, 9, c);
            ui.circle(cx - 2, cy - 3, 6, bgc);
            ui.line(cx + 3, cy + 2, cx + 11, cy + 10, 3, c);
            break;
        case Screen::Library:  // four tiles
            ui.roundRect(cx - 11, cy - 11, 9, 9, 2, c);
            ui.roundRect(cx + 2, cy - 11, 9, 9, 2, c);
            ui.roundRect(cx - 11, cy + 2, 9, 9, 2, c);
            ui.roundRect(cx + 2, cy + 2, 9, 9, 2, c);
            break;
        default:
            break;
    }
}

void App::Impl::drawHeart(int cx, int cy, int r, SDL_Color c) {
    ui.circle(cx - r / 2, cy - r / 4, (r + 1) / 2 + 1, c);
    ui.circle(cx + r / 2, cy - r / 4, (r + 1) / 2 + 1, c);
    const int top = cy - r / 4;
    const int h = r + r / 2;
    for (int i = 0; i < h; ++i) {
        const int half = static_cast<int>((static_cast<long long>(r + 1) * (h - i)) / h);
        ui.rect(cx - half, top + i, 2 * half + 1, 1, c);
    }
}

void App::Impl::drawNavBar() {
    if (kAnimeEdition) return;  // Vidiio Anime: the tabs sit in the Crunchyroll-style top bar
    const int y = kScreenH - kNavH;
    ui.rect(0, y, kScreenW, kNavH, colors::nav);
    ui.rect(0, y, kScreenW, 1, colors::line);
    const int active = activeTabIndex();
    const int itemW = kScreenW / kTabCount;
    for (int i = 0; i < kTabCount; ++i) {
        const int x = i * itemW;
        const int cx = x + itemW / 2;
        const bool on = (i == active);
        if (on) {
            ui.roundRect(cx - 32, y + 7, 64, 30, 15, colors::accentFaint);
            ui.gradient(cx - 16, y, 32, 3, colors::accent, colors::accent2);
        }
        drawNavIcon(kTabs[i].screen, cx, y + 22, on ? colors::accent : SDL_Color{140, 140, 140, 255}, colors::nav);
        ui.textCenter(kTabs[i].label, cx, y + 42, on ? colors::accent : SDL_Color{145, 145, 145, 255}, 16, on);
        registerTouch(x, y, itemW, kNavH, TA_Nav, i);
    }
}

void App::Impl::drawHeader(const std::string& title, bool homeLogo) {
    // A thin accent-to-accent2 strip at the top edge gives every screen the theme colours.
    ui.gradient(0, 0, kScreenW, 2, colors::accent, colors::accent2);
    if (kAnimeEdition) {
        // Vidiio Anime: Crunchyroll-style top tab bar on every screen: the emblem and the
        // section tabs, with the active tab underlined in the theme accent, and the page
        // title (sub-screens only) on the right. Theme colours only: no Crunchyroll orange.
        ui.rect(0, 0, kScreenW, kHeaderH, colors::bg);
        ui.rect(0, kHeaderH - 1, kScreenW, 1, colors::line);
        int x = 24;
        if (animeLogoHome) {
            const int ly = (kHeaderH - kHomeLogoSize) / 2;
            SDL_Rect dst{x, ly, kHomeLogoSize, kHomeLogoSize};
            SDL_RenderCopy(renderer, animeLogoHome, nullptr, &dst);
            x += kHomeLogoSize + 26;
        } else {
            const std::string name = kAppName;
            ui.text(name, x, 16, colors::accent, 26, true);
            x += ui.textWidth(name, 26, true) + 26;
        }
        const int active = activeTabIndex();
        for (int i = 0; i < kTabCount; ++i) {
            const std::string label = kTabs[i].label;
            const bool on = (i == active);
            const int tw = ui.textWidth(label, 18, true);
            ui.text(label, x, 21, on ? colors::text : SDL_Color{150, 150, 150, 255}, 18, true);
            if (on) ui.gradient(x, kHeaderH - 4, tw, 3, colors::accent, colors::accent2);
            registerTouch(x - 10, 2, tw + 20, kHeaderH - 4, TA_Nav, i);
            x += tw + 30;
        }
        int rx = kScreenW - 24;
        if (!title.empty() && !isSection(screen)) {
            const std::string shown = fit(title, 360, 17, true);
            ui.textRight(shown, rx, 23, colors::textDim, 17, true);
            rx -= ui.textWidth(shown, 17, true) + 18;
        }
        if (appletMode) ui.textRight("Applet mode: no sound", rx, 25, colors::warn, 14);
        return;
    }
    if (homeLogo) {
        if (kAnimeEdition && animeLogoHome) {
            // Vidiio Anime: the One Piece emblem replaces the plain text logo.
            const int lx = 28, ly = (kHeaderH - kHomeLogoSize) / 2;
            const int radius = static_cast<int>(kHomeLogoSize * vidiio::kAnimeLogoCorner + 0.5f);
            ui.roundRect(lx - 2, ly - 2, kHomeLogoSize + 4, kHomeLogoSize + 4, radius + 2, colors::accent);
            SDL_Rect dst{lx, ly, kHomeLogoSize, kHomeLogoSize};
            SDL_RenderCopy(renderer, animeLogoHome, nullptr, &dst);
        } else {
            ui.text(kAppName, 28, 14, colors::accent, 30, true);
        }
    } else {
        ui.text(fit(title, 900, 27, true), 28, 16, colors::text, 27, true);
    }
    const int bs = 40;
    const int by = 12;
    const int lx = kScreenW - 28 - bs;
    const int sx = lx - 10 - bs;
    ui.roundRect(sx, by, bs, bs, 20, colors::menu);
    drawNavIcon(Screen::Search, sx + 20, by + 20, colors::text, colors::menu);
    registerTouch(sx, by, bs, bs, TA_SearchBar);
    ui.roundRect(lx, by, bs, bs, 20, colors::menu);
    drawNavIcon(Screen::Library, lx + 20, by + 20, colors::text, colors::menu);
    registerTouch(lx, by, bs, bs, TA_Nav, 5);
    if (appletMode) {
        ui.textRight("Applet mode: no sound", sx - 16, 25, colors::warn, 14);
    }
}

// Controller-friendly hint line: each button name sits in a small rounded badge and the
// action text follows it ("[A] Open  [B] Back"), so the controls are quick to scan.
void App::Impl::drawHint(const std::string& hints) {
    // Vidiio Anime has no bottom nav bar: the control hints sit at the bottom edge.
    drawHintRow(hints, 28, kScreenW - 56, kAnimeEdition ? kScreenH - 46 : kContentBottom);
}

void App::Impl::drawHintRow(const std::string& hints, int x0, int maxW, int baseY) {
    if (hints.empty()) return;
    const std::vector<HintPart> parts = parseHints(hints);
    if (parts.empty()) return;
    const int labelSize = 15, badgeSize = 13, badgeH = 20;
    const int gap = 6, segGap = 20;
    auto segWidth = [&](const HintPart& p) {
        int w = ui.textWidth(p.label, labelSize, false);
        if (!p.badge.empty()) w += ui.textWidth(p.badge, badgeSize, true) + 12 + gap;
        return w;
    };
    // Use every segment that fits; cut the tail with "..." instead of shrinking the text.
    int total = 0;
    size_t shown = 0;
    for (size_t i = 0; i < parts.size(); ++i) {
        const int add = (shown == 0 ? 0 : segGap) + segWidth(parts[i]);
        if (shown > 0 && total + add > maxW - 30) break;
        total += add;
        shown = i + 1;
    }
    if (shown == 0) shown = 1;
    const bool cut = shown < parts.size();
    int x = x0;
    const int badgeY = baseY + 3;
    const int labelY = baseY + 4;
    for (size_t i = 0; i < shown; ++i) {
        const HintPart& p = parts[i];
        if (!p.badge.empty()) {
            const int bw = ui.textWidth(p.badge, badgeSize, true) + 12;
            ui.roundRect(x, badgeY, bw, badgeH, badgeH / 2, colors::panelHi);
            ui.text(p.badge, x + 6, badgeY + 2, colors::text, badgeSize, true);
            x += bw + gap;
        }
        x += ui.text(p.label, x, labelY, colors::textDim, labelSize);
        x += segGap;
    }
    if (cut) ui.text("...", x, labelY, colors::textDim, labelSize);
}

// Loading placeholder card: a soft pulsing gradient panel in the theme colours, shown while
// a poster loads (and behind the loading grids). phase offsets the pulse per column so the
// grid shimmers from left to right.
void App::Impl::drawLoadingCard(int x, int y, int w, int h, float phase) {
    const float t = static_cast<float>(SDL_GetTicks() % 1500) / 1500.0f + phase;
    const float wave = 0.5f - 0.5f * std::cos(t * 6.2831853f);  // 0..1 smooth pulse
    const SDL_Color top = blendColor(colors::panelHi, colors::accentSoft, 0.70f + 0.30f * wave);
    const SDL_Color bottom = blendColor(colors::row, colors::accent2, 0.93f - 0.15f * wave);
    ui.gradientRoundRect(x, y, w, h, 14, top, bottom, false);
}

void App::Impl::drawSkeletonGrid(int x0, int y0, int cols, int rows, int cardW, int cardH, int gapX, int gapY,
                                 bool titles) {
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            const int x = x0 + c * (cardW + gapX);
            const int y = y0 + r * (cardH + gapY);
            drawLoadingCard(x, y, cardW, cardH, static_cast<float>(c) * 0.06f);
            if (titles) ui.roundRect(x, y + cardH + 10, cardW - 30, 10, 5, colors::row);
        }
    }
}

// A short accent-to-accent2 bar that slides back and forth: the loading motion for lists.
void App::Impl::drawLoadingBar(int cx, int y) {
    const int trackW = 180, trackH = 5;
    const int tx = cx - trackW / 2;
    ui.roundRect(tx, y, trackW, trackH, 2, colors::row);
    const int barW = 62;
    const Uint32 phase = SDL_GetTicks() % 1300;
    float t = phase < 650 ? static_cast<float>(phase) / 650.0f : static_cast<float>(1300 - phase) / 650.0f;
    t = t * t * (3.0f - 2.0f * t);  // ease in and out
    const int bx = tx + static_cast<int>((trackW - barW) * t);
    ui.gradient(bx, y + 1, barW, trackH - 2, colors::accent, colors::accent2);
}

void App::Impl::drawLoading(const std::string& label, int cx, int y) {
    ui.textCenter(label, cx, y, colors::textDim, 24);
    drawLoadingBar(cx, y + 40);
}

void App::Impl::drawPosterCard(const MediaItem& it, bool selected, int x, int y, int w, int h, int action, int a,
                               int b) {
    if (selected) ui.roundRect(x - 4, y - 4, w + 8, h + 8, 18, colors::accent);
    ui.roundRect(x, y, w, h, 14, colors::panel);
    if (!posters.draw(it.poster, x, y, w, h)) {
        // Poster still loading: a pulsing accent placeholder instead of an empty box.
        if (!it.poster.empty()) drawLoadingCard(x, y, w, h);
        const std::string letter = it.name.empty() ? std::string("?") : it.name.substr(0, 1);
        ui.textCenter(letter, x + w / 2, y + h / 2 - 18, colors::textDim, 32, true);
    }
    if (!it.imdbRating.empty()) {
        const std::string rating = it.imdbRating;
        const int tw = ui.textWidth(rating, 14, true);
        const int bw = tw + 26;
        ui.roundRect(x + w - bw - 6, y + 6, bw, 22, 6, {0, 0, 0, 190});
        ui.circle(x + w - bw + 9, y + 17, 4, colors::accent);
        ui.text(rating, x + w - bw + 16, y + 8, colors::text, 14, true);
    }
    if (action >= 0) registerTouch(x - 4, y - 4, w + 8, h + 8, action, a, b);
}

void App::Impl::drawPosterGrid(const std::vector<MediaItem>& items, int& sel, int& scrollRow, float& scrollAnim,
                               int x0, int y0, int cols, int visibleRows, int cardW, int cardH, int gapX, int gapY,
                               int action, int param) {
    const int total = static_cast<int>(items.size());
    if (total <= 0) {
        scrollRow = 0;
        scrollAnim = 0.0f;
        return;
    }
    sel = std::max(0, std::min(total - 1, sel));
    const int selRow = sel / cols;
    int top = scrollRow;
    if (selRow < top) top = selRow;
    if (selRow >= top + visibleRows) top = selRow - visibleRows + 1;
    const int maxTop = std::max(0, (total + cols - 1) / cols - visibleRows);
    if (top > maxTop) top = maxTop;
    if (top < 0) top = 0;
    scrollRow = top;

    // Glide to the target row. A big jump (new tab, new search) is placed at once.
    const float target = static_cast<float>(top);
    if (std::fabs(scrollAnim - target) > 5.0f) {
        scrollAnim = target;
    } else {
        scrollAnim += (target - scrollAnim) * std::min(1.0f, frameDt * 16.0f);
        if (std::fabs(target - scrollAnim) < 0.01f) scrollAnim = target;
    }

    const int rowH = cardH + gapY;
    const int viewTop = y0 - 6;
    const int viewBottom = kContentBottom;
    SDL_Rect clip{0, viewTop, kScreenW, viewBottom - viewTop};
    SDL_RenderSetClipRect(renderer, &clip);
    const int rowCount = (total + cols - 1) / cols;
    const int firstRow = std::max(0, static_cast<int>(std::floor(scrollAnim)));
    const int lastRow = std::min(rowCount - 1, firstRow + visibleRows + 1);
    for (int row = firstRow; row <= lastRow; ++row) {
        const int y = y0 + static_cast<int>(std::lround((static_cast<float>(row) - scrollAnim) * rowH));
        for (int c = 0; c < cols; ++c) {
            const int i = row * cols + c;
            if (i >= total) break;
            // Cards cut by the content edge (mid-scroll) take no touches.
            const bool fully = y >= y0 - 4 && y + cardH <= viewBottom;
            const int cx = x0 + c * (cardW + gapX);
            drawPosterCard(items[static_cast<size_t>(i)], i == sel, cx, y, cardW, cardH,
                           fully ? action : -1, i, param);
            // Vidiio Anime: Crunchyroll-style cards show the title under the poster.
            if (kAnimeEdition && gapY >= 28) {
                ui.text(fit(cardTitle(items[static_cast<size_t>(i)]), cardW, 16, i == sel), cx, y + cardH + 8,
                        i == sel ? colors::text : SDL_Color{205, 205, 205, 255}, 16, i == sel);
            }
        }
    }
    // Prefetch the next rows so cards are loaded before they scroll into view.
    int pb = 0;
    int pe = 0;
    posterutil::prefetchAhead(lastRow * cols, cols, total, posterutil::kGridPrefetchRows * cols, pb, pe);
    for (int i = pb; i < pe; ++i) posters.request(items[static_cast<size_t>(i)].poster);
    SDL_RenderSetClipRect(renderer, nullptr);
}

void App::Impl::drawChips(const std::vector<std::string>& labels, int active, int y, bool focused, int action,
                          int x0) {
    if (labels.empty()) return;
    const int maxShown = 7;
    const int n = static_cast<int>(labels.size());
    const int clamped = std::max(0, std::min(n - 1, active));
    int first = 0;
    if (n > maxShown) first = std::max(0, std::min(clamped - maxShown / 2, n - maxShown));
    int x = x0;
    int shown = 0;
    for (int i = first; i < n && shown < maxShown; ++i, ++shown) {
        const bool on = (i == clamped);
        const int tw = ui.textWidth(labels[static_cast<size_t>(i)], 16, on);
        const int cw = tw + 30;
        if (focused && on) ui.roundRect(x - 2, y - 2, cw + 4, 36, 18, colors::accent);
        ui.roundRect(x, y, cw, 32, 16, on ? colors::accentSoft : colors::row);
        ui.text(labels[static_cast<size_t>(i)], x + 15, y + 6, on ? colors::accent : SDL_Color{225, 225, 225, 255}, 16,
                on);
        registerTouch(x, y, cw, 32, action, i);
        x += cw + 8;
    }
}

// One-row season selector: "<  Season 1  >" between the details header and the episode list.
// Drawn like the chips; the arrows are touch targets, Left/Right switches when focused.
void App::Impl::drawSeasonSelector(const std::vector<SeasonGroup>& groups, int index, bool focused, int x, int y, int w,
                                   int h, const std::vector<ArcProgress>* arcs) {
    if (groups.size() < 2) return;
    const int n = static_cast<int>(groups.size());
    const int idx = std::max(0, std::min(n - 1, index));
    if (focused) ui.roundRect(x - 2, y - 2, w + 4, h + 4, (h + 4) / 2, colors::accent);
    ui.roundRect(x, y, w, h, h / 2, focused ? colors::accentSoft : colors::row);
    const std::string title = seasonGroupTitle(groups[static_cast<size_t>(idx)]);
    const std::string count = std::to_string(idx + 1) + " / " + std::to_string(n);
    const int aw = 44;
    const int ty = y + (h - 22) / 2;
    ui.text("<", x + aw / 2 - 6, ty, colors::accent, 22, true);
    ui.text(">", x + w - aw / 2 - 6, ty, colors::accent, 22, true);
    ui.textRight(count, x + w - aw - 8, y + (h - 18) / 2, colors::textDim, 15);
    // One Pace arcs: a green tick left of the arc name and a "Finished" tag when every
    // episode of the arc is finished (Vidiio Anime NRO).
    const bool done = arcs && idx < static_cast<int>(arcs->size()) && (*arcs)[static_cast<size_t>(idx)].finished;
    int titleX = x + aw + 8;
    int titleW = w - aw * 2 - 96;
    if (done) {
        const int cy = y + h / 2;
        ui.line(titleX + 1, cy, titleX + 5, cy + 5, 3, colors::good);
        ui.line(titleX + 5, cy + 5, titleX + 13, cy - 6, 3, colors::good);
        titleX += 22;
        titleW -= 22;
        const int countW = ui.textWidth(count, 15, false);
        const int finW = ui.textWidth("Finished", 14, true);
        ui.textRight("Finished", x + w - aw - 8 - countW - 14, y + (h - 18) / 2, colors::good, 14, true);
        titleW -= finW + 14;
    }
    ui.text(fit(title, titleW, 18, true), titleX, y + (h - 22) / 2, colors::text, 18, true);
    registerTouch(x, y, aw, h, TA_DetailSeason, -1);
    registerTouch(x + w - aw, y, aw, h, TA_DetailSeason, 1);
}

// ---------------------------------------------------------------------------
// Screens
// ---------------------------------------------------------------------------

void App::Impl::render() {
    // Measure the time between render passes (including present and the loop delay) and log
    // one summary line every 5 s, so smoothness on the console can be read from the log.
    const Uint32 frameTick = SDL_GetTicks();
    if (lastFrameTick != 0) {
        frameStats.addFrame(static_cast<double>(frameTick - lastFrameTick));
        if (frameStats.due()) applog::info("ui", frameStats.takeReport(screenName(screen)));
    }
    lastFrameTick = frameTick;
    posters.poll();
    touchTargets.clear();
    if (screen == Screen::Player) {
        renderPlayer();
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
        case Screen::Favorites: renderFavorites(); break;
        case Screen::Guide:
            if (kAnimeEdition) renderGuide();
            break;
        default: break;
    }
    if (hudNoticeTimer > 0.0f && !hudNotice.empty()) {
        const std::string notice = fit(hudNotice, 1000, 20, true);
        const int w = ui.textWidth(notice, 20, true) + 44;
        const int x = (kScreenW - w) / 2;
        ui.roundRect(x, 560, w, 40, 10, withAlpha(colors::menu, 245));
        ui.rect(x, 560, 4, 40, colors::accent);
        ui.text(notice, x + 22, 568, colors::text, 20, true);
    }
    if (screen != Screen::Boot) drawNavBar();
    if (oskOpen) renderOsk();
    // Soft fade-in after a screen change: hides the hard cut without a black flash.
    if (screenFade > 0.0f && screen != Screen::Boot) {
        ui.rect(0, 0, kScreenW, kScreenH,
                withAlpha(colors::bg, static_cast<int>(screenFade * screenFade * 230.0f)));
    }
}

// Vidiio Anime: decode the embedded One Piece emblem once for the boot screen and the Home
// header. The main NRO has no anime emblem bytes and returns at once.
void App::Impl::loadAnimeLogo() {
    if (!kAnimeEdition || !renderer) return;
    size_t size = 0;
    const unsigned char* jpeg = vidiio::animeLogoJpeg(size);
    if (!jpeg || size == 0) {
        applog::warn("ui", "anime logo: no embedded emblem bytes");
        return;
    }
    const int bootRadius = static_cast<int>(kBootLogoSize * vidiio::kAnimeLogoCorner + 0.5f);
    const int homeRadius = static_cast<int>(kHomeLogoSize * vidiio::kAnimeLogoCorner + 0.5f);
    animeLogoBoot = makeImageTexture(renderer, jpeg, size, kBootLogoSize, kBootLogoSize, bootRadius);
    animeLogoHome = makeImageTexture(renderer, jpeg, size, kHomeLogoSize, kHomeLogoSize, homeRadius);
    if (animeLogoBoot && animeLogoHome) {
        applog::info("ui", "anime logo ready: " + std::to_string(size) + " bytes, boot " +
                               std::to_string(kBootLogoSize) + " px, header " + std::to_string(kHomeLogoSize) +
                               " px");
    } else {
        applog::warn("ui", std::string("anime logo texture failed: ") + SDL_GetError());
    }
}

void App::Impl::renderBoot() {
    // Theme colour bands at the top and bottom of the boot screen.
    ui.gradient(0, 0, kScreenW, 6, colors::accent, colors::accent2);
    ui.gradient(0, kScreenH - 6, kScreenW, 6, colors::accent2, colors::accent, true);
    if (kAnimeEdition && animeLogoBoot) {
        // Vidiio Anime: the One Piece emblem replaces the plain text logo.
        const int lx = (kScreenW - kBootLogoSize) / 2, ly = 124;
        const int radius = static_cast<int>(kBootLogoSize * vidiio::kAnimeLogoCorner + 0.5f);
        // Two-colour rim: accent2 outside, accent inside, then the emblem.
        ui.roundRect(lx - kLogoRim - 3, ly - kLogoRim - 3, kBootLogoSize + 2 * kLogoRim + 6,
                     kBootLogoSize + 2 * kLogoRim + 6, radius + kLogoRim + 3, colors::accent2);
        ui.roundRect(lx - kLogoRim, ly - kLogoRim, kBootLogoSize + 2 * kLogoRim, kBootLogoSize + 2 * kLogoRim,
                     radius + kLogoRim, colors::accent);
        SDL_Rect dst{lx, ly, kBootLogoSize, kBootLogoSize};
        SDL_RenderCopy(renderer, animeLogoBoot, nullptr, &dst);
        ui.textCenter(kBootTagline, kScreenW / 2, 366, colors::textDim, 24);
    } else {
        ui.textCenter(kAppName, kScreenW / 2, 250, colors::accent, 64, true);
        ui.textCenter(kBootTagline, kScreenW / 2, 356, colors::textDim, 24);
    }
    if (appletMode) {
        ui.textCenter("Applet mode: no sound and slow video.", kScreenW / 2, 418, colors::warn, 22, true);
        ui.textCenter("Quit, then hold R on a game to open Home Menu in full mode.", kScreenW / 2, 450,
                      colors::textDim, 20);
    }
    drawHint("Plus Quit");
}

void App::Impl::renderHome() {
    drawHeader("", true);
    std::vector<int> avail;
    for (int k = 0; k < 6; ++k) {
        if (homeShelfAvailable(k)) avail.push_back(k);
    }
    if (avail.empty()) {
        // No shelf is ready yet: a skeleton banner and rail fill the page while it loads.
        const int heroH = kAnimeEdition ? 300 : 238;
        const int top = kHeaderH + 8;
        drawLoadingCard(28, top, kScreenW - 56, heroH, 0.0f);
        drawLoadingBar(kScreenW / 2, top + heroH + 8);
        const int railY = top + heroH + 26;
        for (int c = 0; c < 8; ++c) {
            drawLoadingCard(28 + c * (134 + 14), railY, 134, 201, static_cast<float>(c) * 0.06f);
        }
        drawHint("A/X Search   LB/RB Sections   Minus Favorite   Plus Quit");
        return;
    }
    if (std::find(avail.begin(), avail.end(), homeRowKind) == avail.end() && homeRowKind != 0) {
        homeRowKind = avail.front();
    }
#ifdef VIDIIO_ANIME_EDITION
    static const char* kShelfTitle[6] = {"Featured", "Continue Watching", "Trending Anime", "Popular Anime",
                                         "One Pace", "My List"};
#else
    static const char* kShelfTitle[6] = {"Featured", "Continue Watching", "Popular Movies", "Popular TV Shows",
                                         "Trending Anime", "My List"};
#endif
    // Vidiio Anime: a taller Crunchyroll-style featured banner (300 px) on the anime Home.
    auto shelfH = [](int k) {
        if (kAnimeEdition) return k == 0 ? 300 : (k == 1 ? 200 : 268);
        return k == 0 ? 238 : (k == 1 ? 200 : 262);
    };
    const int gap = 10;
    const int viewTop = kHeaderH;
    const int viewH = kContentBottom - viewTop;
    int selTop = 0;
    int totalH = 0;
    for (int k : avail) {
        if (k == homeRowKind) selTop = totalH;
        totalH += shelfH(k) + gap;
    }
    if (totalH > 0) totalH -= gap;
    const int selH = shelfH(homeRowKind);
    int viewY = 0;
    if (selTop + selH > viewH) viewY = selTop + selH - viewH;
    viewY = std::max(0, std::min(viewY, std::max(0, totalH - viewH)));
    homeViewTargetY = static_cast<float>(viewY);  // update() eases homeViewY toward this

    // Clip the shelves to the content area so a scrolling row never covers the header or nav bar.
    SDL_Rect clip{0, viewTop, kScreenW, viewH};
    SDL_RenderSetClipRect(renderer, &clip);
    // Draw at the eased offset so a shelf change glides instead of jumping.
    const int animY = static_cast<int>(std::lround(homeViewY));
    const int viewBottom = viewTop + viewH;
    auto fullyVisible = [&](int cy, int ch) { return cy >= viewTop && cy + ch <= viewBottom; };
    auto intersects = [&](int cy, int ch) { return cy + ch > viewTop && cy < viewBottom; };
    int sy = 0;
    for (int k : avail) {
        const int y = viewTop + sy - animY;
        const int h = shelfH(k);
        if (!intersects(y, h)) {
            sy += h + gap;
            continue;
        }
        const std::vector<MediaItem> items = homeShelfItems(k);
        const int count = static_cast<int>(items.size());
        if (k == 0) {
            if (count > 0) {
                const int hs = std::max(0, std::min(count - 1, homeSel[0]));
                renderHero(items[static_cast<size_t>(hs)], k == homeRowKind, 28, y, kScreenW - 56, h, count, hs,
                           fullyVisible(y, h));
                // Prefetch the next featured banners so changing slides shows them at once.
                for (int d = 1; d <= 2 && d < count; ++d) {
                    posters.request(items[static_cast<size_t>((hs + d) % count)].poster);
                }
                if (count > 2) posters.request(items[static_cast<size_t>((hs + count - 1) % count)].poster);
            }
        } else {
            const bool isCont = (k == 1);
            const int cardW = isCont ? 232 : 134;
            const int cardH = isCont ? 131 : 201;
            const int cgap = 14;
            const int railY = y + 32;
            const int maxCards = isCont ? 5 : 8;
            // A small accent-to-accent2 bar marks each rail heading (in both NROs).
            ui.gradient(28, y + 6, 4, 18, colors::accent, colors::accent2, false);
            ui.text(kShelfTitle[k], 40, y + 2, colors::text, kAnimeEdition ? 21 : 20, true);
            const int sel = count > 0 ? std::max(0, std::min(count - 1, homeSel[k])) : -1;
            const int scroll = std::max(0, std::min(homeScroll[k], std::max(0, count - maxCards)));
            if (count > maxCards) {
                ui.textRight(std::to_string(sel + 1) + " / " + std::to_string(count), kScreenW - 28, y + 4,
                             colors::textDim, 15);
            }
            // Glide the rail toward the target card: draw one extra card on each side while the
            // eased offset catches up, so a card slides in from the right (or out to the left).
            const float step = static_cast<float>(cardW + cgap);
            float& animScroll = homeScrollAnim[k];
            const float targetScroll = static_cast<float>(scroll);
            if (std::fabs(animScroll - targetScroll) > 2.0f) {
                animScroll = targetScroll;
            } else {
                animScroll += (targetScroll - animScroll) * std::min(1.0f, frameDt * 16.0f);
                if (std::fabs(targetScroll - animScroll) < 0.01f) animScroll = targetScroll;
            }
            const int shift = static_cast<int>(std::lround((animScroll - targetScroll) * step));
            if (isCont) {
                const std::vector<ProgressEntry> recent = continueEntries();
                if (intersects(railY, cardH)) {
                    for (int c = -1; c <= maxCards; ++c) {
                        const int i = scroll + c;
                        if (i < 0 || i >= count || i >= static_cast<int>(recent.size())) continue;
                        const int cx = 28 + c * (cardW + cgap) - shift;
                        if (cx + cardW <= 0 || cx >= kScreenW) continue;
                        renderContinueCard(recent[static_cast<size_t>(i)], i == sel && k == homeRowKind, cx,
                                           railY, cardW, cardH, i, fullyVisible(railY, cardH));
                    }
                    // Prefetch a few posters ahead on the rail.
                    int pb = 0;
                    int pe = 0;
                    posterutil::prefetchAhead(scroll, maxCards, count, posterutil::kRailPrefetch, pb, pe);
                    for (int i = pb; i < pe && i < static_cast<int>(recent.size()); ++i) {
                        posters.request(continuePoster(recent[static_cast<size_t>(i)]));
                    }
                }
            } else {
                for (int c = -1; c <= maxCards; ++c) {
                    const int i = scroll + c;
                    if (i < 0 || i >= count) continue;
                    const int cx = 28 + c * (cardW + cgap) - shift;
                    if (cx + cardW <= 0 || cx >= kScreenW) continue;
                    if (!intersects(railY - 4, cardH + 8)) continue;
                    if (!fullyVisible(railY, cardH)) {
                        // Partly visible card at the content edge (or mid-scroll): draw it
                        // without a touch target.
                        ui.roundRect(cx, railY, cardW, cardH, 14, colors::panel);
                        if (!posters.draw(items[static_cast<size_t>(i)].poster, cx, railY, cardW, cardH)) {
                            if (!items[static_cast<size_t>(i)].poster.empty()) {
                                drawLoadingCard(cx, railY, cardW, cardH);
                            }
                        }
                        if (i == sel && k == homeRowKind) ui.roundRect(cx - 4, railY - 4, cardW + 8, cardH + 8, 18, colors::accent);
                    } else {
                        drawPosterCard(items[static_cast<size_t>(i)], i == sel && k == homeRowKind, cx, railY,
                                       cardW, cardH, TA_HomeCard, i, k);
                    }
                    if (kAnimeEdition) {
                        // Vidiio Anime: Crunchyroll-style rails show the title under each poster.
                        const bool on = i == sel && k == homeRowKind;
                        ui.text(fit(cardTitle(items[static_cast<size_t>(i)]), cardW, 15, on), cx, railY + cardH + 6,
                                on ? colors::text : SDL_Color{205, 205, 205, 255}, 15, on);
                    }
                }
                // Prefetch a few posters ahead on the rail so they are ready before they scroll in.
                int pb = 0;
                int pe = 0;
                posterutil::prefetchAhead(scroll, maxCards, count, posterutil::kRailPrefetch, pb, pe);
                for (int i = pb; i < pe; ++i) posters.request(items[static_cast<size_t>(i)].poster);
            }
        }
        sy += h + gap;
    }
    SDL_RenderSetClipRect(renderer, nullptr);
    if (homeRowKind == 1) {
        drawHint("A Play   Y Remove   Left/Right Browse   Up/Down Shelf   X Search   Minus Favorite");
    } else if (homeRowKind == 0) {
        drawHint(kAnimeEdition ? "Left/Right Featured   Up/Down Shelf   A Start Watching   Minus Favorite   X Search"
                               : "Left/Right Featured   Up/Down Shelf   A Open   Minus Favorite   X Search");
    } else {
        drawHint("A Open   Minus Favorite   Left/Right Browse   Up/Down Shelf   LB/RB Sections   X Search");
    }
}

void App::Impl::renderHero(const MediaItem& it, bool selected, int x, int y, int w, int h, int dots, int activeDot,
                           bool touchable) {
    if (kAnimeEdition) {
        // Vidiio Anime: Crunchyroll-style featured banner: category tag, big title, meta
        // line, one description line and a "Start Watching" pill in the theme accent.
        if (selected) ui.roundRect(x - 4, y - 4, w + 8, h + 8, 22, colors::accent);
        ui.roundRect(x, y, w, h, 18, colors::menu);
        if (!posters.draw(it.poster, x, y, w, h, true)) {
            if (!it.poster.empty()) drawLoadingCard(x, y, w, h);
        }
        // A soft accent glow at the top and a dark fade at the bottom: the banner keeps its
        // colours while the text stays easy to read.
        ui.gradient(x + 1, y + 1, w - 2, 46, withAlpha(colors::accent, 80), withAlpha(colors::accent, 0), false);
        ui.gradient(x + 1, y + h - 216, w - 2, 214, {0, 0, 0, 0}, {0, 0, 0, 205}, false);
        const bool onePace = isOnePaceId(it.id);
        const std::string tag = onePace ? "ONE PACE" : "ANIME";
        const int tagW = ui.textWidth(tag, 14, true) + 22;
        ui.gradientRoundRect(x + 28, y + h - 196, tagW, 26, 13, colors::accent, colors::accent2);
        ui.text(tag, x + 39, y + h - 191, colors::onAccent, 14, true);
        ui.text(fit(it.name, w - 200, 42, true), x + 28, y + h - 162, colors::text, 42, true);
        std::string meta = onePace ? "One Pace" : "Anime series";
        if (!it.releaseInfo.empty()) meta += "  ·  " + it.releaseInfo;
        if (!it.imdbRating.empty()) meta += "  ·  " + it.imdbRating;
        ui.text(fit(meta, w - 200, 17, true), x + 28, y + h - 110, colors::accent2, 17, true);
        if (!it.description.empty()) {
            ui.paragraph(it.description, x + 28, y + h - 84, w - 280, SDL_Color{225, 225, 225, 255}, 16, 1);
        }
        // "Start Watching" pill: same action as opening the featured title (A).
        const int bw = 232, bh = 44, bx = x + 28, by = y + h - 52;
        ui.gradientRoundRect(bx, by, bw, bh, bh / 2, colors::accent, colors::accent2);
        drawPlayTriangle(ui, bx + 22, by + 12, 10, 20, colors::onAccent);
        ui.text("Start Watching", bx + 44, by + 11, colors::onAccent, 19, true);
        if (touchable) registerTouch(x - 4, y - 4, w + 8, h + 8, TA_HomeCard, activeDot, 0);
        if (touchable) registerTouch(bx, by, bw, bh, TA_HomeCard, activeDot, 0);
        // Pagination dots on the top right of the banner (on top of the banner touch target).
        for (int d = 0; d < dots; ++d) {
            const int cx = x + w - 30 - (dots - 1 - d) * 20;
            const int cy = y + 24;
            ui.circle(cx, cy, 7, {0, 0, 0, 150});
            ui.circle(cx, cy, d == activeDot ? 5 : 3, d == activeDot ? colors::accent : SDL_Color{215, 215, 215, 220});
            if (touchable && d != activeDot) registerTouch(cx - 12, cy - 14, 24, 28, TA_HomeCard, d, 0);
        }
        return;
    }
    if (selected) ui.roundRect(x - 4, y - 4, w + 8, h + 8, 20, colors::accent);
    ui.roundRect(x, y, w, h, 16, colors::menu);
    if (!posters.draw(it.poster, x, y, w, h, true)) {
        if (!it.poster.empty()) drawLoadingCard(x, y, w, h);
    }
    ui.gradient(x + 2, y + 2, w - 4, 70, withAlpha(colors::accent, 70), withAlpha(colors::accent, 0), false);
    ui.gradient(x + 2, y + h - 126, w - 4, 124, {0, 0, 0, 0}, {0, 0, 0, 185}, false);
    std::string meta = isOnePaceId(it.id) ? "One Pace"
                     : (it.type == "anime" ? "Anime" : (it.type == "series" ? "TV Show" : "Movie"));
    if (!it.releaseInfo.empty()) meta += "  ·  " + it.releaseInfo;
    if (!it.imdbRating.empty()) meta += "  ·  IMDb " + it.imdbRating;
    ui.text(fit(meta, w - 160, 16, true), x + 28, y + h - 110, colors::accent2, 16, true);
    ui.text(fit(it.name, w - 160, 32, true), x + 28, y + h - 90, colors::text, 32, true);
    if (!it.description.empty()) {
        ui.paragraph(it.description, x + 28, y + h - 48, w - 180, SDL_Color{220, 220, 220, 255}, 16, 1);
    }
    for (int d = 0; d < dots; ++d) {
        const int cx = x + w - 30 - (dots - 1 - d) * 20;
        const int cy = y + h - 24;
        ui.circle(cx, cy, d == activeDot ? 6 : 4, d == activeDot ? colors::accent : SDL_Color{210, 210, 210, 190});
        if (touchable && d != activeDot) registerTouch(cx - 12, cy - 14, 24, 28, TA_HomeCard, d, 0);
    }
    if (touchable) registerTouch(x - 4, y - 4, w + 8, h + 8, TA_HomeCard, activeDot, 0);
}

// Poster URL for a Continue Watching entry: from My List, the One Pace catalogue, or the
// loaded browse lists. Shared by the card drawing and the rail prefetch.
std::string App::Impl::continuePoster(const ProgressEntry& e) {
    std::string id = e.key;
    std::string seriesId;
    int season = 0, episode = 0;
    if (parseEpisodeKey(e.key, seriesId, season, episode)) id = seriesId;
    std::string poster;
    if (const FavoriteEntry* f = favorites.get(id)) poster = f->poster;
    // Vidiio Anime: One Pace titles take their poster from the One Pace catalogue.
    if (poster.empty() && kAnimeEdition && isOnePaceId(id)) {
        std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
        if (pc) {
            std::lock_guard<std::mutex> lk(pc->m);
            for (const OnePaceTitle& t : pc->items) {
                if (t.item.id == id) {
                    poster = t.item.poster;
                    break;
                }
            }
        }
    }
    for (int kind = 0; kind < 2 && poster.empty(); ++kind) {
        const int tabs = kind == 0 ? kMovieTabCount : kSeriesTabCount;
        for (int t = 0; t < tabs && poster.empty(); ++t) {
            std::shared_ptr<BrowseState> st = browseStates[kind][t];
            if (!st) continue;
            std::lock_guard<std::mutex> lk(st->m);
            for (const MediaItem& it : st->items) {
                if (it.id == id) {
                    poster = it.poster;
                    break;
                }
            }
        }
    }
    return poster;
}

void App::Impl::renderContinueCard(const ProgressEntry& e, bool selected, int x, int y, int w, int h, int index,
                                   bool touchable) {
    if (selected) ui.roundRect(x - 3, y - 3, w + 6, h + 6, 16, colors::accent);
    ui.roundRect(x, y, w, h, 12, colors::row);
    std::string seriesId;
    int season = 0, episode = 0;
    parseEpisodeKey(e.key, seriesId, season, episode);
    const std::string poster = continuePoster(e);
    if (!poster.empty() && posters.draw(poster, x, y, w, h, true)) {
        ui.rect(x + 1, y + 1, w - 2, h - 2, {0, 0, 0, 70});
    } else {
        if (!poster.empty()) drawLoadingCard(x, y, w, h);
        ui.textCenter(fit(e.title.empty() ? e.key : e.title, w - 20, 18, true), x + w / 2, y + 30, colors::text,
                      18, true);
    }
    ui.rect(x + 1, y + h - 44, w - 2, 43, {0, 0, 0, 165});
    std::string title = e.title.empty() ? e.key : e.title;
    if (season > 0) title += "  " + upnext::seasonEpisodeCode(season, episode);
    ui.text(fit(title, w - 24, 16, true), x + 10, y + h - 33, colors::text, 16, true);
    double frac = e.durationSec > 0.0 ? e.positionSec / e.durationSec : 0.0;
    frac = std::max(0.0, std::min(1.0, frac));
    ui.rect(x + 1, y + h - 5, w - 2, 4, {62, 62, 62, 255});
    const int fillW = static_cast<int>((w - 2) * frac);
    if (fillW > 0) ui.gradient(x + 1, y + h - 5, fillW, 4, colors::accent, colors::accent2);
    const std::string pct = std::to_string(static_cast<int>(frac * 100.0 + 0.5)) + "%";
    const int pw = ui.textWidth(pct, 14, true) + 18;
    ui.roundRect(x + 8, y + 8, pw, 22, 8, {0, 0, 0, 190});
    ui.text(pct, x + 17, y + 11, colors::text, 14, true);
    ui.circle(x + w / 2, y + h / 2 - 6, 22, {0, 0, 0, 150});
    ui.circle(x + w / 2, y + h / 2 - 6, 18, {255, 255, 255, 235});
    drawPlayTriangle(ui, x + w / 2 - 6, y + h / 2 - 16, 13, 20, colors::accent);
    ui.circle(x + w - 22, y + 20, 13, {0, 0, 0, 175});
    ui.line(x + w - 28, y + 14, x + w - 16, y + 26, 2, colors::text);
    ui.line(x + w - 28, y + 26, x + w - 16, y + 14, 2, colors::text);
    if (touchable) {
        registerTouch(x, y, w, h, TA_HomeCard, 1, index);
        registerTouch(x + w - 40, y + 4, 36, 34, TA_RemoveProgress, index);
    }
}

void App::Impl::renderBrowse(int kind) {
    drawHeader(kind == 0 ? "Movies" : "TV Shows", false);
    const BrowseTab* tabs = kind == 0 ? kMovieTabs : kSeriesTabs;
    const int tabCount = kind == 0 ? kMovieTabCount : kSeriesTabCount;
    std::vector<std::string> labels;
    labels.reserve(static_cast<size_t>(tabCount));
    for (int i = 0; i < tabCount; ++i) labels.push_back(tabs[i].label);
    const int tab = std::max(0, std::min(tabCount - 1, browseTab[kind]));
    drawChips(labels, tab, 76, browseChipFocus[kind], TA_BrowseTab);
    const std::string listHint = "Left/Right Category   LB/RB Sections   X Search   Plus Quit";

    const int kCardW = 150, kGapX = 18;
    const int kCardH = kAnimeEdition ? 200 : 225;  // Vidiio Anime: room for the title under the poster
    const int kGapY = kAnimeEdition ? 42 : 14;
    const int x0 = (kScreenW - (kGridCols * kCardW + (kGridCols - 1) * kGapX)) / 2;
    std::shared_ptr<BrowseState> st = browseStates[kind][tab];
    bool listLoading = !st;
    std::unique_lock<std::mutex> lk;
    if (st) {
        lk = std::unique_lock<std::mutex>(st->m);
        listLoading = st->loading;
    }
    if (listLoading) {
        // Poster skeletons in the theme colours while the catalogue loads.
        drawSkeletonGrid(x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, kAnimeEdition);
        drawLoadingBar(kScreenW / 2, 112);
        drawHint(listHint);
        return;
    }
    if (!st->error.empty()) {
        ui.textCenter(fit(st->error, 1000, 24, false), kScreenW / 2, 310, colors::warn, 24);
        ui.textCenter("Press A to try again", kScreenW / 2, 354, colors::textDim, 20);
        drawHint("A Retry   Left/Right Category   B Back   X Search");
        return;
    }
    if (st->items.empty()) {
        ui.textCenter("Nothing here.", kScreenW / 2, 330, colors::textDim, 26);
        drawHint(listHint);
        return;
    }
    const std::vector<MediaItem> items = st->items;
    lk.unlock();
    int sel = browseSel[kind];
    int scroll = browseScroll[kind];
    float anim = browseScrollAnim[kind];
    drawPosterGrid(items, sel, scroll, anim, x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, TA_BrowseCard, 0);
    browseSel[kind] = sel;
    browseScroll[kind] = scroll;
    browseScrollAnim[kind] = anim;
    drawHint("A Open   Minus Favorite   Left/Right Move   Up/Down Row/Filter   LB/RB Sections   X Search");
}

void App::Impl::renderAnime() {
    drawHeader("Anime", false);
    const int tab = std::max(0, std::min(kAnimeTabCount - 1, animeTab));
    const bool onePace = kAnimeTabs[tab].onePace;
    const bool namiTab = kAnimeTabs[tab].namiIndex >= 0;
    // Vidiio Anime: the "Watch Guide" button opens the One Piece watch guide (touch, or Y).
    const std::string guideHint = kAnimeEdition ? "Y Guide   " : "";
    if (kAnimeEdition) {
        const int gw = 156, gx = kScreenW - 28 - gw, gy = 76, gh = 32;
        ui.roundRect(gx, gy, gw, gh, 16, colors::panelHi);
        ui.gradientRoundRect(gx, gy, 5, gh, 2, colors::accent, colors::accent2, false);
        ui.textCenter("Watch Guide", gx + gw / 2 + 2, gy + 6, colors::text, 16, true);
        registerTouch(gx, gy, gw, gh, TA_OpenGuide);
    }
    if (namiTab && !namiAddonEnabled()) {
        ui.textCenter("The Nami Catalogs add-on is off.", kScreenW / 2, 310, colors::warn, 26);
        ui.textCenter("Turn it on in Library > Add-ons to browse anime.", kScreenW / 2, 354, colors::textDim, 20);
        drawHint(guideHint + "LB/RB Sections   Plus Quit");
        return;
    }
    if (!onePace && !namiTab && !anilistAddonEnabled()) {
        ui.textCenter("The AniList add-on is off.", kScreenW / 2, 310, colors::warn, 26);
        ui.textCenter("Turn it on in Library > Add-ons to browse anime.", kScreenW / 2, 354, colors::textDim, 20);
        drawHint(guideHint + "LB/RB Sections   Plus Quit");
        return;
    }
    std::vector<std::string> labels;
    labels.reserve(static_cast<size_t>(kAnimeTabCount));
    for (int i = 0; i < kAnimeTabCount; ++i) labels.push_back(animeTabLabel(i));
    drawChips(labels, tab, 76, animeChipFocus, TA_AnimeTab);
    const std::string listHint = guideHint + "Left/Right Category   LB/RB Sections   X Search   Plus Quit";

    if (onePace) {
        // One Pace section: titles of the two bundled One Pace addons.
        std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
        const int kCardW = 150, kGapX = 18;
        const int kCardH = kAnimeEdition ? 200 : 225;  // Vidiio Anime: room for the title under the poster
        const int kGapY = kAnimeEdition ? 42 : 14;
        const int x0 = (kScreenW - (kGridCols * kCardW + (kGridCols - 1) * kGapX)) / 2;
        if (!pc) {
            drawSkeletonGrid(x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, kAnimeEdition);
            drawLoadingBar(kScreenW / 2, 112);
            drawHint(listHint);
            return;
        }
        std::vector<MediaItem> items;
        {
            std::lock_guard<std::mutex> lk(pc->m);
            if (pc->loading) {
                drawSkeletonGrid(x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, kAnimeEdition);
                drawLoadingBar(kScreenW / 2, 112);
                drawHint(listHint);
                return;
            }
            if (!pc->error.empty()) {
                ui.textCenter(fit(pc->error, 1000, 24, false), kScreenW / 2, 310, colors::warn, 24);
                ui.textCenter("Press A to try again", kScreenW / 2, 354, colors::textDim, 20);
                drawHint(guideHint + "A Retry   Left/Right Category   B Back   X Search");
                return;
            }
            if (pc->items.empty()) {
                ui.textCenter("Nothing here.", kScreenW / 2, 330, colors::textDim, 26);
                drawHint(listHint);
                return;
            }
            items.reserve(pc->items.size());
            for (const OnePaceTitle& t : pc->items) items.push_back(t.item);
        }
        int sel = animeSel;
        int scroll = animeScroll;
        float anim = animeScrollAnim;
        drawPosterGrid(items, sel, scroll, anim, x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, TA_AnimeCard, 0);
        animeSel = sel;
        animeScroll = scroll;
        animeScrollAnim = anim;
        drawHint(guideHint + "A Open   Left/Right Move   Up/Down Row/Filter   LB/RB Sections   X Search");
        return;
    }

    const int kCardW = 150, kGapX = 18;
    const int kCardH = kAnimeEdition ? 200 : 225;  // Vidiio Anime: room for the title under the poster
    const int kGapY = kAnimeEdition ? 42 : 14;
    const int x0 = (kScreenW - (kGridCols * kCardW + (kGridCols - 1) * kGapX)) / 2;
    std::shared_ptr<AnimeState> st = animeStates[tab];
    bool animeLoading = !st;
    std::unique_lock<std::mutex> lk;
    if (st) {
        lk = std::unique_lock<std::mutex>(st->m);
        animeLoading = st->loading;
    }
    if (animeLoading) {
        drawSkeletonGrid(x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, kAnimeEdition);
        drawLoadingBar(kScreenW / 2, 112);
        drawHint(listHint);
        return;
    }
    if (!st->error.empty()) {
        ui.textCenter(fit(st->error, 1000, 24, false), kScreenW / 2, 310, colors::warn, 24);
        ui.textCenter("Press A to try again", kScreenW / 2, 354, colors::textDim, 20);
        drawHint(guideHint + "A Retry   Left/Right Category   B Back   X Search");
        return;
    }
    if (st->items.empty()) {
        ui.textCenter("Nothing here.", kScreenW / 2, 330, colors::textDim, 26);
        drawHint(listHint);
        return;
    }
    std::vector<MediaItem> items;
    items.reserve(st->items.size());
    for (const AnimeItem& a : st->items) items.push_back(animeAsRow(a));
    lk.unlock();
    int sel = animeSel;
    int scroll = animeScroll;
    float anim = animeScrollAnim;
    drawPosterGrid(items, sel, scroll, anim, x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, TA_AnimeCard, 0);
    animeSel = sel;
    animeScroll = scroll;
    animeScrollAnim = anim;
    drawHint(guideHint + "A Open   Left/Right Move   Up/Down Row/Filter   LB/RB Sections   X Search");
}

// Vidiio Anime: fetch the One Pace metas for the Watch Guide: one for every One Pace title
// that has finished episodes in the store (the main One Pace title first). Their arc lists
// give the merged finished / in progress marks and the title the guide opens for an arc.
// Titles whose meta is already loaded are not fetched again; a missing or failed title is
// retried the next time the guide opens.
void App::Impl::startGuidePace() {
    // Title ids with finished episodes, main One Pace first (ties in the merged marks go
    // to the earlier title).
    auto rank = [](const std::string& id) {
        if (id == "pp_onepace") return 0;
        if (id == "pp_onepacee") return 1;
        return 2;
    };
    std::vector<std::string> ids;
    for (const std::string& key : finishedEpisodes.keys()) {
        if (!isOnePaceEpisodeKey(key)) continue;
        const std::string id = key.substr(0, key.find(':'));
        if (id.empty() || std::find(ids.begin(), ids.end(), id) != ids.end()) continue;
        ids.push_back(id);
    }
    if (ids.empty()) {
        guidePace.reset();  // nothing finished in any One Pace title: no marks to show
        return;
    }
    std::stable_sort(ids.begin(), ids.end(),
                     [&rank](const std::string& a, const std::string& b) { return rank(a) < rank(b); });
    if (ids.size() > 16) ids.resize(16);  // there are only a few bundled One Pace titles
    if (guidePace) {
        bool wait = false;
        {
            std::lock_guard<std::mutex> lk(guidePace->m);
            bool covers = true;
            for (const std::string& id : ids) {
                if (std::find(guidePace->ids.begin(), guidePace->ids.end(), id) == guidePace->ids.end()) {
                    covers = false;
                    break;
                }
            }
            if (covers && !guidePace->done) {
                wait = true;  // a fetch that covers every wanted title is still running
            } else if (guidePace->done) {
                wait = true;
                for (const std::string& id : ids) {
                    bool loaded = false;
                    for (const GuidePaceTitle& t : guidePace->titles) {
                        if (t.seriesId == id) {
                            loaded = true;
                            break;
                        }
                    }
                    if (!loaded) {
                        wait = false;  // retry the missing (or failed) title
                        break;
                    }
                }
            }
        }
        if (wait) return;
    }
    std::shared_ptr<GuidePaceState> state = std::make_shared<GuidePaceState>();
    state->ids = ids;
    guidePace = state;
    launch([this, state, ids]() {
        std::vector<GuidePaceTitle> titles;
        for (const std::string& id : ids) {
            const std::string base = onePaceBaseUrlFor(id);
            OnePaceMeta meta = fetchOnePaceMeta(http, base, id);
            if ((!meta.valid || meta.episodes.empty()) && !base.empty()) {
                // The other bundled One Pace source may serve this title.
                for (const OnePaceSource& s : onePaceSources()) {
                    if (s.baseUrl.empty() || s.baseUrl == base) continue;
                    OnePaceMeta other = fetchOnePaceMeta(http, s.baseUrl, id);
                    if (other.valid && !other.episodes.empty()) {
                        meta = std::move(other);
                        break;
                    }
                }
            }
            if (!meta.valid || meta.episodes.empty()) {
                applog::warn("guide", "arc progress: could not load the One Pace meta (" + id + ")");
                continue;
            }
            GuidePaceTitle t;
            t.seriesId = id;
            t.name = meta.name;
            t.episodes = std::move(meta.episodes);
            t.seasonNames = std::move(meta.seasonNames);
            applog::info("guide", "arc progress: One Pace meta " + id + ": " +
                                      std::to_string(t.episodes.size()) + " episodes, " +
                                      std::to_string(t.seasonNames.size()) + " arcs");
            titles.push_back(std::move(t));
        }
        std::lock_guard<std::mutex> lk(state->m);
        state->titles = std::move(titles);
        state->done = true;
    });
}

// Vidiio Anime: merged finished / in progress mark of every guide arc, from the finished
// episode store and the metas fetched by startGuidePace. Each arc keeps the One Pace title
// that has its progress, so the guide opens that title for the arc.
void App::Impl::refreshGuideStates() {
    guideMarks.clear();
    std::shared_ptr<GuidePaceState> gs = guidePace;
    if (!gs) {
        guideStatesDirty = false;
        return;
    }
    std::vector<GuidePaceTitle> titles;
    bool done = false;
    {
        std::lock_guard<std::mutex> lk(gs->m);
        done = gs->done;
        if (done) titles = gs->titles;
    }
    if (done && !titles.empty()) {
        std::vector<WatchGuideTitle> list;
        list.reserve(titles.size());
        for (const GuidePaceTitle& t : titles) {
            WatchGuideTitle wt;
            wt.id = t.seriesId;
            wt.arcs = arcProgressFor(t.seriesId, t.episodes, t.seasonNames, finishedEpisodes);
            list.push_back(std::move(wt));
        }
        guideMarks = watchGuideMarks(list);
    }
    guideStatesDirty = !done;  // still loading: compute again on the next draw
}

// Vidiio Anime: A on a guide arc. Arcs One Pace covers (One Pace, or One Pace in progress)
// open the One Pace title that has the viewer's progress for the arc (the main One Pace
// title when no title has progress there), with the arc as the selected season. Arcs One
// Pace has not covered yet only show a short notice.
void App::Impl::guideOpenArc(int index) {
    if (!kAnimeEdition) return;
    const std::vector<WatchGuideArc>& list = watchGuideArcs();
    if (index < 0 || index >= static_cast<int>(list.size())) return;
    const WatchGuideArc& arc = list[static_cast<size_t>(index)];
    if (arc.onePace == OnePaceCoverage::NotCovered) {
        hudNotice = arc.name + " is not in One Pace yet.";
        hudNoticeTimer = 3.5f;
        return;
    }
    if (guideStatesDirty) refreshGuideStates();
    // The title with progress for this arc (merged marks), else the main One Pace title.
    std::string id;
    if (index < static_cast<int>(guideMarks.size())) id = guideMarks[static_cast<size_t>(index)].titleId;
    OnePaceTitle title;
    bool found = false;
    std::shared_ptr<OnePaceCatalogState> pc = onePaceCatalog;
    if (id.empty()) {
        // No title has progress for the arc: use the main One Pace title ("One Pace" from
        // Source One, or Source Two's when Source One is off or not in the catalogue).
        if (pc) {
            std::lock_guard<std::mutex> lk(pc->m);
            const OnePaceTitle* sourceOne = nullptr;
            const OnePaceTitle* sourceTwo = nullptr;
            for (const OnePaceTitle& t : pc->items) {
                if (t.item.id == "pp_onepace" && !sourceOne) sourceOne = &t;
                else if (t.item.id == "pp_onepacee" && !sourceTwo) sourceTwo = &t;
            }
            if (sourceOne && onePaceSourceEnabled(sourceOne->baseUrl)) {
                title = *sourceOne;
                found = true;
            } else if (sourceTwo && onePaceSourceEnabled(sourceTwo->baseUrl)) {
                title = *sourceTwo;
                found = true;
            } else if (sourceOne) {
                title = *sourceOne;
                found = true;
            } else if (sourceTwo) {
                title = *sourceTwo;
                found = true;
            }
        }
        id = found ? title.item.id : std::string("pp_onepace");
    } else if (pc) {
        std::lock_guard<std::mutex> lk(pc->m);
        for (const OnePaceTitle& t : pc->items) {
            if (t.item.id == id) {
                title = t;
                found = true;
                break;
            }
        }
    }
    if (!found) {
        title.item.id = id;
        title.item.type = "series";
        title.baseUrl = onePaceBaseUrlFor(id);
        std::string sourceShort;
        for (const OnePaceSource& s : onePaceSources()) {
            if (s.baseUrl == title.baseUrl) {
                title.addonName = s.label;
                sourceShort = s.shortLabel;
            }
        }
        // Prefer the title name from its loaded meta (fan edits are not all called "One
        // Pace"); "One Pace" is the fallback when no meta is loaded.
        std::string shown = "One Pace";
        std::shared_ptr<GuidePaceState> gs = guidePace;
        if (gs) {
            std::lock_guard<std::mutex> lk(gs->m);
            for (const GuidePaceTitle& t : gs->titles) {
                if (t.seriesId == id && !t.name.empty()) {
                    shown = t.name;
                    break;
                }
            }
        }
        title.item.name = sourceShort.empty() ? shown : (shown + " - " + sourceShort);
        if (title.addonName.empty()) title.addonName = "One Pace";
    }
    applog::info("guide", "open arc: " + arc.name + " (arc " + std::to_string(arc.number) + ") in " + id);
    openOnePace(title, index);
}

// Vidiio Anime: open / draw the One Piece watch guide (arcs in order, One Pace coverage,
// finished / in progress marks from the arc progress store, and where to start watching).
void App::Impl::openGuide() {
    if (!kAnimeEdition) return;
    applog::info("guide", "open One Piece watch guide: " + std::to_string(watchGuideArcCount()) + " arcs");
    if (screen != Screen::Guide) {
        guideSel = 0;
        guideScroll = 0;
    }
    startGuidePace();
    guideStatesDirty = true;
    screen = Screen::Guide;
}

void App::Impl::renderGuide() {
    drawHeader("One Piece Watch Guide", false);
    if (guideStatesDirty) refreshGuideStates();
    const std::vector<WatchGuideArc>& arcs = watchGuideArcs();
    const int total = static_cast<int>(arcs.size());
    const bool haveStates = guideMarks.size() == arcs.size();
    const WatchGuideArc* start = watchGuideStartArc();
    const WatchGuideArc* cont = watchGuideContinueArc();

    // "Start here" card: the first arc to watch and where One Pace viewers continue.
    const int cardX = 28, cardY = 72, cardW = kScreenW - 56, cardH = 140;
    ui.roundRect(cardX, cardY, cardW, cardH, 16, colors::panel);
    ui.roundRect(cardX, cardY, 6, cardH, 3, colors::accent);
    ui.text("START HERE", cardX + 26, cardY + 12, colors::accent, 15, true);
    const std::string startTitle =
        start ? (start->name + " (arc " + std::to_string(start->number) + ")") : std::string("One Piece");
    ui.text(fit(startTitle, 500, 24, true), cardX + 26, cardY + 32, colors::text, 24, true);
    ui.text(fit("Watch One Pace episode 1, or anime episode 1 for the full show.", cardW - 52, 16, false),
            cardX + 26, cardY + 66, colors::text, 16);
    // Coverage summary and the continue point, built from the table so they stay in sync.
    int coveredCount = 0;
    std::string inProgress;
    for (const WatchGuideArc& a : arcs) {
        if (a.onePace == OnePaceCoverage::Covered) {
            ++coveredCount;
        } else if (a.onePace == OnePaceCoverage::InProgress) {
            if (!inProgress.empty()) inProgress += ", ";
            inProgress += a.name;
        }
    }
    std::string covLine = "One Pace coverage is not listed yet.";
    if (coveredCount > 0 && coveredCount <= total) {
        covLine = "One Pace covers arcs 1-" + std::to_string(coveredCount) + " (" + arcs.front().name + " to " +
                  arcs[static_cast<size_t>(coveredCount - 1)].name + ").";
        if (!inProgress.empty()) covLine += " " + inProgress + " is still in progress.";
    }
    ui.text(fit(covLine, cardW - 52, 16, false), cardX + 26, cardY + 90, colors::textDim, 16);
    std::string contLine = "One Pace covers every arc.";
    if (cont) {
        contLine = "When One Pace ends, continue in the full anime at " + cont->name + " (arc " +
                   std::to_string(cont->number) + "), episode " + std::to_string(cont->animeFrom) + ".";
        if (total > 0) {
            const WatchGuideArc& lastArc = arcs.back();
            if (lastArc.onePace == OnePaceCoverage::NotCovered) {
                contLine += " " + lastArc.name + " (arc " + std::to_string(lastArc.number) +
                            ") starts at episode " + std::to_string(lastArc.animeFrom) + ".";
            }
        }
    }
    ui.text(fit(contLine, cardW - 52, 16, false), cardX + 26, cardY + 114, colors::textDim, 16);

    // Arc list: saga headers and arc rows, scrolled in pixels to keep the selected arc in view.
    const int listX = 28, listW = kScreenW - 56;
    const int listTop = 220, listH = kContentBottom - listTop;
    const int rowH = 50, rowGap = 6, headerH = 30;
    if (total <= 0) {
        drawHint("B Back   Plus Quit");
        return;
    }
    guideSel = std::max(0, std::min(total - 1, guideSel));
    std::vector<int> topRel(static_cast<size_t>(total), 0);
    std::vector<int> rowRel(static_cast<size_t>(total), 0);
    int y = 0;
    for (int i = 0; i < total; ++i) {
        topRel[static_cast<size_t>(i)] = y;
        if (watchGuideIsSagaStart(static_cast<size_t>(i))) y += headerH;
        rowRel[static_cast<size_t>(i)] = y;
        y += rowH + rowGap;
    }
    const int totalH = std::max(0, y - rowGap);
    int scroll = guideScroll;
    const size_t selIdx = static_cast<size_t>(guideSel);
    if (topRel[selIdx] - scroll < 0) scroll = topRel[selIdx];
    if (rowRel[selIdx] + rowH - scroll > listH) scroll = rowRel[selIdx] + rowH - listH;
    scroll = std::max(0, std::min(scroll, std::max(0, totalH - listH)));
    guideScroll = scroll;

    SDL_Rect clip{0, listTop - 4, kScreenW, listH + 4};
    SDL_RenderSetClipRect(renderer, &clip);
    for (int i = 0; i < total; ++i) {
        const size_t idx = static_cast<size_t>(i);
        if (rowRel[idx] + rowH - scroll < 0) continue;
        if (topRel[idx] - scroll > listH) break;
        const WatchGuideArc& arc = arcs[idx];
        if (watchGuideIsSagaStart(idx)) {
            const int hy = listTop + topRel[idx] - scroll;
            const std::string saga = strutil::toUpper(arc.saga);
            ui.text(saga, listX + 8, hy + 5, colors::accent, 15, true);
            const int tw = ui.textWidth(saga, 15, true);
            ui.rect(listX + 16 + tw, hy + 14, listW - tw - 32, 1, colors::line);
        }
        const int ry = listTop + rowRel[idx] - scroll;
        const bool selected = (i == guideSel);
        ui.roundRect(listX, ry, listW, rowH, 12, selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(listX, ry, 6, rowH, 3, colors::accent);
        char num[8];
        std::snprintf(num, sizeof(num), "%02d", arc.number);
        ui.text(num, listX + 22, ry + 13, selected ? colors::accent : colors::textDim, 20, true);
        // Right side, from the right edge: coverage pill, then where-to-watch markers.
        int bx = listX + listW - 16;
        const std::string covLabel = watchGuideCoverageLabel(arc.onePace);
        SDL_Color covBg{58, 58, 62, 255};
        SDL_Color covFg = colors::textDim;
        if (arc.onePace == OnePaceCoverage::Covered) {
            covBg = withAlpha(colors::good, 40);
            covFg = colors::good;
        } else if (arc.onePace == OnePaceCoverage::InProgress) {
            covBg = withAlpha(colors::warn, 40);
            covFg = colors::warn;
        }
        const int covW = ui.textWidth(covLabel, 14, true) + 24;
        bx -= covW;
        ui.roundRect(bx, ry + 13, covW, 24, 12, covBg);
        ui.text(covLabel, bx + 12, ry + 16, covFg, 14, true);
        bx -= 8;
        // Arc progress store: finished arcs get a green tick and tag, arcs with some
        // finished episodes an amber "In progress X/Y" tag.
        if (haveStates) {
            const WatchGuideArcState& st = guideMarks[idx].state;
            if (st.state == WatchGuideState::Finished) {
                const std::string tag = "Finished";
                const int tw = 12 + 16 + 4 + ui.textWidth(tag, 14, true) + 12;
                bx -= tw;
                ui.roundRect(bx, ry + 13, tw, 24, 12, withAlpha(colors::good, 40));
                const int cy = ry + 25;
                ui.line(bx + 14, cy, bx + 18, cy + 5, 3, colors::good);
                ui.line(bx + 18, cy + 5, bx + 26, cy - 6, 3, colors::good);
                ui.text(tag, bx + 32, ry + 16, colors::good, 14, true);
                bx -= 8;
            } else if (st.state == WatchGuideState::InProgress) {
                const std::string tag =
                    "In progress " + std::to_string(st.finishedEpisodes) + "/" + std::to_string(st.episodeCount);
                const int tw = ui.textWidth(tag, 14, true) + 24;
                bx -= tw;
                ui.roundRect(bx, ry + 13, tw, 24, 12, withAlpha(colors::warn, 40));
                ui.text(tag, bx + 12, ry + 16, colors::warn, 14, true);
                bx -= 8;
            }
        }
        if (start && arc.number == start->number) {
            const std::string tag = "START HERE";
            const int tw = ui.textWidth(tag, 13, true) + 22;
            bx -= tw;
            ui.roundRect(bx, ry + 13, tw, 24, 12, colors::accent);
            ui.text(tag, bx + 11, ry + 17, colors::onAccent, 13, true);
            bx -= 8;
        } else if (cont && arc.number == cont->number) {
            const std::string tag = "CONTINUE HERE";
            const int tw = ui.textWidth(tag, 13, true) + 22;
            bx -= tw;
            ui.roundRect(bx, ry + 13, tw, 24, 12, colors::accentSoft);
            ui.text(tag, bx + 11, ry + 17, colors::accent, 13, true);
            bx -= 8;
        }
        const int nameX = listX + 76;
        const int nameW = std::max(80, bx - nameX - 8);
        ui.text(fit(arc.name, nameW, 20, true), nameX, ry + 5, colors::text, 20, selected);
        ui.text(fit(watchGuideEpisodeText(arc), nameW, 15, false), nameX, ry + 29, colors::textDim, 15);
        registerTouch(listX, ry, listW, rowH, TA_GuideRow, i);
    }
    SDL_RenderSetClipRect(renderer, nullptr);

    // Tapping the card jumps back to the first arc (where to start).
    registerTouch(cardX, cardY, cardW, cardH, TA_GuideStart);
    drawHint("A Open   Up/Down Scroll   Left/Right Saga   B Back   Plus Quit");
}

void App::Impl::renderLibrary() {
    drawHeader("Library", false);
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
        int icon;
    };
    std::vector<Row> rows;
    const int favCount = editionFavoriteCount();
    rows.push_back({"My List", favCount == 0 ? std::string("No saved titles") :
                                       std::to_string(favCount) + (favCount == 1 ? " saved title" : " saved titles"),
                    0});
    std::string dlSub = std::to_string(dlEntries.size()) + " in list · " + std::to_string(finished) +
                        " finished";
    if (activeDl > 0) dlSub += " · " + std::to_string(activeDl) + " active";
    rows.push_back({"Downloads", dlSub, 1});
    rows.push_back({"Add-ons", std::to_string(enabled) + " of " + std::to_string(addons.size()) + " enabled", 2});
    rows.push_back({"Settings", kAnimeEdition ? "Theme, sub/dub, best stream, controls and storage"
                                                      : "Theme, player, controls and storage", 3});
    const int total = static_cast<int>(rows.size());
    const int sel = std::max(0, std::min(total - 1, librarySel));
    for (int i = 0; i < total; ++i) {
        const bool selected = (i == sel);
        const int y = 92 + i * 96;
        ui.roundRect(28, y, kScreenW - 56, 82, 16,
                     selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(28, y, 6, 82, 3, colors::accent);
        const int cx = 82, cy = y + 41;
        ui.circle(cx, cy, 25, selected ? colors::accent : colors::accentSoft);
        const SDL_Color ic = selected ? colors::onAccent : colors::accent;
        if (rows[static_cast<size_t>(i)].icon == 0) {
            drawHeart(cx, cy, 12, ic);
        } else if (rows[static_cast<size_t>(i)].icon == 1) {
            ui.line(cx, cy - 11, cx, cy + 8, 3, ic);
            ui.line(cx - 8, cy + 1, cx, cy + 9, 3, ic);
            ui.line(cx + 8, cy + 1, cx, cy + 9, 3, ic);
            ui.rect(cx - 12, cy + 12, 24, 3, ic);
        } else if (rows[static_cast<size_t>(i)].icon == 2) {
            ui.roundRect(cx - 12, cy - 12, 10, 10, 2, ic);
            ui.roundRect(cx + 2, cy - 12, 10, 10, 2, ic);
            ui.roundRect(cx - 12, cy + 2, 10, 10, 2, ic);
            ui.roundRect(cx + 2, cy + 2, 10, 10, 2, ic);
        } else {
            ui.circle(cx, cy, 9, ic);
            ui.circle(cx, cy, 4, selected ? colors::accent : colors::accentSoft);
            ui.line(cx, cy - 9, cx, cy - 13, 3, ic);
            ui.line(cx + 7, cy + 6, cx + 11, cy + 10, 3, ic);
            ui.line(cx + 7, cy - 6, cx + 11, cy - 10, 3, ic);
        }
        ui.text(rows[static_cast<size_t>(i)].title, 126, y + 13, colors::text, 24, true);
        ui.text(fit(rows[static_cast<size_t>(i)].sub, kScreenW - 126 - 66, 18, false), 126, y + 46,
                colors::textDim, 18);
        registerTouch(28, y, kScreenW - 56, 82, TA_LibraryRow, i);
    }
    drawHint("A Open   Up/Down Move   LB/RB Sections   Plus Quit");
}

void App::Impl::renderDownloads() {
    drawHeader("Downloads", false);
    ui.textRight(fit(std::string("Folder: ") + vidiio::downloads::storageDir(), 620, 15, false),
                 kScreenW - 28, 76, colors::textDim, 15);
    if (dlEntries.empty()) {
        ui.textCenter("No downloads yet.", kScreenW / 2, 292, colors::textDim, 26);
        ui.textCenter("Open a title, pick a source and press X on a direct link to download it.",
                      kScreenW / 2, 336, colors::textDim, 20);
        drawHint("B Back   LB/RB Sections   Plus Quit");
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
        const int y = 100 + r * 62;
        ui.roundRect(28, y, kScreenW - 56, 56, 12,
                     selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(28, y, 6, 56, 3, colors::accent);
        SDL_Color stateColor = colors::textDim;
        switch (e.state) {
            case DownloadState::Done: stateColor = colors::good; break;
            case DownloadState::Downloading: stateColor = colors::accent; break;
            case DownloadState::Paused: stateColor = colors::warn; break;
            case DownloadState::Failed: stateColor = colors::bad; break;
            default: stateColor = colors::textDim; break;
        }
        const std::string stateText = downloadStateLabel(e.state);
        const int stateX = kScreenW - 44 - ui.textWidth(stateText, 17, true);
        ui.textRight(stateText, kScreenW - 44, y + 8, stateColor, 17, true);
        const int maxTitleW = stateX - 8 - 54;
        ui.text(fit(e.title, maxTitleW, 21, selected), 54, y + 5, colors::text, 21, selected);
        ui.text(fit(downloadProgressText(e), kScreenW - 56 - 34, 16, false), 54, y + 32, colors::textDim, 16);
        if (e.state == DownloadState::Downloading || e.state == DownloadState::Paused ||
            e.state == DownloadState::Queued) {
            double frac = e.bytesTotal > 0 ? static_cast<double>(e.bytesDone) /
                                                 static_cast<double>(e.bytesTotal)
                                           : 0.0;
            frac = std::max(0.0, std::min(1.0, frac));
            const int barX = 54, barY = y + 51, barW = kScreenW - 56 - 40;
            ui.roundRect(barX, barY, barW, 4, 2, {55, 55, 58, 255});
            ui.roundRect(barX, barY, static_cast<int>(barW * frac), 4, 2, colors::accent);
        }
        registerTouch(28, y, kScreenW - 56, 56, TA_DlRow, i);
    }
    drawHint("A Play / Pause / Resume   X Cancel / Delete   B Back   Plus Quit");
}

void App::Impl::renderSettings() {
    drawHeader("Settings", false);
    const std::vector<SettingRow> rows = settingsRows();
    const int total = static_cast<int>(rows.size());
    const int sel = std::max(0, std::min(total - 1, settingsSel));
    const int scroll = std::max(0, std::min(settingsScroll, std::max(0, total - kRowsSettings)));
    settingsScroll = scroll;
    const int rowX = 28, rowW = kScreenW - 56, rowH = 74, gap = 8;
    for (int r = 0; r < kRowsSettings; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const bool selected = (i == sel);
        const int y = 76 + r * (rowH + gap);
        ui.roundRect(rowX, y, rowW, rowH, 14, selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(rowX, y, 6, rowH, 3, colors::accent);
        ui.text(rows[static_cast<size_t>(i)].label, rowX + 26, y + 9, selected ? colors::accent : colors::textDim, 20,
                true);
        // Row 0 is the theme picker: leave room on the right for the colour swatches.
        const int valueW = rowW - 26 - 26 - (i == 0 ? 460 : 0);
        ui.text(fit(rows[static_cast<size_t>(i)].value, valueW, 17, false), rowX + 26, y + 41, colors::text, 17);
        registerTouch(rowX, y, rowW, rowH, TA_SettingsRow, i);
    }
    // Theme swatches on the right of the Theme row; tap one to pick that theme.
    if (scroll == 0) {
        const int n = editionThemeCount();
        const int sw = 20, sg = 8;
        const int totalW = n * sw + (n - 1) * sg;
        const int sx = rowX + rowW - 26 - totalW;
        const int sy = 76 + (rowH - sw) / 2;
        for (int t = 0; t < n; ++t) {
            const Theme& th = themeAt(t);
            const SDL_Color c{th.accent.r, th.accent.g, th.accent.b, 255};
            const SDL_Color c2{th.accent2.r, th.accent2.g, th.accent2.b, 255};
            const int cx = sx + sw / 2 + t * (sw + sg);
            const int cy = sy + sw / 2;
            // Two-tone swatch: the theme accent with its gradient partner on the right.
            if (t == themeIndex) {
                ui.circle(cx, cy, 14, colors::text);
                ui.circle(cx, cy, 11, c);
                ui.circle(cx + 4, cy + 4, 5, c2);
            } else {
                ui.circle(cx, cy, 10, c);
                ui.circle(cx + 4, cy + 4, 4, c2);
            }
            registerTouch(cx - 14, cy - 14, 28, 28, TA_ThemePick, t);
        }
    }
    // Header line, left of the search and library buttons.
    const std::string page = std::string(themeAt(themeIndex).name) + "  ·  " + std::to_string(sel + 1) + " / " +
                             std::to_string(total);
    ui.textRight(page, kScreenW - 28 - 40 - 10 - 40 - 16, 25, colors::textDim, 15);
    drawHint(kAnimeEdition ? "Left/Right Change   A Toggle   Up/Down Move   B Back   Plus Quit"
                           : "Left/Right Change theme   A Next theme   Up/Down Move   B Back   Plus Quit");
}

void App::Impl::renderSearch() {
    drawHeader("Search", false);
    // Search bar: tap it, or press A / X, to open the on-screen keyboard.
    ui.roundRect(28, 72, kScreenW - 56, 42, 21, colors::row);
    registerTouch(28, 72, kScreenW - 56, 42, TA_SearchBar);
    const bool hasQuery = !searchQuery.empty();
    ui.circle(52, 90, 7, colors::textDim);
    ui.circle(52, 90, 4, colors::row);
    ui.line(57, 96, 63, 102, 2, colors::textDim);
    ui.text(fit(hasQuery ? searchQuery : std::string(kSearchPlaceholder),
                kScreenW - 56 - 70 - 210, 20, hasQuery),
            74, 82, hasQuery ? colors::text : colors::textDim, 20, hasQuery);
    ui.textRight("A / X  Search", kScreenW - 48, 84, colors::textDim, 16);
    std::vector<std::string> filterLabels;
    for (int i = 0; i < kSearchFilterCount; ++i) filterLabels.push_back(kSearchFilters[i]);
    drawChips(filterLabels, searchFilter, 118, searchChipFocus, TA_SearchFilter);

    std::shared_ptr<SearchState> st = searchState;
    if (!st) {
        ui.textCenter("Press A or X to search with the keyboard.", kScreenW / 2, 330, colors::textDim, 24);
        drawHint("A / X Search   LB/RB Sections   Plus Quit");
        return;
    }
    std::vector<SearchResult> visible;
    bool loading = false;
    std::string error;
    std::string query;
    {
        std::lock_guard<std::mutex> lk(st->m);
        loading = st->loading;
        error = st->error;
        query = st->query;
        visible.reserve(st->results.size());
        for (const SearchResult& r : st->results) {
            if (searchResultMatches(searchFilter, r)) visible.push_back(r);
        }
    }
    if (loading) {
        const int kCardW = 150, kGapX = 18;
        const int kCardH = kAnimeEdition ? 190 : 222;  // Vidiio Anime: room for the title under the poster
        const int kGapY = kAnimeEdition ? 40 : 12;
        const int x0 = (kScreenW - (kGridCols * kCardW + (kGridCols - 1) * kGapX)) / 2;
        drawSkeletonGrid(x0, 154, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, kAnimeEdition);
        drawHint("A / X Search   B Back   Plus Quit");
        return;
    }
    const int total = static_cast<int>(visible.size());
    if (total > 0) {
        ui.textRight(std::to_string(total) + (total == 1 ? " result" : " results"), kScreenW - 28, 124,
                     colors::textDim, 15);
    }
    if (total == 0) {
        const std::string msg = query.empty()
                                    ? std::string("Type something to search.")
                                    : (error.empty() ? std::string("No results in this filter.") : error);
        ui.textCenter(fit(msg, 1000, 24, false), kScreenW / 2, 330, colors::warn, 24);
        drawHint("A / X Search   Left/Right Filter   B Back   Plus Quit");
        return;
    }
    std::vector<MediaItem> items;
    items.reserve(visible.size());
    for (const SearchResult& r : visible) items.push_back(r.anime ? animeAsRow(r.ani) : r.item);
    const int kCardW = 150, kGapX = 18;
    const int kCardH = kAnimeEdition ? 190 : 222;  // Vidiio Anime: room for the title under the poster
    const int kGapY = kAnimeEdition ? 40 : 12;
    const int x0 = (kScreenW - (kGridCols * kCardW + (kGridCols - 1) * kGapX)) / 2;
    int sel = searchSel;
    int scroll = searchScroll;
    float anim = searchScrollAnim;
    drawPosterGrid(items, sel, scroll, anim, x0, 154, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, TA_SearchCard, 0);
    searchSel = sel;
    searchScroll = scroll;
    searchScrollAnim = anim;
    drawHint("A Open   Minus Favorite   Left/Right Filter/Move   Up/Down Row   B Back   X Search");
}

void App::Impl::renderDetail() {
    if (detailAnime) {
        renderAnimeDetail();
        if (matchPickerOpen) {
            // "Change match" card: TMDB results to pick from (the pick becomes the stream match).
            ui.rect(0, 0, kScreenW, kScreenH, SDL_Color{0, 0, 0, 190});
            const int bx = 150, byy = 84, bw = kScreenW - 300, bh = 548;
            ui.roundRect(bx, byy, bw, bh, 18, colors::menu);
            ui.roundRect(bx, byy, 6, bh, 3, colors::accent);
            ui.text("Change stream match", bx + 32, byy + 20, colors::text, 26, true);
            const std::string pickerSub =
                "TMDB results for \"" + animeTitle(animeDetailItem()) +
                "\". Pick the show or film the stream add-ons should use.";
            ui.text(fit(pickerSub, bw - 64 - 150, 15, false), bx + 32, byy + 56, colors::textDim, 15);
            bool loading = true;
            std::string error;
            std::vector<TmdbCandidate> candidates;
            if (matchPickerState) {
                std::lock_guard<std::mutex> lk(matchPickerState->m);
                loading = matchPickerState->loading;
                error = matchPickerState->error;
                candidates = matchPickerState->candidates;
            }
            if (loading) {
                drawLoading("Searching TMDB...", kScreenW / 2, byy + bh / 2 - 20);
            } else if (candidates.empty()) {
                ui.textCenter(fit(error.empty() ? std::string("No TMDB results.") : error, bw - 80, 20, false),
                              kScreenW / 2, byy + bh / 2 - 10, colors::warn, 20);
            } else {
                const int total = static_cast<int>(candidates.size());
                matchPickSel = std::max(0, std::min(total - 1, matchPickSel));
                for (int i = 0; i < total && i < 6; ++i) {
                    const TmdbCandidate& c = candidates[static_cast<size_t>(i)];
                    const bool selected = (i == matchPickSel);
                    const int y = byy + 96 + i * 66;
                    ui.roundRect(bx + 24, y, bw - 48, 58, 12, selected ? colors::panelHi : colors::row);
                    if (selected) ui.roundRect(bx + 24, y, 5, 58, 2, colors::accent);
                    ui.text(fit(c.name, bw - 48 - 40, 19, selected), bx + 52, y + 7, colors::text, 19, selected);
                    std::string meta = (c.type == "movie") ? std::string("Film") : std::string("TV series");
                    if (c.year > 0) meta += "  \u00b7  " + std::to_string(c.year);
                    meta += "  \u00b7  TMDB " + std::to_string(c.id);
                    ui.text(fit(meta, bw - 48 - 40, 14, false), bx + 52, y + 33, colors::textDim, 14);
                    registerTouch(bx + 24, y, bw - 48, 58, TA_AnimeMatchPickRow, i);
                }
            }
            const int cx = bx + bw - 32 - 120, cy = byy + 18;
            ui.roundRect(cx, cy, 120, 34, 17, colors::panelHi);
            ui.textCenter("Close", cx + 60, cy + 8, colors::text, 15, true);
            registerTouch(cx, cy, 120, 34, TA_AnimeMatchClose);
            // Replace the page hint with the card hint (the dimmed page hint is still there).
            if (kAnimeEdition) {
                ui.rect(0, kScreenH - 56, kScreenW, 56, colors::bg);
            } else {
                ui.rect(0, kContentBottom, kScreenW, 26, colors::bg);
            }
            drawHint(loading ? "B Close   Plus Quit" : "A Pick   Up/Down Move   B Close   Plus Quit");
        } else if (linkViewOpen) {
            // Official watch link card: the full URL, because the Switch has no browser here.
            ui.rect(0, 0, kScreenW, kScreenH, SDL_Color{0, 0, 0, 180});
            const int bx = 140, byy = 170, bw = kScreenW - 280, bh = 320;
            ui.roundRect(bx, byy, bw, bh, 18, colors::menu);
            ui.roundRect(bx, byy, 6, bh, 3, colors::accent);
            const std::string linkTitle = linkViewSite.empty()
                                              ? std::string("Official watch page")
                                              : ("Watch officially on " + linkViewSite);
            ui.text(fit(linkTitle, bw - 64, 26, true), bx + 32, byy + 22, colors::text, 26, true);
            std::vector<std::string> lines = ui.wrap(linkViewUrl, bw - 64, 20, false);
            if (lines.size() > 5) lines.resize(5);
            int ly = byy + 74;
            for (const std::string& line : lines) {
                ui.text(line, bx + 32, ly, SDL_Color{130, 200, 255, 255}, 20);
                ly += 28;
            }
            ui.text("Open this link in a browser on your phone or PC.", bx + 32, byy + bh - 70, colors::textDim, 18);
            ui.text("Press B or tap to close", bx + 32, byy + bh - 40, colors::textDim, 16);
            // Replace the page hint with the card hint (the dimmed page hint is still at that line).
            if (kAnimeEdition) {
                ui.rect(0, kScreenH - 56, kScreenW, 56, colors::bg);
            } else {
                ui.rect(0, kContentBottom, kScreenW, 26, colors::bg);
            }
            drawHint("B / Tap Close   Plus Quit");
        }
        return;
    }
    drawHeader("Details", false);
    const bool isSeries = (detailItem.type == "series");
    const bool fav = favorites.has(detailItem.id);
    // Poster on the left.
    const int px = 28, py = 80, pw = 196, ph = 294;
    ui.roundRect(px, py, pw, ph, 16, colors::row);
    if (!posters.draw(detailItem.poster, px, py, pw, ph)) {
        if (!detailItem.poster.empty()) drawLoadingCard(px, py, pw, ph);
        const std::string letter = detailItem.name.empty() ? std::string("?") : detailItem.name.substr(0, 1);
        ui.textCenter(letter, px + pw / 2, py + ph / 2 - 24, colors::textDim, 44, true);
    }
    // Details on the right.
    const int rx = 250;
    const int rw = kScreenW - rx - 28;
    ui.text(fit(detailItem.name, rw, 30, true), rx, 78, colors::text, 30, true);
    std::shared_ptr<DetailState> st = detailState;
    // Vidiio Anime: finished-arc state of a One Pace title (same season order as `groups`).
    std::vector<ArcProgress> arcs;
    if (detailOnePace && kAnimeEdition && st) {
        std::lock_guard<std::mutex> lk(st->m);
        if (!st->loading && !st->episodes.empty()) {
            arcs = onePaceArcs(detailItem.id, st->episodes, st->seasonNames);
        }
    }
    std::string meta = isSeries ? "TV Show" : "Movie";
    if (detailOnePace) {
        // "One Pace · One Pace Source One · 33 arcs · 496 episodes · 4 of 33 arcs finished"
        meta = "One Pace";
        if (!detailOnePaceAddon.empty()) meta += "  ·  " + detailOnePaceAddon;
        if (st) {
            std::lock_guard<std::mutex> lk(st->m);
            if (!st->loading && !st->episodes.empty()) {
                const std::vector<SeasonGroup> g = seasonGroupsForEpisodes(st->episodes, st->seasonNames);
                if (!arcs.empty()) {
                    // Vidiio Anime: "4 of 33 arcs finished" goes before the episode count so
                    // the end of the line is not the part that fit() cuts off.
                    int finishedArcs = 0;
                    for (const ArcProgress& a : arcs) {
                        if (a.finished) ++finishedArcs;
                    }
                    meta += "  ·  " + std::to_string(finishedArcs) + " of " + std::to_string(arcs.size()) +
                            " arcs finished";
                } else if (g.size() > 1) {
                    meta += "  ·  " + std::to_string(g.size()) + " arcs";
                }
                meta += "  ·  " + std::to_string(st->episodes.size()) + " episodes";
            }
        }
    } else {
        if (!detailItem.releaseInfo.empty()) meta += "  ·  " + detailItem.releaseInfo;
        if (!detailItem.imdbRating.empty()) meta += "  ·  IMDb " + detailItem.imdbRating;
    }
    ui.text(fit(meta, rw, 18, true), rx, 120, colors::accent, 18, true);
    if (!detailItem.description.empty()) {
        ui.paragraph(detailItem.description, rx, 148, rw, SDL_Color{215, 215, 215, 255}, 17, 3);
    } else {
        ui.text("No description available.", rx, 148, colors::textDim, 17);
    }
    // My List button, and (for movies) the Find sources button.
    const int by = 258;
    const SDL_Color favFg = fav ? colors::onAccent : colors::text;
    ui.roundRect(rx, by, 222, 46, 23, fav ? colors::accent : colors::panelHi);
    drawHeart(rx + 32, by + 22, 13, favFg);
    ui.text(fav ? "In My List" : "Add to My List", rx + 56, by + 12, favFg, 19, true);
    registerTouch(rx, by, 222, 46, TA_DetailFavorite);
    if (!isSeries) {
        ui.roundRect(rx + 236, by, 222, 46, 23, colors::accent);
        drawPlayTriangle(ui, rx + 236 + 18, by + 13, 10, 20, colors::onAccent);
        ui.text("Find sources", rx + 236 + 38, by + 12, colors::onAccent, 19, true);
        registerTouch(rx + 236, by, 222, 46, TA_DetailPlay);
        ui.textCenter("Pick a source to start the movie.", kScreenW / 2, 424, colors::textDim, 20);
        ui.textCenter("Tap the button above, or press A.", kScreenW / 2, 462, colors::textDim, 17);
        drawHint("A Find sources   Minus Favorite   B Back   X Search   Plus Quit");
        return;
    }
    // Season selector (2+ seasons), then the episode list of the selected season.
    if (!st) {
        ui.text("Episodes", rx, 326, colors::text, 20, true);
        drawLoading("Loading episodes...", kScreenW / 2 + 100, 430);
        drawHint("Minus Favorite   B Back   Plus Quit");
        return;
    }
    bool loading = true;
    std::string error;
    std::vector<SeasonGroup> groups = detailSeasonGroups(&loading, &error);
    if (loading) {
        ui.text("Episodes", rx, 326, colors::text, 20, true);
        drawLoading("Loading episodes...", kScreenW / 2 + 100, 430);
        drawHint("Minus Favorite   B Back   Plus Quit");
        return;
    }
    if (groups.empty()) {
        ui.textCenter(error.empty() ? "No episodes found." : fit(error, 800, 22, false), kScreenW / 2, 440,
                      colors::warn, 22);
        drawHint(detailOnePace ? "A Retry   Minus Favorite   B Back   Plus Quit"
                               : "Minus Favorite   B Back   Plus Quit");
        return;
    }
    const int groupCount = static_cast<int>(groups.size());
    const bool hasSelect = groupCount > 1;
    const int seasonIdx = std::max(0, std::min(groupCount - 1, detailSeason));
    const SeasonGroup& group = groups[static_cast<size_t>(seasonIdx)];
    const int total = static_cast<int>(group.episodeIndexes.size());
    const int sel = std::max(0, std::min(total - 1, detailSel));
    const int scroll = std::max(0, std::min(detailScroll, std::max(0, total - kRowsEpisodes)));
    detailScroll = scroll;
    int listY = 356;
    if (hasSelect) {
        drawSeasonSelector(groups, seasonIdx, detailSeasonFocus, rx, 314, 540, 34, arcs.empty() ? nullptr : &arcs);
        listY = 358;
    } else {
        ui.text("Episodes", rx, 326, colors::text, 20, true);
    }
    std::vector<Episode> episodes;
    {
        std::lock_guard<std::mutex> lk(st->m);
        episodes = st->episodes;
    }
    // Vidiio Anime: One Pace watched marks. X (or the episode button) toggles the selected
    // episode; Y (or the arc button) marks the whole arc watched, or unwatches it when it
    // is finished (clean replay).
    const bool paceMarks = detailOnePace && kAnimeEdition && !arcs.empty();
    const bool arcFinished =
        paceMarks && seasonIdx < static_cast<int>(arcs.size()) && arcs[static_cast<size_t>(seasonIdx)].finished;
    bool selWatched = false;
    if (paceMarks && total > 0) {
        const Episode& sep = episodes[static_cast<size_t>(group.episodeIndexes[static_cast<size_t>(sel)])];
        selWatched = finishedEpisodes.contains(ProgressStore::episodeKey(detailItem.id, sep.season, sep.episode));
    }
    if (paceMarks) {
        const int ebX = rx + 236, ebY = by, ebW = 300, ebH = 46;
        ui.roundRect(ebX, ebY, ebW, ebH, ebH / 2, colors::panelHi);
        ui.text(selWatched ? "Mark episode unwatched" : "Mark episode watched", ebX + 22, ebY + 12, colors::text, 18,
                true);
        registerTouch(ebX, ebY, ebW, ebH, TA_DetailWatched);
        const int abW = 280, abH = 34, abX = kScreenW - 28 - abW, abY = hasSelect ? 314 : 318;
        ui.roundRect(abX, abY, abW, abH, abH / 2, colors::panelHi);
        ui.textCenter(arcFinished ? "Mark arc unwatched" : "Mark arc watched", abX + abW / 2, abY + (abH - 20) / 2,
                      colors::text, 16, true);
        registerTouch(abX, abY, abW, abH, TA_DetailArcWatched);
    }
    for (int r = 0; r < kRowsEpisodes; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const Episode& ep = episodes[static_cast<size_t>(group.episodeIndexes[static_cast<size_t>(i)])];
        const bool selected = (i == sel) && !(hasSelect && detailSeasonFocus);
        const int y = listY + r * 48;
        ui.roundRect(rx, y, rw, 42, 10, selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(rx, y, 5, 42, 2, colors::accent);
        char code[24];
        if (detailOnePace) std::snprintf(code, sizeof(code), "E%02d", ep.episode);
        else std::snprintf(code, sizeof(code), "S%02dE%02d", ep.season, ep.episode);
        ui.text(code, rx + 16, y + 10, colors::accent, 17, true);
        const std::string name = ep.name.empty() ? ("Episode " + std::to_string(ep.episode)) : ep.name;
        const bool watched = detailOnePace && !arcs.empty() &&
                             finishedEpisodes.contains(ProgressStore::episodeKey(detailItem.id, ep.season, ep.episode));
        ui.text(fit(name, watched ? rw - 200 : rw - 120, 18, selected), rx + 100, y + 9,
                watched && !selected ? colors::textDim : colors::text, 18, selected);
        if (watched) ui.textRight("Watched", kScreenW - 28 - 16, y + 12, colors::good, 14, true);
        registerTouch(rx, y, rw, 42, TA_DetailEpisode, i);
    }
    if (paceMarks) {
        const std::string epHint = selWatched ? "X Unwatch" : "X Mark watched";
        const std::string arcHint = arcFinished ? "Y Unwatch arc" : "Y Mark arc watched";
        drawHint(hasSelect ? "A Play   Up/Down Episode   Left/Right Season   " + epHint + "   " + arcHint +
                                 "   Minus Favorite   B Back"
                           : "A Play episode   Up/Down Episode   " + epHint + "   " + arcHint +
                                 "   Minus Favorite   B Back   Plus Quit");
    } else {
        drawHint(hasSelect ? "A Play   Up/Down Episode   Left/Right Season   Minus Favorite   B Back   X Search"
                           : "A Play episode   Minus Favorite   Up/Down Episode   B Back   X Search   Plus Quit");
    }
}

void App::Impl::renderAnimeDetail() {
    drawHeader("Details", false);
    const AnimeItem a = animeDetailItem();
    const bool isMovie = a.isMovie;
    MediaItem favItem;
    const bool matched = animeResolvedItem(favItem);
    // Vidiio Anime: AniList titles are saved in My List by their AniList id.
    const bool fav = kAnimeEdition ? favorites.has(std::to_string(a.id)) : (matched && favorites.has(favItem.id));

    // Poster on the left (same place as the normal details page).
    const int px = 28, py = 80, pw = 196, ph = 294;
    ui.roundRect(px, py, pw, ph, 16, colors::row);
    if (!posters.draw(a.poster, px, py, pw, ph)) {
        if (!a.poster.empty()) drawLoadingCard(px, py, pw, ph);
        const std::string letter = a.title.empty() ? std::string("?") : a.title.substr(0, 1);
        ui.textCenter(letter, px + pw / 2, py + ph / 2 - 24, colors::textDim, 44, true);
    }

    // Right column: AniList title, meta line and description.
    const int rx = 250;
    const int rw = kScreenW - rx - 28;
    ui.text(fit(animeTitle(a), rw, 28, true), rx, 74, colors::text, 28, true);
    std::string meta = isMovie ? "Anime film" : "Anime series";
    if (!a.format.empty()) meta += "  ·  " + a.format;
    const std::string dmeta = anilistDisplayMeta(a);
    if (!dmeta.empty() && dmeta != a.format) meta += "  ·  " + dmeta;
    if (a.status == "RELEASING") meta += "  ·  Airing";
    else if (a.status == "FINISHED") meta += "  ·  Finished";
    else if (a.status == "NOT_YET_RELEASED") meta += "  ·  Upcoming";
    else if (a.status == "HIATUS") meta += "  ·  On hiatus";
    else if (a.status == "CANCELLED") meta += "  ·  Cancelled";
    ui.text(fit(meta, rw, 17, true), rx, 110, colors::accent, 17, true);
    if (!a.description.empty()) {
        ui.paragraph(a.description, rx, 136, rw, SDL_Color{215, 215, 215, 255}, 16, 3);
    } else {
        ui.text("No description available.", rx, 136, colors::textDim, 16);
    }

    // My List button and the stream match status.
    const int by = 246;
    const SDL_Color favFg = fav ? colors::onAccent : colors::text;
    ui.roundRect(rx, by, 222, 44, 22, fav ? colors::accent : colors::panelHi);
    drawHeart(rx + 32, by + 21, 13, favFg);
    ui.text(fav ? "In My List" : "Add to My List", rx + 56, by + 11, favFg, 19, true);
    registerTouch(rx, by, 222, 44, TA_DetailFavorite);
    const int ms = animeMatchStatus();
    std::string matchText;
    SDL_Color matchColor = colors::textDim;
    if (ms == 0) {
        matchText = "Looking for a stream match...";
    } else if (ms == 1) {
        matchText = "Stream add-ons ready: " + favItem.name;
        matchColor = colors::good;
    } else {
        matchText = "No stream match. Use the official links.";
        matchColor = colors::warn;
    }
    const int changeW = 156, changeH = 36;
    const int changeX = kScreenW - 28 - changeW, changeY = by + 4;
    ui.text(fit(matchText, changeX - 12 - (rx + 238), 16, false), rx + 238, by + 13, matchColor, 16);
    ui.roundRect(changeX, changeY, changeW, changeH, 18, colors::panelHi);
    ui.textCenter("Change match", changeX + changeW / 2, changeY + 9, colors::text, 15, true);
    registerTouch(changeX, changeY, changeW, changeH, TA_AnimeMatchPick);

    // Loading and failure states of the AniList detail request.
    bool loading = true, valid = false;
    if (animeDetailState) {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        loading = animeDetailState->loading;
        valid = animeDetailState->detail.valid;
    }
    if (loading) {
        drawLoading("Loading anime details...", kScreenW / 2 + 100, 420);
        drawHint("Please wait   B Back   Plus Quit");
        return;
    }
    if (!valid) {
        ui.textCenter("Could not load anime details from AniList.", kScreenW / 2, 420, colors::warn, 24);
        ui.textCenter("Check the connection, then press A to try again.", kScreenW / 2, 462, colors::textDim, 20);
        drawHint("A Retry   B Back   Plus Quit");
        return;
    }

    // Tabs: Episodes (or Find sources for a film) and Official links.
    size_t epCount = 0, linkCount = 0;
    {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        epCount = animeDetailState->detail.episodes.size();
        linkCount = animeDetailState->detail.watchLinks.size();
    }
    const int tab = (detailTab == 1) ? 1 : 0;
    std::vector<std::string> labels;
    labels.push_back(isMovie ? std::string("Find sources") : "Episodes (" + std::to_string(epCount) + ")");
    labels.push_back("Official links (" + std::to_string(linkCount) + ")");
    drawChips(labels, tab, 302, false, TA_DetailTab, rx);

    const int rowY = 346;
    if (tab == 0 && isMovie) {
        // Film: send the matched Cinemeta id to the stream add-ons.
        const bool canFind = (ms == 1);
        ui.roundRect(rx, rowY, 300, 48, 24, canFind ? colors::accent : SDL_Color{60, 60, 64, 255});
        const SDL_Color findFg = canFind ? colors::onAccent : colors::textDim;
        drawPlayTriangle(ui, rx + 22, rowY + 14, 10, 20, findFg);
        ui.text("Find sources", rx + 44, rowY + 13, findFg, 19, true);
        registerTouch(rx, rowY, 300, 48, TA_DetailPlay);
        ui.text(fit(canFind ? "Search the enabled add-ons for this film."
                            : "No stream match yet. The official links are on the next tab.",
                    rw - 320, 16, false),
                rx + 320, rowY + 16, colors::textDim, 16);
        drawHint("A Find sources   X Change match   Left/Right Links   Minus Favorite   B Back   Plus Quit");
        return;
    }
    if (tab == 0) {
        // Episode list from AniList; A starts the stream add-ons for the matched episode.
        if (epCount == 0) {
            ui.textCenter("No episode list on AniList for this title. Check Official links.", kScreenW / 2, 430,
                          colors::textDim, 22);
            drawHint("X Change match   Left/Right Links   Minus Favorite   B Back   Plus Quit");
            return;
        }
        // Season selector when the title has 2+ seasons (all Cinemeta seasons of the show).
        std::vector<AnimeEpisode> episodes;
        std::vector<SeasonGroup> groups = animeDetailSeasonGroups(&episodes);
        const int groupCount = static_cast<int>(groups.size());
        // Open on the season of the AniList title that was picked (for example "Season 2").
        if (animeDetailState) {
            std::lock_guard<std::mutex> lk(animeDetailState->m);
            if (animeDetailState->pendingSeason > 0 && groupCount > 0) {
                for (int i = 0; i < groupCount; ++i) {
                    if (groups[static_cast<size_t>(i)].season == animeDetailState->pendingSeason) {
                        detailSeason = i;
                        detailSel = 0;
                        detailScroll = 0;
                        break;
                    }
                }
                animeDetailState->pendingSeason = 0;
            }
        }
        const bool hasSelect = groupCount > 1;
        const int seasonIdx = groupCount > 0 ? std::max(0, std::min(groupCount - 1, detailSeason)) : 0;
        int listY = rowY;
        if (hasSelect) {
            drawSeasonSelector(groups, seasonIdx, detailSeasonFocus, rx, 338, 540, 30);
            listY = 374;
        }
        if (groupCount == 0) {
            ui.textCenter("No episode list on AniList for this title. Check Official links.", kScreenW / 2, 430,
                          colors::textDim, 22);
            drawHint("X Change match   Left/Right Links   Minus Favorite   B Back   Plus Quit");
            return;
        }
        const SeasonGroup& group = groups[static_cast<size_t>(seasonIdx)];
        const int total = static_cast<int>(group.episodeIndexes.size());
        const int sel = std::max(0, std::min(total - 1, detailSel));
        const int scroll = std::max(0, std::min(detailScroll, std::max(0, total - kRowsEpisodes)));
        detailScroll = scroll;
        for (int r = 0; r < kRowsEpisodes; ++r) {
            const int i = scroll + r;
            if (i >= total) break;
            const AnimeEpisode& ep = episodes[static_cast<size_t>(group.episodeIndexes[static_cast<size_t>(i)])];
            const bool selected = (i == sel) && !(hasSelect && detailSeasonFocus);
            const int y = listY + r * 48;
            ui.roundRect(rx, y, rw, 42, 10, selected ? colors::panelHi : colors::row);
            if (selected) ui.roundRect(rx, y, 5, 42, 2, colors::accent);
            char code[24];
            std::snprintf(code, sizeof(code), "E%02d", ep.number);
            ui.text(code, rx + 16, y + 10, colors::accent, 17, true);
            const std::string name = ep.title.empty() ? ("Episode " + std::to_string(ep.number)) : ep.title;
            ui.text(fit(name, rw - 190, 18, selected), rx + 90, y + 9, colors::text, 18, selected);
            if (!ep.watchUrl.empty()) ui.textRight("Official", kScreenW - 28 - 16, y + 12, colors::good, 14, true);
            registerTouch(rx, y, rw, 42, TA_DetailEpisode, i);
        }
        drawHint(hasSelect
                     ? "A Play   Up/Down Episode   Left/Right Links   Up to Season (Left/Right Switch)   X Change match   B Back"
                     : "A Play episode   X Change match   Left/Right Links   Minus Favorite   Up/Down Move   B Back   Plus Quit");
        return;
    }

    // Official watch links from AniList (Crunchyroll, Netflix, HIDIVE, ...).
    if (linkCount == 0) {
        ui.textCenter("No official watch links are listed on AniList for this title.", kScreenW / 2, 430,
                      colors::textDim, 22);
        drawHint("Left/Right Episodes   X Change match   Minus Favorite   B Back   Plus Quit");
        return;
    }
    const int total = static_cast<int>(linkCount);
    const int sel = std::max(0, std::min(total - 1, detailLinkSel));
    const int scroll = std::max(0, std::min(detailLinkScroll, std::max(0, total - kRowsEpisodes)));
    detailLinkScroll = scroll;
    std::vector<AnimeWatchLink> rows;
    {
        std::lock_guard<std::mutex> lk(animeDetailState->m);
        const std::vector<AnimeWatchLink>& all = animeDetailState->detail.watchLinks;
        for (int r = 0; r < kRowsEpisodes; ++r) {
            const int i = scroll + r;
            if (i >= static_cast<int>(all.size())) break;
            rows.push_back(all[static_cast<size_t>(i)]);
        }
    }
    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
        const int i = scroll + r;
        const AnimeWatchLink& link = rows[static_cast<size_t>(r)];
        const bool selected = (i == sel);
        const int y = rowY + r * 48;
        ui.roundRect(rx, y, rw, 42, 10, selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(rx, y, 5, 42, 2, colors::accent);
        ui.text(fit(link.site, rw - 32, 17, selected), rx + 16, y + 2, colors::text, 17, selected);
        ui.text(fit(link.url, rw - 32, 14, false), rx + 16, y + 23, colors::textDim, 14);
        registerTouch(rx, y, rw, 42, TA_DetailLink, i);
    }
    drawHint("A Show link   X Change match   Left/Right Episodes   Minus Favorite   Up/Down Move   B Back   Plus Quit");
}

void App::Impl::renderAddons() {
    drawHeader("Add-ons", false);
    // Update pill (touch): fetch the online add-on list and reload every manifest.
    const int updW = 150, updX = kScreenW - 28 - updW, updY = 72;
    ui.roundRect(updX, updY, updW, 32, 16, colors::panelHi);
    ui.textCenter(addonsUpdating ? "Updating..." : "Update", updX + updW / 2, updY + 7,
                  colors::text, 16, true);
    registerTouch(updX, updY, updW, 32, TA_UpdateAddons);
    ui.text(fit("Enable or disable add-ons: streams, subtitles and the anime catalogue add-ons",
                updX - 12 - 28, 17, false),
            28, 74, colors::textDim, 17);
    if (addons.empty()) {
        ui.textCenter("No addons loaded. Press Y or tap Update to try again.", kScreenW / 2, 330,
                      colors::warn, 24);
        drawHint("Y Update   B Back   LB/RB Sections   Plus Quit");
        return;
    }
    const int total = static_cast<int>(addons.size());
    const int sel = std::max(0, std::min(total - 1, addonsSel));
    const int scroll = std::max(0, std::min(addonsScroll, std::max(0, total - kRowsAddons)));
    addonsScroll = scroll;
    for (int r = 0; r < kRowsAddons; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const AddonEntry& e = addons[static_cast<size_t>(i)];
        const bool selected = (i == sel);
        const int y = 108 + r * 60;
        ui.roundRect(28, y, kScreenW - 56, 54, 12,
                     selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(28, y, 6, 54, 3, colors::accent);
        const std::string name = e.manifest.name.empty() ? e.manifest.id : e.manifest.name;
        ui.text(fit(name, kScreenW - 56 - 48 - 120, 21, selected), 54, y + 13,
                e.enabled ? colors::text : colors::textDim, 21, selected);
        const int tx = kScreenW - 28 - 92, ty = y + 12;
        ui.roundRect(tx, ty, 64, 30, 15, e.enabled ? colors::accentSoft : SDL_Color{38, 38, 42, 255});
        ui.circle(e.enabled ? tx + 46 : tx + 18, ty + 15, 11,
                  e.enabled ? colors::accent : SDL_Color{150, 150, 150, 255});
        ui.text(e.enabled ? "ON" : "OFF", tx - 54, y + 17, e.enabled ? colors::good : colors::bad, 16, true);
        registerTouch(28, y, kScreenW - 56, 54, TA_AddonRow, i);
    }
    drawHint("A Toggle   Y Update   B Back   LB/RB Sections   Plus Quit");
}

void App::Impl::renderSources() {
    drawHeader("Sources", false);
    // Refresh pill (touch).
    const int refreshW = 116, refreshX = kScreenW - 28 - refreshW, refreshY = 74;
    ui.roundRect(refreshX, refreshY, refreshW, 36, 18, colors::panelHi);
    ui.textCenter("Refresh", refreshX + refreshW / 2, refreshY + 8, colors::text, 16, true);
    registerTouch(refreshX, refreshY, refreshW, 36, TA_RefreshSources);

    std::shared_ptr<SourcesState> st = sourcesState;
    if (!st) {
        ui.text(fit(sourceTitle, kScreenW - 56 - refreshW - 12, 22, true), 28, 78, colors::text, 22, true);
        ui.textCenter("No sources.", kScreenW / 2, 320, colors::textDim, 24);
        drawHint("B Back   LB/RB Sections   Plus Quit");
        return;
    }

    std::lock_guard<std::mutex> lk(st->m);
    int total = static_cast<int>(st->sources.size());
    const int titleW = kAnimeEdition ? (refreshX - 8 - 156 - 28 - 12) : (kScreenW - 56 - refreshW - 12);
    ui.text(fit(sourceTitle, titleW, 22, true), 28, 78, colors::text, 22, true);
    std::string info;
    if (st->stage == SourcesState::Fetching) {
        info = "Searching addons...";
        if (st->addonsTotal > 0) {
            info += " " + std::to_string(st->addonsDone) + "/" + std::to_string(st->addonsTotal);
        }
    } else if (st->stage == SourcesState::Verifying) {
        info = "Checking sources... " + std::to_string(st->progressDone) + "/" + std::to_string(st->progressTotal);
    } else if (kAnimeEdition) {
        // Vidiio Anime: only the page on screen is checked (10 links).
        const int pages = sourcePageCount(total);
        const int page = std::max(0, std::min(pages - 1, sourcesPage));
        const unsigned char pageState = sourcePageState(*st, page);
        if (total > 0 && pageState != 2) {
            info = "Checking page " + std::to_string(page + 1) + "...";
            if (pageState == 1) {
                const int first = sourcePageFirst(page, total);
                const int last = std::min(total, first + kAnimeSourcesPageSize);
                int answered = 0;
                for (int i = first; i < last; ++i) {
                    if (st->sources[static_cast<size_t>(i)].health.status != SourceStatus::CHECKING) {
                        ++answered;
                    }
                }
                info += " " + std::to_string(answered) + "/" + std::to_string(last - first);
            }
        } else {
            int working = 0;
            for (const StreamSource& s : st->sources) {
                if (s.health.status == SourceStatus::WORKING) ++working;
            }
            info = std::to_string(total) + (total == 1 ? " source" : " sources") + " · " +
                   std::to_string(working) + " working · " + animeAudioLabel(animePrefs.audio);
        }
    } else {
        int working = 0;
        for (const StreamSource& s : st->sources) {
            if (s.health.status == SourceStatus::WORKING) ++working;
        }
        info = std::to_string(total) + (total == 1 ? " source" : " sources") + " · " + std::to_string(working) +
               " working";
    }
    const std::string tag = sourceType == "series" ? "Series" : "Movie";
    ui.text(fit(tag + "  ·  " + info, 800, 17, false), 28, 114, colors::textDim, 17);
    const double resumeAt = progress.resumePosition(sourceId);
    if (resumeAt > 0.0) {
        ui.textRight("Resume at " + fmtTime(resumeAt), kScreenW - 28, 114, colors::accent, 17, true);
    }

    if (total == 0) {
        if (st->stage == SourcesState::Done) {
            if (!st->error.empty()) {
                ui.textCenter(fit(st->error, 1000, 24, false), kScreenW / 2, 310, colors::warn, 24);
                ui.textCenter("Press Y or tap Refresh to try again.", kScreenW / 2, 354, colors::textDim, 20);
                drawHint("Y Refresh   B Back   LB/RB Sections   Plus Quit");
            } else {
                ui.textCenter("No sources found.", kScreenW / 2, 310, colors::warn, 24);
                ui.textCenter("No enabled addon answered for this title.", kScreenW / 2, 354, colors::textDim, 20);
                drawHint("B Back   LB/RB Sections   Plus Quit");
            }
        } else {
            drawLoading("Searching addons...", kScreenW / 2, 320);
            drawHint("B Back   LB/RB Sections   Plus Quit");
        }
        return;
    }

    if (kAnimeEdition) {
        // Vidiio Anime: paged list, 10 links per page. Each page is checked on its own and
        // sorted when its check finishes: working links first, then the chosen audio first.
        const int pages = sourcePageCount(total);
        sourcesPage = std::max(0, std::min(pages - 1, sourcesPage));
        const int sel = std::max(0, std::min(total - 1, sourcesSel));
        const int first = sourcePageFirst(sourcesPage, total);

        // Page pill with arrows, left of the Refresh pill.
        const int pageW = 156, pageX = refreshX - 8 - pageW, pageY = 74;
        ui.roundRect(pageX, pageY, pageW, 36, 18, colors::panelHi);
        ui.textCenter("Page " + std::to_string(sourcesPage + 1) + " / " + std::to_string(pages),
                      pageX + pageW / 2, pageY + 8, colors::text, 16, true);
        ui.text("<", pageX + 14, pageY + 6, sourcesPage > 0 ? colors::accent : colors::textDim, 20, true);
        ui.text(">", pageX + pageW - 24, pageY + 6,
                sourcesPage + 1 < pages ? colors::accent : colors::textDim, 20, true);
        if (sourcesPage > 0) registerTouch(pageX, pageY, 44, 36, TA_SourcesPage, -1);
        if (sourcesPage + 1 < pages) registerTouch(pageX + pageW - 44, pageY, 44, 36, TA_SourcesPage, 1);

        const int rowX = 28;
        const int rowW = kScreenW - 56;
        const int rowH = 48;
        const int pitch = 52;
        const int rowTop = 138;
        const int nameX = 152;
        for (int r = 0; r < kAnimeSourcesPageSize; ++r) {
            const int i = first + r;
            if (i >= total) break;
            const StreamSource& s = st->sources[static_cast<size_t>(i)];
            const bool selected = (i == sel);
            const int y = rowTop + r * pitch;
            ui.roundRect(rowX, y, rowW, rowH, 10, selected ? colors::panelHi : colors::row);
            if (selected) ui.roundRect(rowX, y, 6, rowH, 3, colors::accent);
            SDL_Color badgeColor = colors::textDim;
            switch (s.health.status) {
                case SourceStatus::WORKING: badgeColor = colors::good; break;
                case SourceStatus::CHECKING: badgeColor = colors::warn; break;
                case SourceStatus::DEAD: badgeColor = colors::bad; break;
                default: badgeColor = colors::textDim; break;
            }
            // A torrent without a seeder count cannot be probed before playing: show its type
            // instead of "Unverified".
            const bool seedersUnknown =
                s.isTorrent && s.health.status == SourceStatus::UNKNOWN && s.health.note == "Torrent";
            ui.text(seedersUnknown ? "Torrent" : sourceStatusLabel(s.health.status), rowX + 18, y + 7,
                    badgeColor, 13, true);
            int chipSpace = 0;
            const ReleaseAudio tag = releaseAudioTag(s.serverName);
            if (tag != ReleaseAudio::Unknown) {
                const char* chipLabel = tag == ReleaseAudio::Dub
                                            ? "DUB"
                                            : (tag == ReleaseAudio::Sub
                                                   ? "SUB"
                                                   : (tag == ReleaseAudio::Dual ? "DUAL" : "OTHER"));
                const SDL_Color chipText = tag == ReleaseAudio::Dub
                                               ? colors::warn
                                               : (tag == ReleaseAudio::Sub
                                                      ? colors::accent
                                                      : (tag == ReleaseAudio::Dual ? colors::good
                                                                                   : colors::textDim));
                const int chipW = ui.textWidth(chipLabel, 12, true) + 16;
                const int chipX = rowX + rowW - 14 - chipW;
                ui.roundRect(chipX, y + (rowH - 20) / 2, chipW, 20, 10, colors::panel);
                ui.text(chipLabel, chipX + 8, y + (rowH - 20) / 2 + 3, chipText, 12, true);
                chipSpace = chipW + 10;
            }
            const int nameW = rowX + rowW - 18 - nameX - chipSpace;
            ui.text(fit(s.serverName, nameW, 19, selected), nameX, y + 4, colors::text, 19, selected);
            std::string line2;
            if (!s.health.note.empty() && !seedersUnknown) line2 += s.health.note;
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
            if (s.isTorrent && !seedersUnknown) {
                if (!line2.empty()) line2 += "  ·  ";
                line2 += "Torrent";
            }
            ui.text(fit(line2, nameW, 14, false), nameX, y + 27, colors::textDim, 14);
            registerTouch(rowX, y, rowW, rowH, TA_SourcesCard, i);
        }
        if (st->sources[static_cast<size_t>(sel)].isTorrent) {
            drawHint("A Play torrent   Left/Right Page   Y Refresh   X Download   B Back   Plus Quit");
        } else {
            drawHint("A Play   Left/Right Page   X Download   Y Refresh   Minus Favorite   B Back   Plus Quit");
        }
        return;
    }

    const int sel = std::max(0, std::min(total - 1, sourcesSel));
    const int scroll = std::max(0, std::min(sourcesScroll, std::max(0, total - kRowsSources)));
    sourcesScroll = scroll;
    const int rowX = 28;
    const int rowW = kScreenW - 56;
    const int nameX = 176;
    const int nameW = rowX + rowW - 20 - nameX;
    for (int r = 0; r < kRowsSources; ++r) {
        const int i = scroll + r;
        if (i >= total) break;
        const StreamSource& s = st->sources[static_cast<size_t>(i)];
        const bool selected = (i == sel);
        const int y = 146 + r * 70;
        ui.roundRect(rowX, y, rowW, 64, 12, selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(rowX, y, 6, 64, 3, colors::accent);
        SDL_Color badgeColor = colors::textDim;
        switch (s.health.status) {
            case SourceStatus::WORKING: badgeColor = colors::good; break;
            case SourceStatus::CHECKING: badgeColor = colors::warn; break;
            case SourceStatus::DEAD: badgeColor = colors::bad; break;
            default: badgeColor = colors::textDim; break;
        }
        // A torrent without a seeder count cannot be probed before playing: show its type
        // instead of "Unverified".
        const bool seedersUnknown =
            s.isTorrent && s.health.status == SourceStatus::UNKNOWN && s.health.note == "Torrent";
        ui.text(seedersUnknown ? "Torrent" : sourceStatusLabel(s.health.status), 48, y + 10, badgeColor,
                16, true);
        ui.text(fit(s.serverName, nameW, 21, selected), nameX, y + 7, colors::text, 21, selected);
        std::string line2;
        if (!s.health.note.empty() && !seedersUnknown) line2 += s.health.note;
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
        if (s.isTorrent && !seedersUnknown) {
            if (!line2.empty()) line2 += "  ·  ";
            line2 += "Torrent";
        }
        ui.text(fit(line2, nameW, 16, false), nameX, y + 37, colors::textDim, 16);
        registerTouch(rowX, y, rowW, 64, TA_SourcesCard, i);
    }

    if (st->sources[static_cast<size_t>(sel)].isTorrent) {
        drawHint("A Play torrent   Y Refresh   Minus Favorite   B Back   X Download   Plus Quit");
    } else {
        drawHint("A Play   X Download   Y Refresh   Minus Favorite   B Back   Plus Quit");
    }
}

void App::Impl::renderFavorites() {
    drawHeader("My List", false);
    const std::vector<FavoriteEntry> filtered = filteredFavorites();
    static const std::vector<std::string> kFilters(kFavoriteFilters, kFavoriteFilters + 3);
    drawChips(kFilters, favFilter, 76, favChipFocus, TA_FavFilter);
    if (filtered.empty()) {
        drawHeart(kScreenW / 2, 292, 46, SDL_Color{58, 58, 62, 255});
        ui.textCenter(editionFavoriteCount() == 0 ? "Your list is empty." : "Nothing in this filter.", kScreenW / 2, 386,
                      colors::textDim, 24);
        ui.textCenter(kAnimeEdition
                          ? "Press Minus on an anime or One Pace title to add it here, or tap the heart on Details."
                          : "Press Minus on a movie or show to add it here, or tap the heart button on Details.",
                      kScreenW / 2, 428, colors::textDim, 18);
        drawHint("Left/Right Filter   B Back   LB/RB Sections   Plus Quit");
        return;
    }
    std::vector<MediaItem> items;
    items.reserve(filtered.size());
    for (const FavoriteEntry& f : filtered) items.push_back(mediaFromFavorite(f));
    const int kCardW = 150, kGapX = 18;
    const int kCardH = kAnimeEdition ? 200 : 225;  // Vidiio Anime: room for the title under the poster
    const int kGapY = kAnimeEdition ? 42 : 14;
    const int x0 = (kScreenW - (kGridCols * kCardW + (kGridCols - 1) * kGapX)) / 2;
    int sel = favSel;
    int scroll = favScroll;
    float anim = favScrollAnim;
    drawPosterGrid(items, sel, scroll, anim, x0, 122, kGridCols, 2, kCardW, kCardH, kGapX, kGapY, TA_FavCard, 0);
    favSel = sel;
    favScroll = scroll;
    favScrollAnim = anim;
    // Remove (x) badge on each card; it follows the eased grid scroll.
    const int total = static_cast<int>(items.size());
    const int rowH = kCardH + kGapY;
    const int rowCount = (total + kGridCols - 1) / kGridCols;
    SDL_Rect favClip{0, 116, kScreenW, kContentBottom - 116};
    SDL_RenderSetClipRect(renderer, &favClip);
    for (int row = 0; row < rowCount; ++row) {
        const int cy = 122 + static_cast<int>(std::lround((static_cast<float>(row) - anim) * rowH)) + 20;
        if (cy < 110 || cy > kContentBottom + 20) continue;
        const bool fullyRow = cy - 14 >= 122 && cy + 14 <= kContentBottom;
        for (int c = 0; c < kGridCols; ++c) {
            const int i = row * kGridCols + c;
            if (i >= total) break;
            const int cx = x0 + c * (kCardW + kGapX) + kCardW - 20;
            ui.circle(cx, cy, 14, {0, 0, 0, 195});
            ui.line(cx - 6, cy - 6, cx + 6, cy + 6, 2, colors::text);
            ui.line(cx - 6, cy + 6, cx + 6, cy - 6, 2, colors::text);
            if (fullyRow) registerTouch(cx - 20, cy - 18, 38, 36, TA_FavRemove, i);
        }
    }
    SDL_RenderSetClipRect(renderer, nullptr);
    drawHint("A Open   Y/Min Remove   Left/Right Filter/Move   Up/Down Row   B Back   X Search");
}

void App::Impl::renderOsk() {
    ui.rect(0, kHeaderH, kScreenW, kContentBottom - kHeaderH, {10, 10, 12, 252});
    ui.text(oskTitle, 112, 86, colors::accent, 24, true);
    ui.textRight("On-screen keyboard", kScreenW - 112, 92, colors::textDim, 17);
    ui.roundRect(112, 120, kScreenW - 224, 50, 12, colors::panelHi);
    ui.rect(112, 120, 6, 50, colors::accent);
    const std::string shown = oskText.empty() ? std::string("Type a title...") : oskText + "_";
    ui.text(fit(shown, kScreenW - 224 - 40, 23, !oskText.empty()), 134, 132,
            oskText.empty() ? colors::textDim : colors::text, 23, !oskText.empty());

    const int keyW = 72, gap = 10, rowH = 56, rowGap = 10;
    const int gridW = 13 * keyW + 12 * gap;
    const int gx = (kScreenW - gridW) / 2;
    for (int r = 0; r < kOskLetterRows; ++r) {
        const int len = static_cast<int>(std::strlen(kOskRows[r]));
        for (int c = 0; c < len; ++c) {
            const int x = gx + c * (keyW + gap);
            const int y = 186 + r * (rowH + rowGap);
            const bool sel = (oskRow == r && oskCol == c);
            ui.roundRect(x, y, keyW, rowH, 8, sel ? colors::accent : colors::panel);
            std::string lbl(1, kOskRows[r][c]);
            if (lbl == " ") lbl = "Space";
            const int tw = ui.textWidth(lbl, 23, true);
            ui.text(lbl, x + (keyW - tw) / 2, y + 15, sel ? SDL_Color{12, 14, 20, 255} : colors::text, 23, true);
            registerTouch(x, y, keyW, rowH, TA_OskKey, r, c);
        }
    }
    const int actW = 180, actGap = 16;
    const int actTotal = kOskActionCount * actW + (kOskActionCount - 1) * actGap;
    const int ax0 = (kScreenW - actTotal) / 2;
    const int ay = 186 + kOskLetterRows * (rowH + rowGap) + 4;
    for (int c = 0; c < kOskActionCount; ++c) {
        const int x = ax0 + c * (actW + actGap);
        const bool sel = (oskRow == kOskLetterRows && oskCol == c);
        ui.roundRect(x, ay, actW, rowH, 12, sel ? colors::accent : colors::panel);
        const int tw = ui.textWidth(kOskActions[c], 21, true);
        ui.text(kOskActions[c], x + (actW - tw) / 2, ay + 15,
                sel ? SDL_Color{12, 14, 20, 255} : colors::text, 21, true);
        registerTouch(x, ay, actW, rowH, TA_OskAction, c);
    }
    drawHint("A Select key   X Backspace   Y Space   B Close   Plus Quit");
}

// File picker overlay for multi-file torrents. Shown once the metadata is known and before
// the stream is handed to mpv, so the chosen file is the first one mpv opens.
void App::Impl::renderTorrentFilePicker() {
    const TorrentStream::Status ts = TorrentStream::instance().status();
    ui.rect(0, 0, kScreenW, kScreenH, SDL_Color{0, 0, 0, 205});

    const int px = 140, py = 70, pw = kScreenW - 280, ph = 548;
    ui.roundRect(px, py, pw, ph, 18, colors::panel);
    ui.roundRect(px, py, 6, ph, 3, colors::accent);
    ui.text(torrentPickInPlayback ? "Switch video file" : "Choose a file to play", px + 36, py + 20,
            colors::accent, 26, true);
    const int count = static_cast<int>(torrentPickFiles.size());
    const int sel = std::max(0, std::min(count - 1, torrentPickSel));
    ui.textRight(std::to_string(sel + 1) + " / " + std::to_string(count), px + pw - 136, py + 28,
                 colors::textDim, 17, true);
    // Cancel button (touch).
    const int cancelW = 92, cancelX = px + pw - 28 - cancelW, cancelY = py + 18;
    ui.roundRect(cancelX, cancelY, cancelW, 34, 17, colors::panelHi);
    ui.textCenter("Cancel", cancelX + cancelW / 2, cancelY + 8, colors::text, 16, true);
    registerTouch(cancelX, cancelY, cancelW, 34, TA_TorrentFileCancel);
    if (!ts.name.empty()) {
        ui.text(fit(ts.name, pw - 72, 17, false), px + 36, py + 56, colors::textDim, 17);
    }

    const int rowH = 58, rowGap = 6;
    const int listY = py + 88;
    const int scroll = std::max(0, std::min(torrentPickScroll, std::max(0, count - kRowsTorrentFiles)));
    torrentPickScroll = scroll;
    for (int r = 0; r < kRowsTorrentFiles; ++r) {
        const int i = scroll + r;
        if (i >= count) break;
        const TorrentStream::FileEntry& fe = torrentPickFiles[static_cast<size_t>(i)];
        const bool selected = (i == sel);
        const int y = listY + r * (rowH + rowGap);
        ui.roundRect(px + 28, y, pw - 56, rowH, 12, selected ? colors::panelHi : colors::row);
        if (selected) ui.roundRect(px + 28, y, 6, rowH, 3, colors::accent);
        std::string name = fe.path;
        std::string folder;
        const size_t slash = fe.path.find_last_of('/');
        if (slash != std::string::npos) {
            name = fe.path.substr(slash + 1);
            folder = fe.path.substr(0, slash);
        }
        const std::string sizeText = strutil::humanSize(fe.size);
        const int sizeW = ui.textWidth(sizeText, 16, true);
        ui.text(fit(name, pw - 56 - 6 - 48 - sizeW - 20, 20, selected), px + 50, y + 7, colors::text, 20, selected);
        ui.textRight(sizeText, px + pw - 52, y + 10, selected ? colors::text : colors::textDim, 16, true);
        // Second line: folder, marker for the engine's default pick, non-video warning.
        std::vector<std::string> parts;
        if (!folder.empty()) parts.push_back(folder);
        if (i == torrentPickCurrent) {
            parts.push_back("playing now");
        } else if (i == torrentPickDefault) {
            parts.push_back("default file");
        }
        if (!fe.isVideo) parts.push_back("not a video type");
        std::string sub;
        for (const std::string& part : parts) {
            if (!sub.empty()) sub += "  ·  ";
            sub += part;
        }
        if (sub.empty()) sub = name;
        ui.text(fit(sub, pw - 56 - 6 - 48, 15, false), px + 50, y + 34, colors::textDim, 15);
        registerTouch(px + 28, y, pw - 56, rowH, TA_TorrentFile, i);
    }
    if (count > kRowsTorrentFiles) {
        ui.textRight("Up / Down: " + std::to_string(count) + " files in this torrent", px + pw - 36,
                     listY + kRowsTorrentFiles * (rowH + rowGap) - 2, colors::textDim, 14);
    }
    drawHintRow(torrentPickInPlayback ? "A Switch   Up/Down Move   B Close" : "A Play   Up/Down Move   B Cancel",
                px + 36, pw - 72, py + ph - 46);
}

void App::Impl::renderPlayer() {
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
    } else if (playerError.empty() && !(torrentActive && torrentPickOpen)) {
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
        } else {
            drawLoading("Loading stream...", kScreenW / 2, 330);
        }
    }

    // Multi-file torrent: file picker before mpv opens the stream, or while playing.
    if (torrentActive && torrentPickOpen) {
        renderTorrentFilePicker();
        return;
    }

    if (!playerError.empty()) {
        ui.roundRect(240, 270, 800, 180, 16, colors::panel);
        ui.gradient(240, 270, 800, 4, colors::accent, colors::accent2);
        ui.textCenter("Playback failed", kScreenW / 2, 292, colors::bad, 26, true);
        ui.textCenter(fit(playerError, 740, 20, false), kScreenW / 2, 338, colors::text, 20);
        ui.textCenter("Press B to go back", kScreenW / 2, 398, colors::textDim, 18);
        return;
    }

    // mpv is waiting for network data (slow Wi-Fi): say so, so the frozen picture does
    // not look like a crash. Only after the first frame: until then the screen shows
    // "Loading stream...".
    if (playerError.empty() && player.hasVideoFrame() && !player.isPaused() && player.isBuffering()) {
        const int bw = 200, bh = 44;
        const int bx = (kScreenW - bw) / 2, by = 92;
        ui.roundRect(bx, by, bw, bh, 22, {0, 0, 0, 200});
        ui.circle(bx + 30, by + bh / 2, 6, colors::accent);
        ui.text("Buffering...", bx + 50, by + 11, colors::text, 20, true);
    }

    if (playerLocked) {
        // Lock message: playback continues; hold A or touch for 1.5 s to unlock.
        // The message fades out after a few seconds and comes back while the unlock gesture is held.
        const float msgAlpha = unlockHold > 0.0f ? 1.0f : std::max(0.0f, std::min(1.0f, lockMsgTimer / 0.6f));
        if (msgAlpha <= 0.01f) return;
        auto fade = [msgAlpha](SDL_Color c) {
            c.a = static_cast<Uint8>(std::max(0.0f, std::min(255.0f, static_cast<float>(c.a) * msgAlpha)));
            return c;
        };
        const SDL_Color fg = fade(colors::text);
        const SDL_Color dim = fade(colors::textDim);
        const int pw = 480, ph = 156;
        const int px0 = (kScreenW - pw) / 2, py0 = kScreenH - ph - 40;
        ui.roundRect(px0, py0, pw, ph, 18, fade({12, 12, 14, 228}));
        const int cx = px0 + 46, cy = py0 + 66;
        ui.line(cx - 10, cy - 6, cx - 10, cy - 20, 4, fg);
        ui.line(cx + 10, cy - 6, cx + 10, cy - 20, 4, fg);
        ui.line(cx - 10, cy - 20, cx + 10, cy - 20, 4, fg);
        ui.roundRect(cx - 16, cy - 6, 32, 26, 5, fg);
        ui.circle(cx, cy + 5, 4, fade({30, 30, 32, 255}));
        ui.text("Screen locked", px0 + 88, py0 + 24, fg, 26, true);
        ui.text("Hold A or touch and hold to unlock", px0 + 88, py0 + 62, dim, 18);
        const int barX = px0 + 88, barY = py0 + 102, barW = pw - 88 - 28;
        const float frac = std::max(0.0f, std::min(1.0f, unlockHold / 1.5f));
        ui.roundRect(barX, barY, barW, 8, 4, fade({52, 52, 56, 255}));
        if (frac > 0.0f) ui.roundRect(barX, barY, std::max(8, static_cast<int>(barW * frac)), 8, 4, fade(colors::accent));
        ui.text("Playback continues while locked", px0 + 88, py0 + 118, dim, 15);
        return;
    }

    // Tap the video to show or hide the controls; buttons drawn later take priority.
    registerTouch(0, 0, kScreenW, kScreenH, TA_PlayerToggleHud);
    const bool paused = player.isPaused();
    const bool multiFileTorrent = torrentActive && torrentLoaded && torrentHasMultiFiles;
    if (showHud || paused || subMenuOpen || audioMenuOpen) {
        // Top bar.
        ui.rect(0, 0, kScreenW, 66, {0, 0, 0, 180});
        ui.circle(46, 33, 20, {255, 255, 255, 36});
        ui.line(42, 22, 32, 33, 3, colors::text);
        ui.line(42, 44, 32, 33, 3, colors::text);
        ui.line(32, 33, 50, 33, 3, colors::text);
        registerTouch(22, 9, 48, 48, TA_PlayerBack);
        ui.text(fit(playerTitle, 760, 21, true), 82, 9, colors::text, 21, true);
        ui.text(fit(playerSub, 760, 15, false), 82, 37, colors::textDim, 15);
        const bool ccOn = subtitleIndex >= 0 || embeddedSubId >= 0;
        const int ccX = kScreenW - 92;
        ui.roundRect(ccX, 14, 60, 38, 19, ccOn ? withAlpha(colors::accent, 230) : SDL_Color{255, 255, 255, 36});
        ui.textCenter("CC", ccX + 30, 23, ccOn ? colors::onAccent : colors::text, 17, true);
        registerTouch(ccX, 10, 66, 46, TA_PlayerSubtitles);
        // Audio button: opens the audio track picker for the loaded stream.
        const int audioX = ccX - 12 - 76;
        ui.roundRect(audioX, 14, 76, 38, 19, SDL_Color{255, 255, 255, 36});
        ui.textCenter("Audio", audioX + 38, 23, colors::text, 17, true);
        registerTouch(audioX, 10, 82, 46, TA_PlayerAudio);
        if (multiFileTorrent) {
            // Files button: opens the torrent file picker without leaving the player.
            const int fx = audioX - 12 - 86;
            ui.roundRect(fx, 14, 86, 38, 19, SDL_Color{255, 255, 255, 36});
            ui.textCenter("Files", fx + 43, 23, colors::text, 17, true);
            registerTouch(fx, 10, 92, 46, TA_PlayerFiles);
        }

        // Bottom control panel.
        const int barTop = 558;
        ui.rect(0, barTop, kScreenW, kScreenH - barTop, {0, 0, 0, 185});
        const double dur = std::max(0.0, player.duration());
        double pos = std::max(0.0, player.position());
        if (dur > 0.0 && pos > dur) pos = dur;
        const double frac = dur > 0.0 ? pos / dur : 0.0;
        const int sx0 = 40, sx1 = kScreenW - 40, sy10 = 574;
        ui.roundRect(sx0, sy10, sx1 - sx0, 5, 2, {90, 90, 94, 255});
        const int fillW = static_cast<int>((sx1 - sx0) * std::max(0.0, std::min(1.0, frac)));
        if (fillW > 0) ui.roundRect(sx0, sy10, fillW, 5, 2, colors::accent);
        ui.circle(sx0 + fillW, sy10 + 2, 7, colors::text);
        ui.text(fmtTime(pos), sx0, 588, colors::textDim, 15, true);
        if (dur > 0.0) {
            ui.textRight(fmtTime(dur), sx1, 588, colors::textDim, 15, true);
        } else {
            ui.textRight("Live", sx1, 588, colors::textDim, 15, true);
        }

        const int cy = 636;
        const int centers[6] = {kScreenW / 2 - 275, kScreenW / 2 - 165, kScreenW / 2 - 55,
                                kScreenW / 2 + 55,  kScreenW / 2 + 165, kScreenW / 2 + 275};
        // 0: Back.
        ui.circle(centers[0], cy, 25, {255, 255, 255, 38});
        ui.line(centers[0] + 5, cy - 10, centers[0] - 6, cy, 3, colors::text);
        ui.line(centers[0] + 5, cy + 10, centers[0] - 6, cy, 3, colors::text);
        registerTouch(centers[0] - 32, cy - 32, 64, 64, TA_PlayerBack);
        // 1: -10 s.
        ui.circle(centers[1], cy, 25, {255, 255, 255, 38});
        ui.textCenter("-10", centers[1], cy - 10, colors::text, 16, true);
        registerTouch(centers[1] - 32, cy - 32, 64, 64, TA_PlayerBack10);
        // 2: Play / Pause (big).
        ui.circle(centers[2], cy, 34, {255, 255, 255, 235});
        if (paused) {
            drawPlayTriangle(ui, centers[2] - 8, cy - 13, 17, 26, {20, 20, 22, 255});
        } else {
            ui.roundRect(centers[2] - 10, cy - 12, 7, 24, 2, {20, 20, 22, 255});
            ui.roundRect(centers[2] + 3, cy - 12, 7, 24, 2, {20, 20, 22, 255});
        }
        registerTouch(centers[2] - 40, cy - 40, 80, 80, TA_PlayerPlay);
        // 3: +10 s.
        ui.circle(centers[3], cy, 25, {255, 255, 255, 38});
        ui.textCenter("+10", centers[3], cy - 10, colors::text, 16, true);
        registerTouch(centers[3] - 32, cy - 32, 64, 64, TA_PlayerFwd10);
        // 4: Subtitles.
        ui.circle(centers[4], cy, 25, ccOn ? withAlpha(colors::accent, 220) : SDL_Color{255, 255, 255, 38});
        ui.textCenter("CC", centers[4], cy - 10, ccOn ? colors::onAccent : colors::text, 16, true);
        registerTouch(centers[4] - 32, cy - 32, 64, 64, TA_PlayerSubtitles);
        // 5: Lock screen.
        ui.circle(centers[5], cy, 25, {255, 255, 255, 38});
        ui.line(centers[5] - 8, cy - 2, centers[5] - 8, cy - 10, 3, colors::text);
        ui.line(centers[5] + 8, cy - 2, centers[5] + 8, cy - 10, 3, colors::text);
        ui.line(centers[5] - 8, cy - 10, centers[5] + 8, cy - 10, 3, colors::text);
        ui.roundRect(centers[5] - 12, cy - 2, 24, 18, 4, colors::text);
        ui.circle(centers[5], cy + 6, 3, {30, 30, 32, 255});
        registerTouch(centers[5] - 32, cy - 32, 64, 64, TA_PlayerLock);

        ui.textCenter(multiFileTorrent ? "A Pause   B Stop   X Subtitles   ZL Audio   Y HUD   ZR Files   LB Skip Intro   RB Next   Minus Lock"
                                       : "A Pause   B Stop   X Subtitles   ZL Audio   Y HUD   LB Skip Intro   RB Next   Minus Lock",
                      kScreenW / 2, 690, SDL_Color{170, 170, 170, 255}, 13);
    }

    if (audioWarnLogged) {
        ui.roundRect(kScreenW / 2 - 470, 74, 940, 36, 10, {48, 32, 12, 235});
        ui.textCenter(fit(std::string("No sound: no audio device. Quit and hold R on a game to start ") + kAppName +
                              " in full mode.",
                          900, 18, true),
                      kScreenW / 2, 83, colors::warn, 18, true);
    } else if (hudNoticeTimer > 0.0f && !hudNotice.empty()) {
        const std::string notice = fit(hudNotice, 800, 20, true);
        const int w = ui.textWidth(notice, 20, true) + 40;
        const int x = (kScreenW - w) / 2;
        ui.roundRect(x, 80, w, 38, 10, {0, 0, 0, 210});
        ui.rect(x, 80, 4, 38, colors::accent);
        ui.text(notice, x + 20, 88, colors::text, 20, true);
    }

    if (paused) {
        ui.roundRect(kScreenW / 2 - 130, 330, 260, 64, 16, colors::panel);
        ui.rect(kScreenW / 2 - 130, 330, 260, 4, colors::accent);
        ui.textCenter("Paused", kScreenW / 2, 348, colors::text, 28, true);
    }

    if (sourceType == "series" && skipIntro.visible() && !paused) {
        const int bx = kScreenW - 300, by = 84, bw = 264, bh = 54;
        ui.roundRect(bx, by, bw, bh, 14, {16, 18, 24, 235});
        ui.roundRect(bx, by, 6, bh, 3, colors::accent);
        ui.text("Skip Intro", bx + 22, by + 7, colors::text, 22, true);
        ui.text("Press LB or tap", bx + 22, by + 32, colors::textDim, 15);
        registerTouch(bx, by, bw, bh, TA_PlayerSkipIntro);
    }

    if (upNext.phase() == upnext::Phase::Showing && !paused) {
        int ns = 0, ne = 0;
        std::string nName;
        std::string nextArc;
        const bool nextArcCard = computeNextArc(nextArc, ns, ne, nName);
        if (nextArcCard || computeNextEpisode(ns, ne, nName)) {
            const int pw = 400;
            const int ph = nextArcCard ? 168 : 148;
            const int px0 = kScreenW - pw - 28, py0 = nextArcCard ? 384 : 404;
            ui.roundRect(px0, py0, pw, ph, 16, {16, 18, 24, 240});
            ui.rect(px0, py0, pw, 4, colors::accent);
            ui.text(nextArcCard ? "Next Arc" : "Up Next", px0 + 20, py0 + 12, colors::accent, 22, true);
            std::string line1, line2;
            if (nextArcCard) {
                // One Pace arc end: the arc name, then its first episode (E01 ...).
                line1 = nextArc;
                char code[16];
                std::snprintf(code, sizeof(code), "E%02d", ne);
                line2 = std::string(code) + (nName.empty() ? std::string() : "  " + nName);
            } else {
                line1 = upnext::seasonEpisodeCode(ns, ne) + (nName.empty() ? std::string() : "  " + nName);
            }
            ui.text(fit(line1, pw - 40, 20, true), px0 + 20, py0 + 42, colors::text, 20, true);
            int countdownY = py0 + 74;
            if (nextArcCard) {
                ui.text(fit(line2, pw - 40, 15, false), px0 + 20, py0 + 68, colors::textDim, 15);
                countdownY = py0 + 89;
            }
            ui.text("Playing in " + std::to_string(upNext.remainingSeconds()) + " s", px0 + 20, countdownY,
                    colors::textDim, nextArcCard ? 16 : 18);
            const int btnY = py0 + ph - 46;
            ui.roundRect(px0 + 18, btnY, 170, 34, 17, colors::accent);
            ui.textCenter(nextArcCard ? "Next Arc" : "Play now", px0 + 103, btnY + 8, colors::onAccent, 16, true);
            registerTouch(px0 + 18, btnY, 170, 34, TA_UpNextPlay);
            ui.roundRect(px0 + pw - 138, btnY, 120, 34, 17, {50, 50, 54, 255});
            ui.textCenter("Dismiss", px0 + pw - 78, btnY + 8, colors::text, 16, true);
            registerTouch(px0 + pw - 138, btnY, 120, 34, TA_UpNextDismiss);
        }
    }

    if (player.isEof() && !paused) {
        int ns = 0, ne = 0;
        std::string nName;
        if (!computeNextEpisode(ns, ne, nName)) {
            ui.textCenter("Ended - returning to sources...", kScreenW / 2, 136, colors::warn, 22);
        }
    }

    if (subMenuOpen || audioMenuOpen) {
        const bool audioMenu = audioMenuOpen;
        const int total = audioMenu ? audioMenuRowCount() : subtitleRowCount();
        const int visible = std::min(total, 8);
        const int pw = 560, rowH = 38, headH = 46, footH = 30;
        const int ph = headH + visible * rowH + footH;
        const int px0 = kScreenW - pw - 28, py0 = 78;
        const int sel = audioMenu ? audioMenuSel : subMenuSel;
        const int scroll = std::max(0, std::min(audioMenu ? audioMenuScroll : subMenuScroll,
                                                std::max(0, total - visible)));
        ui.roundRect(px0, py0, pw, ph, 14, {16, 18, 24, 245});
        ui.rect(px0, py0, pw, 4, colors::accent);
        ui.text(audioMenu ? "Audio" : "Subtitles", px0 + 20, py0 + 12, colors::text, 22, true);
        ui.textRight("Close", px0 + pw - 20, py0 + 16, colors::textDim, 16);
        registerTouch(px0 + pw - 84, py0 + 6, 70, 34, audioMenu ? TA_AudioClose : TA_SubClose);
        const int activeRow = audioMenu ? audioMenuActiveRow() : activeSubtitleRow();
        for (int r = 0; r < visible; ++r) {
            const int i = scroll + r;
            if (i >= total) break;
            const int ry = py0 + headH + r * rowH;
            const bool rowSelected = (i == sel);
            if (rowSelected) ui.roundRect(px0 + 8, ry, pw - 16, rowH - 4, 8, colors::panelHi);
            std::string label = audioMenu ? audioMenuRowLabel(i) : subtitleRowLabel(i);
            if (i > 0 && i == activeRow) label = "* " + label;
            ui.text(fit(label, pw - 44, 18, rowSelected), px0 + 22, ry + 6,
                    rowSelected ? colors::text : colors::textDim, 18, rowSelected);
            registerTouch(px0 + 8, ry, pw - 16, rowH - 4, audioMenu ? TA_AudioRow : TA_SubRow, i);
        }
        const int footY = py0 + headH + visible * rowH + 4;
        ui.text(audioMenu ? "A Select   ZL Close" : "A Select   ZL Audio", px0 + 20, footY, colors::textDim, 15);
        ui.textRight(std::to_string(sel + 1) + " / " + std::to_string(total), px0 + pw - 20, footY,
                     colors::textDim, 15);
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
