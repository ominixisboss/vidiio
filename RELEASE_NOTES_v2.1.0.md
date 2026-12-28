# Vidiio 2.1.0 Release Notes 🚀

**Release Version:** `v2.1.0` (Build 25)
**Target SDK:** Android 14 (API 37) | **Min SDK:** Android 7.0 / Fire OS 6 (API 24)
**Release Date:** December 28, 2026

---

## 🌟 What's New in Vidiio 2.1.0

### 1. 🍿 More Bundled Add-ons: FreeClaw, Moviezz and Two One Pace Sources
- **FreeClaw and Moviezz:** Both add-ons now ship inside the app and load without setup.
- **One Pace Source One (Official):** Uses the fedew04 manifest (`fedew04.github.io/OnePaceStremio`).
- **One Pace Source Two (Fan Made):** Uses the e6ip manifest (`onepace.e6ip.com`).
- **Clear Labels:** Add-on names show the source in Home rows, the Anime page and the add-on lists. The Source One details title now reads **One Pace** (the "OUTDATED" banner is removed).
- **Bundled Streams Work:** Streams from the bundled add-ons now reach the source picker and the player fallback list. A slow add-on no longer hides the other add-ons' streams.

### 2. 🏠 Home Rows on First Launch
- **Faster Start:** Home now loads the bundled add-on rows on a cold start. Before, slow DNS and TLS lookups made them wait for a pull-to-refresh.
- **Longer Timeouts for Home:** Home manifests get 25 seconds and Home catalogues get 12 seconds. Stream, subtitle, meta and live lookups keep the short limit.
- **Shared Manifest Fetches:** In-flight manifest fetches are shared, and the app no longer runs two Home loads at the same time.

### 3. 📅 Season Drop-down Menu (TV and Phone)
- **New Season Picker:** The season tab row on the details page is now a drop-down menu. It shows the current season name, such as an One Pace arc.
- **Add-on Season Names:** Seasons use the names the add-on sends. One Pace's own arc names now show in the menu.

### 4. ⚙️ New Source Selector
- **Every Stream Add-on Listed by Name:** The gear button now lists every installed stream add-on (bundled ones too), with one row per add-on.
- **One Press Per Row:** Each row flips on or off with one press. The last enabled source stays on, so the list is never empty.
- **One Pace Trackers:** Magnets now keep the trackers the add-on sends (One Pace sends 38), then add the public trackers.

### 5. 🎮 Android TV Remote Focus
- **Season Menu:** On Android TV, the remote puts focus on the selected season item inside the drop-down menu.
- **Source Selector:** On Android TV, the remote puts focus on the first row of the source selector.
- **Player Sources Panel:** Stream badges and health marks are back inside the stream card.

### 6. 🎮 Vidiio for Nintendo Switch (Homebrew NRO)
The Switch app in `switch/` got the same work and more:
- **Bundled Add-ons:** FreeClaw, Moviezz and both One Pace sources are in the Switch add-on list. The Switch hides streams over 4 GB.
- **Anime Page:** AniList catalogue with episodes and official watch links.
- **Menus, Search and Downloads:** On-screen keyboard fallback for Search, plus menus for anime, downloads and search.
- **Torrent Streaming:** UDP trackers, MSE/PE encryption, more peers per piece, prefetch of head and tail, and playable FFmpeg formats.
- **My List and Continue Watching:** Remove items, plus player lock, touch layout and Android-style layout.
- **Subtitles:** Embedded subtitles show in the CC picker, auto-select when add-ons have none, and load from a local file.
- **Themes and Controls:** Colour themes, smoother controller menus, and a picker for multi-file torrents.

---

## 📦 Shipped 2.1.0 APK Files

| APK Name | Target Devices | Size |
| :--- | :--- | :--- |
| **`vidiio-v2.1.0-universal.apk`** | All Fire TV Sticks, Google TV, Android TV Boxes & Phones | 117.0 MB |
| **`vidiio-v2.1.0-arm64-v8a.apk`** | 64-bit Fire TV 4K / Max, Shield TV, Modern Android TV & Phones | 33.0 MB |
| **`vidiio-v2.1.0-armeabi-v7a.apk`** | 32-bit Fire TV Stick Lite / 3rd Gen / Legacy TV Sticks | 33.5 MB |
| **`vidiio-v2.1.0-x86_64.apk`** | Android x86_64 TV Emulators / PC Android OS | 34.2 MB |

---

## 🌐 Source Code & Releases

- **GitHub Repository:** [github.com/ominixisboss/vidiio](https://github.com/ominixisboss/vidiio)
