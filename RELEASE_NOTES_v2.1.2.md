# Vidiio 2.1.2 Release Notes 🚀

**Release Version:** `v2.1.2` (Build 27)
**Target SDK:** Android 14 (API 37) | **Min SDK:** Android 7.0 / Fire OS 6 (API 24)
**Release Date:** December 30, 2026

---

## 🌟 What's New in Vidiio 2.1.2

### 1. 🔎 Search As You Type
- **Live results:** Search now runs while you type, after a short pause. You no longer need to press Search for each new word.
- **No flashing loader:** old results stay on screen while the next search loads. Late answers for old text are thrown away.
- **Clear errors:** when the network is down or the server fails, Search shows a plain message ("Could not reach the server. Check your connection and try again." or "Search failed (server error 500).") instead of "Error: ...".
- **Clear button and keyboard:** the X button clears the text and resets the Movies / TV Shows filter. Pressing Search on the keyboard closes it.

### 2. 🏴‍☠️ One Pace Sources Fixed
- **Manifest files repaired:** the two bundled One Pace add-ons always use their correct manifest addresses. A saved add-on list with an old One Pace address or a missing One Pace source is fixed when it loads.
- **Fresh manifests on demand:** One Pace shelves, One Pace details and Play on a One Pace episode now refresh both One Pace manifests first, so a stale or broken manifest no longer leaves One Pace with no sources. If a refresh fails, the cached manifest or a built-in fallback keeps One Pace working.
- **"OUTDATED" text removed:** the Source One name and description no longer say "OUTDATED" or point to another add-on. Source One shows as "One Pace Source One (Official)" with the clean One Piece description.

### 3. ▶️ Better Playback & Source Checks
- **Checks by real bytes:** source checks now look at the first bytes of a link. Real video files, HLS playlists and DASH manifests pass, while ZIP files, pictures and web pages are blocked before playback.
- **Fewer false "dead link" results:** a slow first byte is tried again, and a host that refuses a Range request gets a second try without it.
- **Mixed-case source headers fixed:** headers from a source now replace defaults correctly instead of being sent twice.
- **FFmpeg decoders added:** AC3, EAC3, DTS, TrueHD and video formats the device has no decoder for now play through bundled FFmpeg decoders.
- **Container fallback:** if a link fails to open in one format, the player tries it as another format (HLS, DASH, or a file) before moving on.

### 4. 📲 Updating from 2.1.1
- **In-app update works:** open the app and accept the update prompt, or use Settings > "Check for updates". Vidiio downloads the APK that fits your device and opens the system installer.
- **Same signing key:** these APKs are signed with the same key as 2.1.1, so they install over it and keep My List, watch progress, downloads and settings.

---

## 📦 Shipped 2.1.2 APK Files

| APK Name | Target Devices | Size |
| :--- | :--- | :--- |
| **`vidiio-v2.1.2-universal.apk`** | All Fire TV Sticks, Google TV, Android TV Boxes & Phones | 137.1 MB |
| **`vidiio-v2.1.2-arm64-v8a.apk`** | 64-bit Fire TV 4K / Max, Shield TV, Modern Android TV & Phones | 37.8 MB |
| **`vidiio-v2.1.2-armeabi-v7a.apk`** | 32-bit Fire TV Stick Lite / 3rd Gen / Legacy TV Sticks | 38.2 MB |
| **`vidiio-v2.1.2-x86_64.apk`** | Android x86_64 TV Emulators / PC Android OS | 39.9 MB |

**SHA-256:**
- `vidiio-v2.1.2-arm64-v8a.apk`: `ca9eff61e1041777159da45bc7509e5e0bc5cf2521f38809de6ef148a56af3e0`
- `vidiio-v2.1.2-armeabi-v7a.apk`: `bb517cb0b462bc18a3ce2c593557b46d8e55fa8f68e05692cb7c5ac6de1b2a20`
- `vidiio-v2.1.2-universal.apk`: `8c5bcffa076167cc29e10529c8ec61e92235215e0778d20ada37a147716e81c4`
- `vidiio-v2.1.2-x86_64.apk`: `c1f70741439ec2d5daa8628db96c331bf15067dbe58cf54329519dd07a8608f6`

---

## 🌐 Source Code & Releases

- **GitHub Repository:** [github.com/ominixisboss/vidiio](https://github.com/ominixisboss/vidiio)
