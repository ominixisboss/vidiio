// Build edition of the Switch app.
//
// Two NROs are built from this code:
//  - Vidiio: Home, Movies, TV Shows, Anime, Search and Library (the full app).
//  - Vidiio Anime: a Switch-only NRO for One Pace and anime. It has a Home screen with
//    One Pace, Trending Anime, Popular Anime and My List shelves, the Anime section
//    (One Pace and AniList tabs), an anime and One Pace Search, Library, and four
//    Switch-only themes (Straw Hat, Grand Line, Gear Five, Sunny).
// The flag is set by the Makefile ("make anime"): -DVIDIIO_ANIME_EDITION=1.
#pragma once

#if defined(VIDIIO_ANIME_EDITION) && VIDIIO_ANIME_EDITION
constexpr bool kAnimeEdition = true;
constexpr const char* kAppName = "Vidiio Anime";
constexpr const char* kDataDir = "sdmc:/switch/vidiio";  // all SD card data of the app
constexpr const char* kLogPath = "sdmc:/switch/vidiio/vidiio-anime.log";
constexpr const char* kThemePath = "sdmc:/switch/vidiio/anime_theme.txt";
constexpr const char* kBootTagline = "One Pace and anime";
constexpr const char* kSearchPlaceholder = "Search anime and One Pace...";
constexpr const char* kDefaultThemeId = "STRAW";
#else
constexpr bool kAnimeEdition = false;
constexpr const char* kAppName = "Vidiio";
constexpr const char* kDataDir = "sdmc:/switch/vidiio";  // all SD card data of the app
constexpr const char* kLogPath = "sdmc:/switch/vidiio/vidiio.log";
constexpr const char* kThemePath = "sdmc:/switch/vidiio/theme.txt";
constexpr const char* kBootTagline = "Loading addons...";
constexpr const char* kSearchPlaceholder = "Search movies, TV shows and anime...";
constexpr const char* kDefaultThemeId = "RED";
#endif
