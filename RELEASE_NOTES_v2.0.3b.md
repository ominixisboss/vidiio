# Vidiio 2.0.3b Beta Release Notes 🚀

**Release Version:** `v2.0.3b` (Beta Build - Build 24)  
**Target SDK:** Android 14 (API 37) | **Min SDK:** Android 7.0 / Fire OS 6 (API 24)  
**Release Date:** November 28, 2026  

---

## 🌟 What's New in Vidiio 2.0.3b Beta

### 1. 🍿 Bundled PlavioHD & Authenticated PenguPlay Integrations
- **Built-in PlavioHD Addon:** Pre-configured PlavioHD addon (`https://hd.plavio.site/u/5zP1MPHJmrtERopyN56FZg/manifest.json`) aggregating 50+ providers (*4KHDHub, 4KMirror, AniZone, Castle, Cinejoy, Codestream, MovieBox, VegaMovies, SoraStream, UHDMovies*, etc.).
- **Built-in Authenticated PenguPlay Addon:** Pre-configured authenticated PenguPlay addon (`https://pengu.uk/...`).
- **Listed in Select Sources & Settings:** PlavioHD and PenguPlay are permanently listed in the **Select Sources** modal on movie/show details pages and under **Settings -> Scrapers & Sources**.
- **Prioritize Toggles:** Added **"Prioritize PlavioHD links"** and **"Prioritize Pengu links"** switch toggles under **Settings -> Addons** to list their streams at the top.

### 2. 🎨 Redesigned Stream Cards & Provider Filter Chips
- **Horizontal Provider Filter Chips Bar:** Added pill filter chips right above stream lists (`↻` Reset, **`All`**, **`PlavioHD`**, **`PenguPlay`**, **`Torrentio`**, **`KnightCrawler`**, **`CyberFlix`**, **`Comet`**, **`MediaFusion`**, **`Knaben`**, **`TorrentGalaxy`**, **`1337x`**, **`YTS`**). Tapping a chip filters the list instantly.
- **Redesigned Stream Cards:** Clean rounded cards (`16.dp` corners) displaying:
  - Line 1: Bold Title (`Love, Death & Robots 2019 Cinezo 1080p`)
  - Line 2: Subtitle & Episode Info (`Love, Death & Robots S02E01 1080p`)
  - Line 3: Host Domain & Quality Badges (`PlavioHD • hd.plavio.site • 4K UHD • 42.2 GB`)

### 3. 🏷️ Provider Source Badges & Domain Display
- **Provider Badges:** Visual colored badges on every link: **`PlavioHD`**, **`PenguPlay`**, **`Torrentio`**, **`KnightCrawler`**, **`CyberFlix`**, **`Comet`**, **`MediaFusion`**, **`Knaben`**, **`TorrentGalaxy`**, **`1337x`**, **`YTS`**.
- **Host Domain Labels:** Displays exact host domain (e.g. `hd.plavio.site`, `pengu.uk`, `torrentio.strem.fun`) directly on all stream items.

### 4. ⏩ Skip Intro, Up Next Overlay & Speed Scrubbing
- **`[ Skip Intro (+85s) ]` Button:** Overlay button jumps past intros (+85s) with 1 click.
- **Auto-Play Next Episode Countdown:** Smooth 10-second `Up Next: S02 E02` overlay card at episode end with `[ Play now ]` and `[ Cancel ]` buttons.
- **Remote Speed Scrubbing:** Holding D-Pad Right/Left on TV remote cycles through 2x, 4x, 8x, 16x speed scrubbing.

### 5. 📺 Interactive EPG Timeline Grid & Xtream Codes IPTV
- **EPG Timeline Grid:** View live TV shows in a full-screen time grid (`7:00 PM`, `7:30 PM`, `8:00 PM`...) with channel logos and live indicator badges.
- **Xtream Codes IPTV:** Log in via Server URL, Username & Password in Settings -> Live TV.

### 6. 🚫 CAM / Theater Recording Filter
- Toggle setting under **Playback Settings** (`Filter Out CAM / TS Rips`) automatically hides low-quality CAM, HDCAM, and Telesync theater recordings.

### 7. ℹ️ About Vidiio Section & Build Info
- Dedicated **About Vidiio** category card on the main Settings screen displaying build status **`v2.0.3b (Build 24)`** and an interactive info dialog with GitHub links.

---

## 📦 Shipped 2.0.3b Beta APK Files

| APK Name | Target Devices | Size |
| :--- | :--- | :--- |
| **`vidiio-v2.0.3b-universal.apk`** | All Fire TV Sticks, Google TV, Android TV Boxes & Phones | **117 MB** |
| **`vidiio-v2.0.3b-arm64-v8a.apk`** | 64-bit Fire TV 4K / Max, Shield TV, Modern Android TV & Phones | **32.9 MB** |
| **`vidiio-v2.0.3b-armeabi-v7a.apk`** | 32-bit Fire TV Stick Lite / 3rd Gen / Legacy TV Sticks | **33.4 MB** |
| **`vidiio-v2.0.3b-x86_64.apk`** | Android x86_64 TV Emulators / PC Android OS | **34.1 MB** |

---

## 💻 Local File Locations

- **Universal APK:** `C:\Users\Roberto Jr\AndroidStudioProjects\vidiio\vidiio-v2.0.3b-universal.apk`
- **64-Bit ARM APK:** `C:\Users\Roberto Jr\AndroidStudioProjects\vidiio\vidiio-v2.0.3b-arm64-v8a.apk`
- **Release Directory:** `C:\Users\Roberto Jr\AndroidStudioProjects\vidiio\release\`

---

## 🌐 Source Code & Releases

- **GitHub Repository:** [github.com/ominixisboss/vidiio](https://github.com/ominixisboss/vidiio)
- **Git Release Tag:** `v2.0.3b`
