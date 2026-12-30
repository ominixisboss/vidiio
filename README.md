# Vidiio 🍿

**Vidiio** is a high-performance, native streaming media player built with **Jetpack Compose for TV**, **ExoPlayer / Media3**, and **Kotlin Coroutines**. It brings Movies, TV Shows, Anime, and Live TV together into a fast, D-Pad remote optimized interface for Fire TV, Google TV, Android TV, and mobile devices.

---

## ✨ Features & Highlights

### 🎬 Universal Content Hub
* **Movies & TV Shows:** Trending titles, top-rated lists, popular shelves, and instant search powered by TMDb, Trakt, and Simkl metadata.
* **Anime Experience:** Integrated AniList metadata, episode guides, and automatic English audio/subtitles for dual-audio anime.
* **Live TV & EPG Grid:** Interactive time-grid TV Guide with channel logos, live badges, and Xtream Codes IPTV API integration.

### 🏷️ Smart Stream Link Badges & Provider Filter Chips
* **Horizontal Provider Filter Bar:** Filter stream links on the details page with 1 tap (`All`, `PlavioHD`, `PenguPlay`, `Torrentio`, `KnightCrawler`, `CyberFlix`, `Comet`, `MediaFusion`, `Knaben`...).
* **Provider Badges:** Visual colored badges for **`PlavioHD`**, **`PenguPlay`**, **`Torrentio`**, **`KnightCrawler`**, **`CyberFlix`**, **`Comet`**, **`MediaFusion`**, **`Knaben`**, **`TorrentGalaxy`**, **`1337x`**, **`YTS`**.
* **Quality & Audio Badges:** Visual tags for **`4K UHD`**, **`DV`** (Dolby Vision), **`HDR`**, **`Atmos 7.1`**, **`REMUX`**, **`RD+ Cached`**, and live seeders count.
* **Host Domain Transparency:** Displays exact domain (`hd.plavio.site`, `pengu.uk`, `torrentio.strem.fun`) on every stream link.
* **CAM / TS Rip Filter:** Toggle in Playback Settings automatically hides low-quality CAM and theater recordings.

### 🍿 Bundled Stremio Addons & Stream Integration
* **Bundled Addons:** Pre-configured with authenticated **PenguPlay** (`pengu.uk`), **PlavioHD** (`hd.plavio.site`), Torrentio, KnightCrawler, CyberFlix, Comet, MediaFusion, **One Pace Source One (Official)** and **One Pace Source Two (Fan Made)**, **FreeClaw** (`freeclaw.duckbuck812.workers.dev`) and **Moviezz** (`moviezz.pxxl.pro`) out-of-the-box.
* **Prioritize Settings Toggles:** Enable **"Prioritize PlavioHD links"** or **"Prioritize Pengu links"** under **Settings -> Addons** to list their streams at the top.
* **Community Addon Store:** Browse and install community Stremio addons with 1 tap.
* **Add from Computer/Phone:** Paste addon manifest links or M3U playlists remotely from any phone or PC browser using a local URL and 4-digit PIN.
* **Select Sources Modal:** Gear button modal on Details Screen lists all scrapers and stream addons with active checkboxes.

### ⏩ Skip Intro, Up Next Overlay & Speed Scrubbing
* **Skip Intro Button:** `[ Skip Intro (+85s) ]` overlay button jumps past intros with 1 click.
* **Up Next Episode Countdown:** Smooth 10-second `Up Next: S02 E02` overlay card at episode end with `[ Play now ]` and `[ Cancel ]` buttons.
* **Remote Speed Scrubbing:** Holding D-Pad Right/Left on TV remote cycles through 2x, 4x, 8x, 16x speed scrubbing.

### 📺 Interactive EPG Timeline Grid & Xtream Codes IPTV
* **EPG Timeline Grid:** View live TV shows in a full-screen time grid (`7:00 PM`, `7:30 PM`, `8:00 PM`...) with channel logos and live indicator badges.
* **Xtream Codes API:** Log in with your IPTV provider via Server URL, Username & Password in Settings -> Live TV.

### 🛡️ Built-in International VPN (1-Tap Connection)
* **1-Tap Global Server Nodes:** Encrypt scrapers, streams, and live TV traffic through built-in fast proxy/VPN locations:
  * 🇺🇸 **Charlotte, NC** (United States)
  * 🇨🇦 **Montreal** (Canada)
  * 🇬🇧 **London** (United Kingdom)
  * 🇩🇪 **Frankfurt** (Germany)
  * 🇯🇵 **Tokyo** (Japan)

### 👤 User Profiles & Kids Mode
* **Isolated Watch History:** Separate Watchlists, Continue Watching, and playback history per profile.
* **Kids Mode Filtering:** Filters catalogs and live feeds to family-friendly, G/PG, Animation, and Disney/Cartoon content.
* **Profile Switcher UI:** Convenient profile selection and creation dialogs with custom avatar colors.

### ℹ️ About Vidiio & Build Info
* **Main Settings Category:** Dedicated **About Vidiio** card displaying build status **`v2.1.2 (Build 27)`** and interactive app info dialog.

---

## 📦 APK Downloads & Releases

Pre-compiled production APKs are available on the [GitHub Releases](https://github.com/ominixisboss/vidiio/releases) page:

* **`vidiio-v2.1.2-universal.apk`** — Universal APK compatible with all Fire TV Sticks, Google TV, Android TV boxes, and phones.
* **`vidiio-v2.1.2-arm64-v8a.apk`** — 64-bit APK for Fire TV 4K, Shield TV, and modern Android TV devices.
* **`vidiio-v2.1.2-armeabi-v7a.apk`** — 32-bit APK for Fire TV Stick Lite and legacy devices.
* **`vidiio-v2.1.2-x86_64.apk`** — x86_64 APK for Android TV emulators and PC Android builds.

---

## 🛠️ Building from Source

### Prerequisites
* **Android Studio Ladybug (2024.2.1+)** or newer.
* **JDK 17**.
* **Android SDK 35 / API 37 Build Tools**.

### Build Commands
```bash
# Clone the repository
git clone https://github.com/ominixisboss/vidiio.git
cd vidiio

# Build Debug APK
./gradlew app:assembleDebug

# Build Release APKs
./gradlew app:assembleRelease
```

---

## 📜 License
Made with ❤️ by OOZI for family and friends. Powered by Jetpack Compose & Kotlin.
