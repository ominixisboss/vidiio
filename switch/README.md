# Vidiio for Nintendo Switch

A homebrew NRO port of the Vidiio Android app. It keeps the same source pipeline as the
phone app but uses Stremio's open catalogues and addons directly, so no TMDB API key is
needed.

What it does:

- **Browse and search** films and series with Cinemeta (Stremio's official catalogue addon),
  with poster thumbnails (JPEG, PNG and WebP images).
- **Continue Watching**: watch progress is saved on the SD card like the Android app
  (saved after 30 seconds, removed at 92 %). Open **Continue** on the Home screen to resume.
- **Find streams** from the same Stremio addons the Android app bundles, including the
  HDHub direct-stream addon (PixelDrain/R2 links).
- **Check every source** before you pick it: each direct link is probed for a media
  response, and results are sorted like the Android app: working direct links first, then
  torrents, then unverified, then dead.
- **Play** with libmpv: hardware video decoding (Switch NVTEGRA decoder for H.264/HEVC,
  software fallback), Switch audio output, English audio/subtitle preference like Android.
- **Subtitles** from the bundled subtitle addons (OpenSubtitles v3, SubSource). The best
  English track is selected automatically; press **X** in the player to open the subtitle
  list and choose Off or any found track.
- **Up Next** and **Skip Intro** for series, as in the Android player: the next episode
  plays automatically at the end of an episode, with a 10 second "Up Next" card, and a
  "Skip Intro" button (+85 s) appears near the start of an episode.

## Controls

| Screen | Button | Action |
| --- | --- | --- |
| Home | Left / Right | Switch tabs: Popular Movies, Popular Series, Continue Watching |
| Home | Up / Down | Move selection |
| Home | A | Open the selected film / series (or resume an entry) |
| Home | X | Search (opens the Switch keyboard) |
| Home | Y | Addons list (turn addons on or off) |
| Detail | A | Fetch sources for the selected episode |
| Sources | A | Play the selected direct link |
| Sources | Y | Fetch and check sources again |
| Sources | B | Back |
| Player | A | Pause / resume |
| Player | B | Stop and go back to the source list |
| Player | X | Open the subtitle list (Off or any found track) |
| Player | LB | Skip Intro (while the button is shown) |
| Player | RB | Play the next episode now |
| Player | Y | Show or hide the controls overlay (dismisses Up Next while shown) |
| Player | Left / Right | Seek back / forward 10 seconds |
| Player | Up / Down | Volume up / down |
| Any | + | Quit the app |

Torrent (magnet) results are listed but marked as not playable: the Switch app has no
torrent engine. Only direct HTTP(S) and HLS links play.

## Launch in full mode (important for audio)

Launch the app in **application mode**: hold **R** while starting any installed game and
keep holding it until the homebrew menu opens, then start Vidiio. In applet mode (started
from the Album icon):

- the Switch closes its audio service, so **Vidiio plays video without sound** and shows
  a warning in the player;
- less memory is available.

## Build locally (devkitPro)

The Switch needs a libmpv and FFmpeg build that can read video over the network and has
the NVTEGRA hardware decoder. Stock devkitPro `switch-ffmpeg`/`switch-libmpv` cannot; this
project uses the prebuilt packages from the wiliwili v0.1.0 release, which enable HTTPS
through mbedTLS and the Switch hardware decoder.

In the devkitPro MSYS2 shell (or the `devkitpro/devkita64` container):

```bash
dkp-pacman -S --needed switch-dev switch-sdl2 switch-sdl2_ttf switch-curl switch-mbedtls \
  switch-libplacebo switch-liblua51 switch-mesa switch-freetype switch-zlib switch-bzip2 \
  switch-libass switch-libfribidi switch-libarchive switch-harfbuzz switch-dav1d \
  switch-pkg-config switch-libpng switch-libjpeg-turbo switch-libwebp

base=https://github.com/xfangfang/wiliwili/releases/download/v0.1.0
curl -sLO $base/switch-ffmpeg-7.1-1-any.pkg.tar.zst
curl -sLO $base/switch-libmpv-0.36.0-3-any.pkg.tar.zst
dkp-pacman -U --noconfirm switch-ffmpeg-7.1-1-any.pkg.tar.zst switch-libmpv-0.36.0-3-any.pkg.tar.zst

cd switch
make -j$(nproc)
```

The result is `switch/vidiio.nro`.

### GitHub Actions

`.github/workflows/switch-nro.yml` builds the NRO on every push that touches `switch/`.
The workflow needs nothing from your machine; it publishes the compiler log and, when the
build succeeds, `vidiio.nro` to the `switch-build` branch of this repository:

```bash
git fetch origin switch-build
git show origin/switch-build:build-info.txt     # commit, run id, status
git show origin/switch-build:build.log | tail   # compiler output
git show origin/switch-build:vidiio.nro > vidiio.nro
```

## Install on the Switch

1. Copy `vidiio.nro` to the SD card as `sdmc:/switch/vidiio.nro`.
2. Hold **R** on any installed game and keep holding it until the homebrew menu opens.
3. Start Vidiio from the homebrew menu (this is application mode: full memory, sound).

## Logs

The app writes `sdmc:/switch/vidiio.log` on every run. It records:

- startup steps: launch mode, romfs, sockets, SDL, renderer name, GL version, UI font,
  controller
- network errors: failed addon manifests, stream requests, catalogues and curl errors
- source checks: each direct link with its status, note, latency and host
- subtitles: tracks found and the selected track
- player: mpv options, audio output (ao_hos or null), hwdec state, video and audio codec,
  first frame and render time, buffer size changes, dropped frames, end of file

At each start the old log is moved to `sdmc:/switch/vidiio.prev.log`, so the last two runs
are kept. Query strings and fragments (`?...`, `#...`) in URLs are removed before writing.
Send `vidiio.log` (and `vidiio.prev.log` when the app restarted after the failure) to
report a problem.

Files the app writes on the SD card: `sdmc:/switch/vidiio_progress.json` (watch progress),
`sdmc:/switch/vidiio_poster_*.bin` (poster image cache) and `sdmc:/switch/vidiio_sub_a/b.*`
(the loaded subtitle file).

## Host unit tests (no Switch needed)

The portable core lives in `switch/source/core` and builds on a PC with MSVC:

```bat
switch\tests\run_host_tests.cmd
```

The tests cover manifest parsing, the stream-to-source mapping (including HDHub links),
Cinemeta catalogues/episodes, the source verification rules, sorting and retry behaviour,
the log, subtitle addon parsing and fan-out, the watch-progress thresholds, next-episode /
Up Next / Skip Intro logic, and the poster cache helpers.

## Limitations

- Torrent magnets are listed but cannot be played (no torrent client on Switch).
- The Android app's extra scrapers (non-addon sites) are not ported; streams come from the
  Stremio addons only.
- Subtitles use mpv's default renderer on the video frame (no subtitle style or delay
  settings yet).
- Source checks run on the console: a probe uses a 2047-byte ranged request, so slow hosts
  can take a few seconds to settle.
