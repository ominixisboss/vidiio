# Vidiio 2.1.1 Release Notes 🚀

**Release Version:** `v2.1.1` (Build 26)
**Target SDK:** Android 14 (API 37) | **Min SDK:** Android 7.0 / Fire OS 6 (API 24)
**Release Date:** December 28, 2026

---

## 🛠️ What's Fixed in Vidiio 2.1.1

### 1. ✅ The In-App Update Button Now Works
- **The Update button did nothing:** pressing it closed the dialog and stopped the download before it started. It now downloads the APK in the background and opens the system installer.
- **Progress and errors:** the dialog shows a progress bar with a percentage. If the download fails, it shows the error and Update can be pressed again.
- **Install permission:** on Android 8 and newer, the button says "Allow installs" until Vidiio is allowed to install apps. After you come back from Settings, the download starts by itself.
- **Keeps downloading:** the download runs inside the app, not the dialog, so closing the dialog does not stop it.
- **Check for updates:** Settings > "Check for updates" now offers an update again even if it was skipped earlier with "Don't show again".

### 2. 📲 The Update Picks the APK That Fits Your Device
- **Right APK for your device:** the updater now downloads the APK split that matches the installed app's ABI (arm64-v8a, armeabi-v7a or x86_64). It only uses the universal APK when no split matches the device. Before, it always downloaded the 117 MB universal APK.
- **Safe download:** the APK is saved as a `.part` file first, checked for size, then renamed before the system installer opens.

### 3. ⚠️ Installing 2.1.1 Over an Older Build
- **One manual install:** builds up to 2.1.0 have the old Update button that cannot finish an update. Install this 2.1.1 APK once by hand (pick the file for your device below). After that, future updates work from inside the app.
- **Same signing key:** these APKs are signed with the same key as 2.1.0, so they install over it and keep My List, watch progress, downloads and settings.

---

## 📦 Shipped 2.1.1 APK Files

| APK Name | Target Devices | Size |
| :--- | :--- | :--- |
| **`vidiio-v2.1.1-universal.apk`** | All Fire TV Sticks, Google TV, Android TV Boxes & Phones | 117.1 MB |
| **`vidiio-v2.1.1-arm64-v8a.apk`** | 64-bit Fire TV 4K / Max, Shield TV, Modern Android TV & Phones | 33.0 MB |
| **`vidiio-v2.1.1-armeabi-v7a.apk`** | 32-bit Fire TV Stick Lite / 3rd Gen / Legacy TV Sticks | 33.5 MB |
| **`vidiio-v2.1.1-x86_64.apk`** | Android x86_64 TV Emulators / PC Android OS | 34.2 MB |

**SHA-256:**
- `vidiio-v2.1.1-arm64-v8a.apk`: `12c6ea50596dbeae1b7f45007926694b3a43bc48d0b4489b519285999b503b59`
- `vidiio-v2.1.1-armeabi-v7a.apk`: `8032df0c5b81f15ce965dc98c0e8b999ad5826f55be6d973c2f23a50caa5eef5`
- `vidiio-v2.1.1-universal.apk`: `e6b8a4107275f15239923831e6b7b02ecc2becf311a6b50b4879c75a96f6be7c`
- `vidiio-v2.1.1-x86_64.apk`: `d287b772a93dde5349c9bda4a2abb86ff525408f952090e0ef54329cf7f53377`

---

## 🌐 Source Code & Releases

- **GitHub Repository:** [github.com/ominixisboss/vidiio](https://github.com/ominixisboss/vidiio)
