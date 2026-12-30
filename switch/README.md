# Vidiio for Nintendo Switch

A homebrew NRO port of the Vidiio Android app. It keeps the same source pipeline as the
phone app but uses Stremio's open catalogues and addons plus AniList and Nami Catalogs.
Cinemeta, AniList and the Nami Catalogs add-on cover anime titles; when the Cinemeta
search finds no match, TMDB (same key as the Android app) supplies the IMDb id.

Two NROs are built from this folder:

- `vidiio.nro`: the full app (Home, Movies, TV Shows, Anime, Search, Library).
- `vidiio-anime.nro`: **Vidiio Anime**, a Switch-only One Pace and anime NRO (see
  [Vidiio Anime](#vidiio-anime-switch-only-nro)).

What it does:

- **Layout like the Android app**: a colour theme with poster cards, chips, a hero carousel
  and a bottom navigation bar: Home, Movies, TV Shows, Anime, Search and Library (My List,
  Downloads, Add-ons, Settings). **LB / RB** switch sections. Each theme has two accent
  colours: gradients (header strip, shelf bars, hero banner, buttons, progress bars, the
  loading bar) run from the accent to the second colour, and a soft accent glow sits on the
  hero banners.
- **Home**: like the Android home page: a Featured hero carousel, Continue Watching (from
  the watch-progress store on the SD card, saved after 30 seconds, completed at 92 %),
  Popular Movies, Popular TV Shows, Trending Anime and My List shelves. **Y** or the touch
  X button removes the selected Continue Watching item. Playback resumes from the saved
  point for direct links and torrent streams.
- **Movies and TV Shows**: Cinemeta catalogues with category tabs (Popular, New Releases,
  2025 and genres). Left / Right switches category.
- **Anime**: the first tab is the **One Pace** section (see below); the other tabs are
  AniList (the same public API the Android anime page uses): Trending, Popular,
  Top Rated, This Season, Next Season, Airing, plus genre tabs (Action, Romance, Comedy,
  Fantasy, Drama, Sci-Fi). After them come the 11 catalogues of the **Nami Catalogs** add-on:
  Kitsu Trending, Kitsu Popular, Kitsu Top Rated, Kitsu Season, Kitsu Upcoming, Kitsu Movies,
  Nami Popular, Nami Seasonal, Nami Trending, Nami Top Rated and Nami Movies. AniList and
  Nami Catalogs are built-in catalogue add-ons ("AniList Anime" and "Nami Catalogs"): both
  are listed on the Add-ons screen and can be turned on or off there. A Nami catalogue loads
  from the add-on's server when its tab opens (press **A** on the error notice to try again).
  Opening a Nami title first reads its Nami meta for the AniList id, then opens the AniList
  details page below; the IMDb link in that meta (for example tt2560140 for Attack on Titan)
  becomes the stream match without a Cinemeta title search. Opening an anime title
  shows its AniList details, the episode list (with episode titles and an "Official" mark
  when AniList lists a streaming page) and an "Official links" tab with the legal streaming
  services for that title (for example Crunchyroll, Netflix, HIDIVE). Left / Right switches
  between the two tabs; **A** on a link shows the full URL (the Switch has no browser, so
  open it on another device). In the background the title is matched to its Cinemeta (IMDb)
  entry, so **A** on an episode still asks the stream add-ons for sources, and My List,
  subtitles and Up Next work the same as for other titles. When the Cinemeta search finds
  no match, TMDB search supplies the IMDb id (the Cinemeta episode list and the stream
  add-ons still use the IMDb id); TMDB is not used when Cinemeta already matches. When no
  match is found on Cinemeta or TMDB, the page says so and the official links stay
  available. **X** or the **Change match** button opens a TMDB results card (up to 6
  results, shows and films, best title match first). Pick one with **A** or a tap to use
  its IMDb id instead of the automatic match; a pick without an IMDb id shows a notice.
  The pick replaces the match right away (episode list and streams follow it) and is
  saved in `sdmc:/switch/vidiio/anime_matches.json`, so the next open of that AniList
  title uses it without searching Cinemeta or TMDB again. **B** or a tap outside closes
  the card. When the match has episodes, the
  episode list covers every season of the matched Cinemeta entry (specials and empty
  placeholder seasons are skipped; AniList has one entry per season, so Jujutsu Kaisen
  shows Seasons 1-3 with 24, 23 and 12 episodes): each season
  is one group in the season selector, the season of the AniList title you picked opens
  first, episode names come from Cinemeta, and AniList titles and "Official" marks fill
  the episodes of the opened season. The episode count on the tab is the total for all
  seasons. Airing titles with no episode count yet list the episodes that have aired.
- **One Pace**: its own section as the first Anime tab. It loads the catalogues of the two
  bundled One Pace addons, Source One and Source Two (P2P): One Pace (both
  sources), Muhn Pace, Onigashima Paced, and Shaved Egghead & Kuma Cut. Source One is the
  older fedew04 add-on, whose manifest points to onepace.e6ip.com (Source Two, the current
  One Pace P2P add-on). Any "OUTDATED" text in its name or description is cleaned away,
  so titles show "One Pace" and the clean One Pace description. Each title opens
  the normal Details page with the addon's own meta: every One Piece arc is a season
  (Romance Dawn, Orange Town, ... with the Specials first), the synopsis and poster come
  from the addon, and the episode rows show the arc-local episode number (E01, E02, ...).
  **A** on an episode asks only the One Pace addons for streams, using the addon's own
  video id (for example `RO_1`); watch progress, Continue Watching and Up Next work like
  any other series. The app keeps both One Pace manifest URLs in the add-on list (cached
  or online) and refreshes the two manifests from their canonical URLs on every One Pace
  source request (`https://fedew04.github.io/OnePaceStremio/manifest.json` and
  `https://onepace.e6ip.com/eyJkZWJyaWRTZXJ2aWNlcyI6W3sic2VydmljZSI6InAycCJ9XX0=/manifest.json`),
  so a stale add-on list or a manifest that failed at boot does not leave One Pace with no
  sources. If the addon that serves a title is turned off in Library > Add-ons, the
  section shows a notice instead of opening it, and a One Pace add-on turned off stays
  off for the One Pace source refresh.
- **Season selector**: the Details page of a TV show, a One Pace title or an anime title
  with two or more seasons shows a season bar (`<  Season 1  >`) above the episodes.
  Press **Up** at the first episode (or tap the `<` / `>` arrows) to focus it, **Left / Right**
  switches seasons, and **A** or **Down** goes back into the episode list. The episode list
  only shows the episodes of the selected season.
- **Search**: a search tab with a search bar. Press **A** or **X** to open the Switch
  keyboard. If the system keyboard cannot open (some applet-mode firmware versions or
  emulators), an in-app on-screen keyboard opens instead (A types the selected key, X
  backspace, Y space, B closes and keeps the text). The in-app keyboard searches while
  you type, after a short pause. It searches movies, TV shows (Cinemeta) and anime
  (AniList) at the same time. Filter chips: All, Movies, TV Shows, Anime (Left / Right).
- **Find streams** from the same Stremio addons the Android app bundles, including the
  HDHub direct-stream addon (PixelDrain/R2 links), plus the bundled FreeClaw and Moviezz
  addons and the two One Pace addons (Source One and Source Two (P2P)).
  Every addon is asked at the same time and its links join the Sources list as soon as it
  answers, so slow addons (PenguPlay, FreeClaw, Moviezz) no longer hold up the list.
- **Check every source** before you pick it: each direct link is probed for a media
  response (up to 10 probes in parallel, 8 s per probe; a second probe for an inconclusive
  answer gets 10 s; Vidiio Anime checks one page of 10 links at a time), and results are
  sorted like the Android app: working direct links first, then torrents, then unverified,
  then dead. The first bytes decide what a link is, not its
  URL suffix or Content-Type: MP4/MOV, MKV/WebM, AVI, FLV, MPEG-TS, MPEG-PS, Ogg, ASF/WMV
  and MP3 are recognised by their magic bytes, HLS playlists by their `#EXTM3U` header
  (even with no `.m3u8` in the URL), and DASH manifests (`<MPD`) are listed as unverified
  "DASH". A host that refuses a Range request (HTTP 400/403/405/416/501) is asked again
  with a plain GET. Timeouts, HTTP 401/403/408/429/5xx and network errors stay unverified
  and get one more probe (401/403 excepted); a link that answers on the retry turns
  working. An add-on torrent that reports 0 seeders is dropped from the list; a torrent
  with no seeder count shows a neutral "Torrent" badge. Direct links that report a size
  over 4 GB are left out: the Switch player cannot play them. Links that are web pages,
  HTML/JSON/XML, archives (ZIP, RAR, 7z, gzip), pictures, PDFs (for example Moviezz
  HubCloud pages, which lead to ZIP downloads) or a broken playlist are marked dead with a
  reason, and pressing A on one shows a notice instead of opening the player.
- **Play** with libmpv: hardware video decoding (Switch NVTEGRA decoder for H.264/HEVC,
  software fallback), Switch audio output, English audio/subtitle preference like Android.
  Proxy headers from add-ons (User-Agent, Referer, ...) reach mpv with commas escaped, so
  browser User-Agent and Accept values that contain commas stay intact (Moviezz HLS links
  need this).
  The player uses FFmpeg's demuxers and decoders, so MKV, MP4, AVI, MOV, MPEG-TS, FLV,
  WMV and other FFmpeg formats load and play whatever the file is called. If a stream loads
  with no video track (an audio-only link), it fails after 5 seconds with a clear message
  instead of a black screen. If a stream loads but shows no picture (15 seconds for a
  direct link, 45 seconds for a torrent stream), the player logs it and retries the same
  position with software decoding. If there still is no picture after 60 more seconds, it
  shows a clear error instead of a black screen.   In both editions the player treats a
  stream that has loaded, drawn frames and then makes no playback progress for 8 s as
  failed. Tiny position steps cannot hold that off: the stall timer counts wall time and
  only a real forward step (at least a quarter of the time it took) takes time off it, so
  a stream that moves 0.02 s every 7 s still fails after about 8 s. While mpv waits for
  its network cache (slow Wi-Fi), the stream counts as buffering, not stalled: it gets
  45 s of buffering before failover, and the player shows a "Buffering..." sign instead of
  a frozen picture. A mode change keeps the other timer: a brief buffering report cannot
  reset the 8 s stall timer, and a brief playing step cannot reset the 45 s buffering
  timer. Real progress takes credit off both. Leaving the player, starting a new episode
  or picking a source manually clears the stall state and ends an open buffering log
  line. The log notes when buffering starts and ends (`stall guard: buffering
  started at ...` / `stall guard: buffering ended after ...`). When a stream fails
  to load or fails while playing (network error, bad file, unsupported codec, dead
  torrent, stall or long buffering), `vidiio.nro` switches to the next working direct
  source, up to 3 times, before it stops on the error card; the Sources selection follows
  the stream being tried, and a stall or long-buffering failover uses the same 3-switch
  cap (its switch notice still says "Stream failed."). One stream that plays with progress
  for 60 s clears that 3-switch count, so switches far apart in a long movie do not add
  up; a manual source pick also clears it. Vidiio Anime has no 3-switch cap:
  it keeps using the checked sources and checking the next page (see **Best stream**
  above). On a stall the live position is saved first, and in both editions the next
  source starts from it; the position is kept while failover tries sources that fail to
  load and while Vidiio Anime auto-play checks the next page. In Vidiio Anime a stalled
  or long-buffering stream counts against a failover budget of 4 switches per playback
  session: when it is used up, the app stops on the Sources list with a notice ("Streams
  kept stalling or buffering. Pick another source.") instead of checking more pages. One
  stream that plays with progress for 60 s clears the budget, so stalls far apart in a
  long episode do not add up; a stream that stalls soon after loading does not clear it.
  The HUD notice on a Vidiio Anime switch says why
  ("Stream stalled.", "Stream buffered too long.", "Stream failed." or "Audio does not
  match.").
- **Themes**: 10 colour themes in Library > Settings (Red, Blue, Green, Purple, Orange, Teal,
  Pink, Indigo, Gold, Mono), matching the Android app's colour themes. Left/Right changes
  the theme and the whole layout changes at once. The choice is saved to
  `sdmc:/switch/vidiio/theme.txt` and loaded at the next start. The Switch-only Vidiio
  Anime NRO also offers 6 extra themes (Straw Hat, Grand Line, Gear Five, Sunny, Funimation
  - purple to pink on deep violet - and HiDive - orange to gold on navy) and starts on
  Straw Hat. The Settings theme row shows a two-tone swatch for each theme (accent and
  second accent).
- **Smooth loading**: posters fade in over about 0.22 s the first time they are shown
  instead of popping in, and a poster that is still loading shows a soft pulsing
  placeholder in the theme colours. The poster cache prefetches posters a few cards ahead
  on the Home rails and two rows ahead in poster grids (Browse, Anime, Search, My List),
  keeps up to 160 poster textures in memory, and does not fade a poster a second time
  when you scroll back to it. Two poster workers download images in parallel. Lists show
  poster-shaped loading placeholders (skeletons) with a sliding accent bar, and short loads
  use the same sliding bar under the text (episodes, anime details, TMDB results, stream
  start). Labels go through a text texture cache: each label is drawn once and reused, so
  scrolling and animations do not rebuild text on every frame.
- **Controller-friendly menus**: Left/Right repeats while held (long rails and grids),
  lists and the Home rails glide between cards instead of jumping, screens fade in softly,
  and the hint line shows a small badge for each button (A, B, X, Y, Minus, LB/RB,
  Left/Right, Up/Down).
- **Downloads**: press **X** on a direct source to download it to
  `sdmc:/switch/vidiio/downloads/`. Library > Downloads shows progress, pause/resume
  (**A**), cancel/delete (**X**) and play finished files (**A**). Downloads continue in the
  background while you browse, survive restarts, and resume from the partial file. HLS
  (`.m3u8`) streams and torrents cannot be downloaded.
- **Torrents**: magnet links from Torrentio (and other addons, including the two bundled
  One Pace addons: Source One and Source Two (P2P)) stream inside the NRO.
  The magnet keeps the addon's own trackers as well as the public ones.
  The torrent engine connects to UDP (BEP 15) and HTTP(S) trackers (MSE/PE protocol
  encryption with plaintext fallback, BEP 9 metadata) and runs them on separate parallel
  lanes (up to 4 lanes total, 3 s HTTP timeout): dead UDP trackers do not hold up HTTP
  announces and dead HTTP trackers do not hold up UDP announces. It uses the addon's file
  index (`fileIdx`) when it sends one and otherwise picks the best video file.
  Files over 4 GB are skipped; when every file is that big the player says so.
  Before playback starts, a file picker appears for multi-file torrents: choose any video
  file with Up/Down and A (the addon's file or the best video is selected first), or press
  B to cancel. While a torrent video is playing, press **ZR** (or tap **Files** in the top
  bar) to open the same list and switch to another file without going back to Sources; the
  new file starts from the beginning. The engine verifies every piece and serves the file
  to mpv through a local HTTP Range server on `127.0.0.1`. The player screen shows phase,
  peers, percent and speed. There is no DHT and no uTP.
  Magnet metadata is asked from the peers that advertise its size in the extended handshake
  first; when it is missing, each piece goes to a different peer at once, and a piece that
  is still missing after about 3 s is also asked from a second peer (up to 3 peers per
  piece; after 12 s with no answer the piece starts over).
  The app starts the Switch BSD socket service with a bigger buffer pool and more sessions
  than libnx's default (about 14 MB and 16 sessions instead of about 2.3 MB and 3 sessions):
  the default pool runs out with dozens of peer sockets, and `socket()` then fails with
  `ENOBUFS`. When the memory cannot be allocated it falls back to smaller pools. The engine
  keeps at most 36 peers and 12 dials in flight, waits half a second and retries when
  `socket()` fails, and asks only peers whose bitfield has the piece. The piece cache is
  32 MB (or three pieces when pieces are larger).
- **Subtitles** from the stream file itself (embedded tracks) and from the bundled subtitle
  addons (OpenSubtitles v3, SubSource). The subtitle addons get the same episode key as the
  stream addons (`subtitles/series/tt12343534%3A2%3A5.json`). Anime rows in a list merged
  from Cinemeta (IMDb) seasons use the Cinemeta season and episode numbers, so Season 2
  Episode 5 asks for `tt12343534:2:5`; an anime row with no Cinemeta entry yet shows the
  "not in the stream catalogue" notice instead of playing another season's episode. The
  best English add-on track is selected automatically; when the addons offer none, the
  best embedded English track is selected.
  Press **X** in the player to open the subtitle list and choose Off, an embedded track of
  the stream, or any track found by the addons. When no track can be listed, the notice
  says whether the addons are still searching, did not answer, or really found nothing.
- **Screen stays awake**: while Vidiio is open it sets media playback state and turns off
  auto-sleep, so the Switch does not dim the screen or sleep. Both work in applet mode and
  application mode. The normal settings come back when Vidiio exits. The log shows
  `keep awake: media playback ok (0), auto sleep off ok (0)`.
- **Audio in the player**: press **ZL** (or tap **Audio** in the top bar) to open the audio
  track picker for the current stream. The first row is **Auto** (the app's Audio setting
  chooses: English first in Vidiio; Subbed, Dubbed or Both in Vidiio Anime). The other rows
  list the stream's audio tracks with their language and track title (for example
  `Japanese` or `English · 5.1`); the track that is playing has a `*` mark. **Up / Down**
  moves through the list, **A** selects a track, **B** or **X** closes the picker, and **ZL**
  switches from the subtitle picker to the audio picker (and closes the audio picker again).
  A pick applies to the current
  stream only: the next stream starts from Auto again. The log shows `play: audio menu: N
  tracks: ...` when the picker opens and `play: audio pick: <track> (mpv track <id>,
  lang=<code>)` when a track is chosen.
- **Up Next** and **Skip Intro** for series, as in the Android player: the next episode
  plays automatically at the end of an episode, with a 10 second "Up Next" card, and a
  "Skip Intro" button (+85 s) appears near the start of an episode.
- **My List (favorites)**: press **Minus** on the Details page (or in Home, Movies, TV Shows,
  Search or Sources) to add or remove a movie or show. Library > My List shows the saved
  posters with All / Movies / TV Shows filters; **Y** or **Minus** removes the selected title.
  Favorites are saved in `sdmc:/switch/vidiio/favorites.json`.
- **Screen lock in the player**: press **Minus** during playback to lock the screen. The HUD
  is hidden and every button, trigger, stick and tap is ignored, including **Plus** (quit)
  and LB / RB, so playback cannot be interrupted. Hold **A** or touch and hold the screen
  for 1.5 seconds to unlock; a progress bar fills while you hold. The lock message fades
  out after 3 seconds and comes back while you hold to unlock.
- **Touch screen**: tap cards, buttons and nav tabs, drag to move or seek, and use the
  on-screen keyboard by touch. Touch works in handheld mode on the console screen.

## Vidiio Anime (Switch-only NRO)

`vidiio-anime.nro` is a second, Switch-only NRO built from the same sources with
`-DVIDIIO_ANIME_EDITION=1` (`make anime`). It is a separate anime app: a Crunchyroll-style
layout (top tab bar, big featured banner with a **Start Watching** button, poster rails with
titles under the posters) drawn with the app's own theme colours (no Crunchyroll orange),
and anime-only catalogues: AniList, One Pace and the same stream add-ons as Vidiio, so more
anime titles play (the app still only browses anime):

- **Sections**: Home, Browse, Search and Library (**LB / RB**) in a Crunchyroll-style top tab
  bar: the emblem, then the tabs, with the active tab underlined in the theme accent; there
  is no bottom nav bar and the control hints sit at the bottom edge. It opens on Home.
  Movies and TV Shows are not shown; on sub-screens the page title sits quiet on the right
  of the top bar.
- **Home**: a 300 px featured banner (art, ONE PACE / ANIME tag, big title, meta line, one
  description line and a **Start Watching** button; dots switch featured titles), then
  shelves with an accent bar heading for Continue Watching, Trending Anime, Popular Anime,
  One Pace and My List. Every poster shows its title under it. Continue Watching lists
  One Pace progress only and takes One Pace posters from the One Pace catalogue.
- **Browse**: One Pace (both bundled One Pace addons) and the AniList tabs (Trending,
  Popular, Top Rated, This Season, Next Season, Airing and genres). Every One Pace title
  opens its arcs as seasons, with the same season / arc selector as a TV show or an anime
  with 2+ seasons (Up at the first episode, Left / Right switches the arc, A or Down goes
  back into the episode list).
- **Search**: searches AniList anime and the One Pace catalogue titles. Filter chips: All,
  Anime, One Pace. The search bar, the system keyboard and the in-app keyboard work the
  same as in Vidiio.
- **Library**: My List (filters: All, Anime, One Pace), Downloads, Add-ons and Settings.
  Favorites, watch progress, posters and downloads use the same SD card files as Vidiio,
  so My List carries across both NROs; Continue Watching in Vidiio Anime lists One Pace
  entries only. AniList titles in My List are saved by their AniList id and open the
  AniList Details page. My List and the Home My List shelf show One Pace and AniList titles
  only: movie and TV favorites that Vidiio saved in the same favorites file are skipped in
  Vidiio Anime, and the My List count on the Library screen counts only these titles.
  AniList titles saved by an older Vidiio Anime build (numeric id, before they got the
  "anime" type) are still shown and open the AniList Details page.
- **Sources**: the bundled add-ons are AniList Anime (catalogue, episode lists and official
  watch links, built in), Nami Catalogs (catalogue and meta add-on, built in), the Vidiio
  stream add-ons (HDHub, PlavioHD, PenguPlay, Torrentio,
  Knightcrawler, Cyberflix, Comet, MediaFusion, NoTorrent, FreeClaw, Moviezz: direct links
  and torrents; they answer for anime titles too), the two One Pace add-ons (One Pace
  Source One, One Pace Source Two) and the subtitle add-ons (OpenSubtitles v3, OpenSubtitles
  v3 Pro, SubSource). The Add-ons screen lists the same 18 entries as Vidiio and each one
  can be turned off there; **Y** or the Update pill updates the add-on list and reloads the
  manifests. AniList anime that are not One Pace are matched to their
  Cinemeta (IMDb) entry in the background, as in Vidiio (Nami titles use the IMDb link of
  their Nami meta when it has one, else the same match): **A** on an episode asks the
  enabled stream add-ons for sources (One Pace episodes ask only the two One Pace add-ons),
  a film's **Find sources** button does the same for the film, and the player, subtitles,
  Up Next and source checks work as in Vidiio. The Official links tab stays: **A** on a link
  shows the full URL. When no stream match is found the Details page says so, episodes show
  the "No stream match..." notice and the official links remain available. **X** or the
  **Change match** button opens the TMDB results card to pick another match; the pick is
  saved on the SD card and used the next time. **Minus** saves
  the title to My List by its AniList id. Continue Watching in Vidiio Anime still lists One
  Pace progress only.
- **Audio and Best stream (Settings)**: Library > Settings has two working choices for
  anime. **Audio** switches between **Subbed** (Japanese audio first, English subtitles),
  **Dubbed** (English audio first, no subtitles on load; press **X** to turn subtitles on)
  and **Both** (Japanese audio first, then English; subbed, dubbed and dual audio releases
  are all offered, dual audio releases first, and English subtitles stay on load).
  Left/Right or A cycles Subbed -> Dubbed -> Both -> Subbed. The player prefers the
  matching audio track of the stream and checks the audio language
  tags the stream carries. **Best stream** has three choices: **Off**, **Best subbed**
  (find and play the best working subbed stream) and **Best dubbed** (find and play the
  best working dubbed stream); Left/Right or A cycles Off -> Best subbed -> Best dubbed ->
  Off. With Best subbed or Best dubbed on, pressing **A** on an anime episode (or a film's
  Find sources) finds and plays the best working stream for that audio, whatever the
  Audio row says. A working direct link is always tried before a torrent. When no working
  direct link is left, torrents with seeders or with no seeder count are picked too, so
  Best subbed and Best dubbed also work on One Pace episodes (One Pace offers only
  torrents, and they show a Torrent badge because its add-on sends no seeder count). One
  Pace has no English dub: with Best dubbed, One Pace episodes play with Japanese audio
  and English subtitles (the Both audio mode) instead of stopping on an audio mismatch.
  If that stream fails to load, or its audio tracks do not match the Best stream choice
  (for example an English-only file when Best subbed is chosen; One Pace's Best dubbed
  fallback is the exception), or it stalls with no playback progress for 8 s (a stream
  that waits for its network cache gets 45 s of buffering first), the app tries the next
  best stream from the live stall position (saved first, and kept if the next source fails
  to load). When
  the checked pages have no working link left, it checks the next unchecked page and keeps
  trying; it returns to the Sources list with a
  notice only when every page is checked and none is left, or when the stall / long-buffering
  failover budget (4 switches per playback session) is used up. Up Next / Next Arc uses the same
  checked choice (the next episode never starts on an unverified link), and so does the
  player's automatic switch when a stream fails. The choices are saved in
  `sdmc:/switch/vidiio/anime_settings.txt`.
  **Left/Right** or **A** changes the selected row. The settings screen of `vidiio.nro` is
  unchanged.
- **Sources pages**: in Vidiio Anime the Sources list is paged, 10 links per page, and
  only the page on screen is checked. Links appear as each addon answers. Page 1 starts
  checking after a 1.2 s settle (so the fastest addons fill it first) or when every addon
  has answered; every other page is checked when you open it (or when **Best stream**
  needs it). The 10 links of a page are probed at the same time (one probe each, 8 s
  timeout) and each row changes from "Checking" to Working, Unverified or Dead as soon as
  its probe answers. When the first pass ends the page is sorted best first: working links
  first, releases tagged for the chosen audio first (SUB, DUB, DUAL and other language
  tags show as a small chip on the right of each row). Inconclusive links (slow, busy,
  5xx, network error, empty answer) get one more probe 300 ms later in the background with
  a 10 s timeout and can still turn Working after that. Addons that answer late add their
  links to later pages without moving the pages already checked. **Best stream** starts
  playing as soon as page 1 is checked; direct links come before torrents, and One Pace
  episodes (torrents only) start on their best torrent. When the checked pages have no
  working direct link or torrent for the chosen Best stream audio, the next unchecked
  page is checked and auto-play keeps waiting. Up Next / Next Arc and the player's automatic source switch use the same
  checked choice and page check. **Left/Right**, **LB/RB**, a left/right swipe, or the
  arrows on the **Page 1 / 3** pill change the page; **Up/Down** moves through the links
  and follows the selection to its page. Unverified, wrong-audio and dead links sort to
  the bottom of their page. A torrent with no seeder count shows a neutral "Torrent" badge.
- **Themes**: all 10 Vidiio themes plus 6 Switch-only themes: Straw Hat (the default),
  Grand Line, Gear Five, Sunny, Funimation and HiDive. The choice is saved to
  `sdmc:/switch/vidiio/anime_theme.txt` and loaded at the next start.
- **Arc progress**: on a One Pace title every arc (the add-on's seasons: Specials, Romance Dawn, ...) shows its state. A finished episode gets a green "Watched" mark in the episode list. The season / arc selector shows a green tick and "Finished" for an arc when every episode of that arc is finished, and the meta line shows "X of Y arcs finished" (for example "3 of 33 arcs finished"). An episode counts as finished once it passes 92 % of its length (the same finish line as watch progress), at the end of file, or when the Next Arc / Up Next countdown starts. The finished episodes are saved in `sdmc:/switch/vidiio/anime_arcs.json` (up to 4000 entries, newest kept) and survive restarts. To fix a wrong mark or replay an arc, on the One Pace Details page press **X** (or the **Mark episode watched / unwatched** button) to toggle the selected episode, or **Y** (or the **Mark arc watched / unwatched** button) to mark every episode of the current arc watched, or — when the arc is finished — to unwatch the whole arc (all finished marks of the arc removed). Marking an episode or arc watched or unwatched also removes any saved resume point for those episodes: unwatched episodes start from the beginning and watched ones leave Continue Watching. Changes are saved at once and the Watch Guide marks refresh.
- **Next Arc**: at the end of a One Pace arc the player shows a "Next Arc" card instead of the "Up Next" card: the next arc's name, its first episode, the 10 second countdown, a **Next Arc** button (tap, or press **RB**) and **Dismiss** (**Y**). When the countdown ends, or the episode reaches its end, the first episode of the next arc plays automatically the same way Up Next plays the next episode. Inside an arc, Up Next works as before. The last arc has no next arc, so playback returns to Sources. Arc progress and Next Arc are only in `vidiio-anime.nro`; `vidiio.nro` keeps its normal Up Next behaviour.
- **One Piece watch guide**: on the Anime section tap **Watch Guide** (top right, next to the category chips) or press **Y** to open the One Piece Watch Guide. It lists all 33 One Piece story arcs in order (Romance Dawn to Elbaph), grouped by saga, with each arc's anime episode range and a One Pace mark: green **One Pace** (covered), amber **One Pace: in progress** (Egghead), grey **Not in One Pace** (Elbaph). The top card says where to start: **Start here - Romance Dawn (arc 1)**, One Pace episode 1 or anime episode 1, which arcs One Pace covers (arcs 1-31, Romance Dawn to Wano), and where to continue when One Pace ends (the full anime at Egghead, arc 32, episode 1089; Elbaph starts at episode 1156). The Romance Dawn row has a **START HERE** tag and the Egghead row has a **CONTINUE HERE** tag. **Up / Down** moves through the list, **Left / Right** jumps to the previous / next saga, **A** opens the selected arc in One Pace, **B** goes back, touch scrolls and selects rows (tap the selected row again to open it), and tapping the top card jumps back to the first arc. Arc progress marks come from the finished-episode store of every One Pace title you have finished episodes in (One Pace, Muhn Pace, Onigashima Paced, ...); the episode lists of those titles load in the background when the guide opens. An arc whose One Pace episodes are all finished shows a green tick and a **Finished** tag, and an arc with some finished episodes shows an amber **In progress X/Y** tag (finished of total One Pace episodes). When several titles have progress for the same arc, a finished arc beats an in-progress one; between two in-progress arcs the title with the higher finished share wins, then more finished episodes, and ties go to the main One Pace title. **A** on an arc that One Pace covers (or is still releasing) opens the One Pace title that has your progress for that arc (the main One Pace title when no title has progress there): its Details page opens with that arc as the selected season (the season selector shows the arc and the episode list shows its episodes); **A** on an arc One Pace has not covered yet (Elbaph) shows a notice. When the episode lists of a title cannot be loaded (for example offline), the guide still works with the marks of the titles that loaded, and the progress tags stay hidden when none loaded. The guide table itself is offline data (it needs no network) and the guide is only in `vidiio-anime.nro`.
- **Logo**: the One Piece-style emblem from the NRO icon (straw-hat skull and crossbones on a sunburst, with the red play button) is shown on the boot screen (200 px, with an accent ring) and in the Home header instead of the plain "Vidiio Anime" text. The emblem is built into the NRO (`switch/source/nx/logo_anime.cpp`, generated from `switch/icon_anime.jpg` by `switch/scripts/embed-anime-logo.sh`, which needs only `od` and `awk`), so it needs no SD card file. The Makefile keeps the two in sync: `make anime` runs the generator before every Vidiio Anime build and rewrites `logo_anime.cpp` only when the icon (or the script) changed, so the embedded emblem cannot drift from the icon. To refresh the file by hand: `sh switch/scripts/embed-anime-logo.sh`. If the emblem cannot be loaded, the boot screen and header fall back to the text. The log notes `anime logo ready` at start. `vidiio.nro` keeps its text logo. The icon has black rounded corners in the same style as the main Vidiio icon (`switch/icon.jpg`); the old white corners are gone.
- **Log**: `sdmc:/switch/vidiio/vidiio-anime.log` (the previous run is `vidiio-anime.prev.log`). Arc progress events are logged with the `onepace` tag (`arcs` for the store file); manual episode and arc marks on the One Pace Details page log `arc progress: <series>:<season>:<episode> marked watched` / `marked unwatched` and `arc progress: arc <name> marked watched` / `marked unwatched`; the watch guide logs with the `guide` tag: `open One Piece watch guide` when it opens, `arc progress: One Pace meta <id>: ...` for each title whose arc list loads (and `arc progress: could not load the One Pace meta (<id>)` when one fails), `open arc: ... in <id>` when an arc is opened (the title that has your progress for it), and `arc season selected: ...` when its season list is ready; One Pace source requests log `onepace: manifests: N of 2 refreshed for RO_1 (M asked)` after refreshing the two One Pace manifests. Startup logs `app: addons loaded: N of 16` (the stream add-ons, the two One Pace and three subtitle add-ons; the built-in AniList Anime and Nami Catalogs add-ons are added on top, for 18 add-ons in all), Nami catalogue loads log `nami: catalogue "<name>": N items` (or `nami: catalogue "<name>" failed: no items`), opening a Nami title logs `nami: open detail: "<title>" (kitsu:ID)` and `nami: resolved kitsu:ID -> AniList N | imdb=tt...`, and AniList detail loads log `anime: detail ready: ... | stream match: series tt...` (or `movie tt...`, or `none` when no match is found); a Nami title with an IMDb link logs `anime: stream match from Nami: series tt...`.
- Playback, streams, torrents, subtitles, downloads, Up Next, Skip Intro, the screen lock,
  touch and the controller layout are the same code as `vidiio.nro`, apart from the Vidiio
  Anime audio choice, best-stream auto-play, paged Sources list and the stall failover
  extras above (4-switch budget, switch reasons).

### Check list on the Switch

Run `vidiio-anime.nro` and read `sdmc:/switch/vidiio/vidiio-anime.log`. Each line looks like
`2026-12-28 01:00:00.000 [INFO] app: addons loaded: 16 of 16` (date, level, tag, message).

1. **Sources**: the log shows `app: addons loaded: 16 of 16`, then `app: addons ready: 18
   (AniList Anime and Nami Catalogs add-ons are built in)` and `onepace: catalogue: N titles`. A
   number below 16 in "addons loaded" means an add-on did not answer; the `addons` tag
   lines name the 16 manifests (HDHub, PlavioHD, PenguPlay, Torrentio, Knightcrawler,
   Cyberflix, Comet, MediaFusion, One Pace Source One / Two, NoTorrent, the 3 subtitle
   add-ons, FreeClaw and Moviezz).
2. **Boot and top bar**: the boot shows the emblem (`ui: anime logo ready: ... bytes, boot
   200 px, header 48 px`). Home opens with the top tab bar: emblem, Home, Browse, Search,
   Library; the active tab is underlined in the theme accent. There is no bottom nav bar;
   the hints sit at the bottom edge. Sub-screens show their title on the right.
3. **Tabs**: **LB / RB** or a tap on the top bar moves between the tabs. The log shows
   `app: section -> Browse` (also `Home`, `Search`, `Library` and the tab labels). Browse
   shows the One Pace tab first, then the AniList tabs; every card has its title under it.
4. **Home banner and rails**: the 300 px banner shows the art, the ONE PACE / ANIME tag,
   the title, the meta line, one description line and the **Start Watching** button; the
   dots switch titles. Rails have an accent bar heading and titles under the posters.
   **A** on the banner opens the One Pace Details page (`onepace: open detail: "..."
   (pp_...)`, then `onepace: detail ready for pp_...: N episodes, M arcs`).
5. **AniList title (not One Pace)**: open one from Trending or Popular. Details shows the
   episodes and the Official links tab. **A** on an episode asks the enabled stream add-ons
   for sources and opens the Sources screen (as in Vidiio); a film's **Find sources** tab
   does the same. Log: `anime: open detail: "<title>" (AniList <id>)`, then `anime: detail
   ready: "<title>" (AniList <id>) | anilist=ok episodes=N links=M | stream match: series
   tt...` (or `movie tt...`, or `none`), then `sources: request: series tt...:1:1
   "<title> 1x01 - ..." | enabled addons (N): ...`, `addons: streams from PlavioHD: N in X
   ms`, `sources: fetched N sources for tt...`, `sources: page 1 checked: N sources, M
   working` and `verify: source: ...` (one per link of the page). When Cinemeta search found no match and TMDB did,
   the log shows `tmdb: match "<title>" -> tt... (TMDB <id>, score N)` and `anime: stream
   match via TMDB: series tt...`. Press **X** (or tap **Change match**) for the TMDB results
   card: the log shows `anime: match picker opened for AniList <id>` and `anime: match
   picker for AniList <id>: N TMDB results`; pick one and it shows `tmdb: chosen match
   "<title>" -> tt... (TMDB <id>)`, `anime: chosen match ready: series tt... (N Cinemeta
   episodes)` and `anime: chosen match for AniList <id>: series tt... (saved on the SD
   card)`. Reopen the title: `anime: stream match from saved choice: series tt...` appears
   and no Cinemeta or TMDB search runs for it. When the match has episodes, `anime: seasons for
   AniList <id>: N seasons, M episodes (Cinemeta tt..., opened season K)` follows the detail
   line: open Jujutsu Kaisen and check the Details page shows Seasons 1, 2 and 3 with 24,
   23 and 12 episodes; open the Season 2 card and Season 2 is selected, and playing an
   episode asks the add-ons for that season. The subtitle add-ons get the same season and
   episode: playing Jujutsu Kaisen Season 2 Episode 5 logs `subtitles: request: series
   tt12343534:2:5 | subtitle addons: 3` and `subtitles: found N subtitle tracks for
   tt12343534:2:5 | addons failed: 0 of 3`, and the first English track plays automatically.
   An AniList episode with no Cinemeta entry shows "This episode is not in the stream
   catalogue..." instead of playing another season's episode. `anime: official watch link: <site>
   https://...` appears when a link on the Official links tab opens. A title with no match
   shows "No stream match..." and keeps the official links.
6. **One Pace playback**: open a One Pace title, pick an arc and play an episode. Log:
   `sources: request: series pp_... "..." | enabled addons (2): One Pace Source One,
   One Pace Source Two (P2P)`, then `onepace: manifests: 2 of 2 refreshed
   for RO_1 (2 asked)`, `addons: streams from One Pace Source
   One: N in X ms`, `sources: page 1 checked: N sources, M working` and
   `play: start: ... | addon=... | quality=...`. With Best stream on, auto-play picks the
   One Pace torrent: `play: auto best: trying torrent ... | audio=Subbed` (or
   `| audio=Both` when Best dubbed is on, because One Pace has no English dub) and
   `play: start torrent: ... | audio=...`, followed by the torrent lines below.
7. **Add-ons**: Library > Add-ons lists AniList Anime, Nami Catalogs and up to 16 manifests: HDHub,
   PlavioHD, PenguPlay, Torrentio, Knightcrawler, Cyberflix, Comet, MediaFusion, One Pace
   Source One, One Pace Source Two, NoTorrent, OpenSubtitles v3, OpenSubtitles v3 Pro,
   SubSource, FreeClaw and Moviezz. A manifest that does not load is left out (`addons:
   manifest failed ...`). Toggling one logs `addons: <name> enabled` or `addons: <name>
   disabled`. **Y** or the Update pill fetches the online add-on list (`switch/addons.json`
   on GitHub `master`, saved to `sdmc:/switch/vidiio/addons.json`) and reloads every
   manifest; when the list cannot be reached it refreshes the current list (`addons: update:
   N of M manifests (online list|current list)`). The on/off switches of add-ons that are
   still listed stay as they were, and the One Pace titles load again.
8. **My List**: Library > My List and the Home My List shelf show One Pace and AniList
   titles only; movie / TV favorites saved in Vidiio are not shown, and the Library row
   count matches. **Minus** on an AniList title adds it, and it opens the AniList Details
   page. The All / Anime / One Pace filters work inside these titles.
9. **Continue Watching**: the Home shelf lists One Pace entries only; **X** on a card
   removes it (`progress: removed from Continue Watching: pp_...`).
10. **Watch guide and themes**: **Y** on Browse opens the guide (`guide: open One Piece
    watch guide: 33 arcs`). Library > Settings > Theme changes all 16 themes
    (`ui: theme -> Straw Hat`; `ui: theme: <id>` at start). Funimation and HiDive are the
    last two swatches (bright purple/pink and orange/gold).
11. **Main NRO**: `vidiio.nro` still opens with the bottom nav, the Movies / TV Shows /
    Anime tabs and the movie / TV add-ons (`app: addons loaded: 16 of 16`,
    `app: addons ready: 18 (AniList Anime and Nami Catalogs add-ons are built in)`). Both
    NROs also show the 11 Nami Catalogs anime tabs.
12. **Torrents** (both NROs): play a torrent source. At start the log shows
    `main: socketInitialize: ok (pool 13952 KB, sessions 16, sb_efficiency 8)`. While a
    torrent loads it shows `torrent: local server listening on 127.0.0.1:18765`,
    `torrent: starting announcer for N trackers (U UDP, H HTTP, separate lanes)`,
    `torrent: announcer lane running (N UDP trackers)` / `(N HTTP trackers)`,
    `torrent: tracker <host> -> ...`,
    `torrent: peer ready <ip>:<port> (...)`, `torrent: metadata size N bytes (M pieces)`,
    `torrent: metadata piece N/M from <ip>:<port>` (one per piece, N counts from 1),
    `torrent: metadata ok: <name>, ... bytes, N
    files`, `torrent: streaming file N: ...` and `torrent: playing
    http://127.0.0.1:18765/stream | <name> | N MB`, then `player: first video frame
    rendered: ...`. The `torrent: phase: ... (peers N, ...)` line (every 15 s) shows
    progress. `socketInitialize: failed`, `socket() failed (errno ...)`, `local server
    could not listen`, `torrent: no peers` or `torrent: tracker <host> -> ...` error
    lines mean the pool, the port or the trackers are still a problem.
13. **Smoothness log**: every 5 s the log shows a `ui: frames:` line, for example
    `ui: frames: 5.0 s, 300 frames, avg 10.4 ms (96 fps), worst 38.0 ms, 2 slow (over 33 ms), screen Home`.
14. **Nami Catalogs**: on Browse move right from the Sci-Fi chip to the Kitsu Trending tab
    (the log shows `nami: catalogue "Kitsu Trending": 100 items`). Open Attack on Titan: the
    log shows `nami: open detail: "Attack on Titan" (kitsu:7442)`, `nami: resolved kitsu:7442
    -> AniList 16498 | imdb=tt2560140`, `anime: stream match from Nami: series tt2560140` and
    `anime: detail ready: ...`. The Details page then works as in item 5 (episodes and
    Official links). Open a title from Kitsu Movies (for example Your Name.) and press **A**
    on **Find sources**. Library > Add-ons has Nami Catalogs; turning it off shows "The Nami
    Catalogs add-on is off." on the Nami tabs (the AniList tabs stay).
    Scroll Home and a long anime grid and play a stream: fewer `slow` frames and a lower
    `worst` value mean smoother scrolling. On the Home rails and in poster grids, posters a
    few cards ahead should already be loaded when they scroll in, and scrolling back to a
    poster should show it at once without fading in again.
14. **Data folder**: startup logs `storage: data folder: sdmc:/switch/vidiio`. After
    updating from an older build, `storage: moved N old SD card item(s) into
    sdmc:/switch/vidiio` appears, and `sdmc:/switch/` holds only the two NROs plus the
    `vidiio` folder. Old poster cache files (`vidiio_poster_*.bin` from very old builds)
    and any other leftover file whose name starts with `vidiio` are moved into the folder
    too; only `vidiio.nro` and `vidiio-anime.nro` stay in `sdmc:/switch/`.

## Controls

The app uses the printed Nintendo button labels: **A** (right) selects, **B** (bottom)
goes back. (SDL swaps the two by position on Switch; the app maps them back. Each press
also logs `raw joystick button N pressed` so the mapping can be checked in `vidiio.log`.)

| Screen | Button | Action |
| --- | --- | --- |
| Menus | LB / RB | Switch section: Home, Movies, TV Shows, Anime, Search, Library |
| Menus | A | Select / open / play (also resume a download paused or failed) |
| Menus | B | Back (from a section: Home; from Home: nothing) |
| Menus | X | Open Search with the keyboard |
| Menus | Minus | Add or remove the selected favorite (Movies, TV Shows, Home shelves, Search, Detail, Sources) |
| Menus | Touch | Tap cards, chips, rows and tabs; drag to scroll or move |
| Menus | Up / Down | Move selection (hold to repeat) |
| Menus | Left / Right (hold) | Move along rails, grids and lists; it repeats while held |
| Settings | Up / Down | Move through the settings rows |
| Settings | Left / Right or A | Change the selected row: theme (both NROs), or Audio / Best stream in Vidiio Anime (saved at once) |
| Settings | Touch a colour dot | Pick that theme directly |
| Home | A | Open the selected title (every title opens Details) or resume a Continue Watching item |
| Home | Y | Remove the selected Continue Watching item |
| Home | Left / Right | Move along the selected shelf (Featured slides, Continue Watching, rails) |
| Movies / TV Shows / Anime | Left / Right | Switch category tab |
| Movies / TV Shows / Anime / Search | A | Open the selected title (every title opens Details; anime is matched first) |
| Movies / TV Shows / Anime | A on an error | Try to load the list again |
| Search | A / X | Open the keyboard (the search bar; system keyboard or in-app fallback) |
| On-screen keyboard | A / X / Y / B | Type key / Backspace / Space / Cancel |
| Search | Up, then Left / Right | Move to the filter chips and switch: All, Movies, TV Shows, Anime |
| Detail | A | Series: fetch sources for the selected episode. Movie: fetch sources |
| Detail (series, One Pace, anime) | Up at the first episode | Move focus to the season selector (2+ seasons only) |
| Detail season selector | Left / Right (or tap the arrows) | Switch season |
| Detail season selector | Down or A | Move back into the episode list |
| Detail (One Pace) | X | Mark the selected episode watched / unwatched (also the Mark episode button by touch) |
| Detail (One Pace) | Y | Mark the whole current arc watched, or unwatched when it is finished (also the Mark arc button by touch) |
| Anime (Vidiio Anime) | Y, or tap Watch Guide | Open the One Piece Watch Guide (top right, next to the category chips) |
| Watch Guide | Up / Down | Move through the One Piece arcs (hold to repeat) |
| Watch Guide | Left / Right | Jump to the first arc of the previous / next saga |
| Watch Guide | A | Open the selected arc in the One Pace title that has your progress for it (the main One Pace title when none has): its Details page opens with the arc as the selected season (arcs One Pace has not covered yet show a notice) |
| Watch Guide | B or Y | Back to the Anime section |
| Watch Guide | Touch | Tap a row to select it; tap the selected row again to open that arc in One Pace; drag up / down to scroll; tap the top card to jump back to the first arc |
| Detail (anime) | Left / Right | Switch between Episodes (or Find sources for an anime film) and Official links (while the season selector is focused: switch season) |
| Detail (anime) | A | Play the episode through the stream add-ons / Find sources / Show the full official link |
| Detail | Minus | Add or remove the title in My List (also the heart button by touch) |
| Sources | A | Play the selected direct link or torrent stream |
| Sources | X | Download the selected direct link |
| Sources | Y | Fetch and check sources again |
| Sources | B | Back |
| Library | A | Open My List, Downloads, Add-ons or Settings |
| My List | A | Open the selected title Details |
| My List | Y / Minus | Remove the selected title from My List |
| My List | Left / Right | Move between All / Movies / TV Shows chips when the chips are focused |
| Downloads | A | Play (Done) / Pause / Resume |
| Downloads | X | Cancel and delete the partial file / Delete a finished file |
| Addons | A | Turn an addon on or off |
| Player | A | Pause / resume |
| Player | B | Stop and go back |
| Player | X | Open the subtitle list (Off, the stream's own tracks, or any addon track) |
| Player | LB | Skip Intro (while the button is shown) |
| Player | RB | Play the next episode now (Vidiio Anime: at the end of a One Pace arc, play the next arc) |
| Player | Y | Show or hide the controls overlay (dismisses Up Next while shown) |
| Player | Minus | Lock the screen (playback continues) |
| Player | ZR (or ZL) | Open the torrent file list (multi-file torrents): switch to another video while playing |
| Player (locked) | Hold A or hold touch | Unlock after 1.5 seconds |
| Player (torrent file picker) | Up / Down | Move through the video files in the torrent (hold to repeat) |
| Player (torrent file picker) | A | Play the selected file (before playback) or switch to it (while playing) |
| Player (torrent file picker) | B | Cancel and go back (before playback) or close the list and keep playing (while playing) |
| Player (torrent file picker) | Touch | Tap a file to play or switch to it, tap Cancel to go back or close |
| Player | Touch | Tap to show/hide controls; round buttons for Back, -10 s, Play/Pause, +10 s, CC, Lock; Files button opens the torrent file list; swipe left/right to seek 10 s |
| Player | Left / Right | Seek back / forward 10 seconds |
| Player | Up / Down | Volume up / down |
| Player | Start (+) | Quit the app (also works on every other screen) |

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

bash switch/scripts/build-curl-mbedtls.sh

cd switch
make -j$(nproc)
```

The result is `switch/vidiio.nro`. For the Switch-only anime NRO (same sources, anime and
One Pace sections, 4 extra themes):

```bash
make anime
```

The result is `switch/vidiio-anime.nro`.

### curl with mbedTLS TLS

The Switch build links a libcurl with the mbedTLS TLS backend instead of devkitPro's
switch-curl, which uses the console ssl service. Emulators can leak one bsd socket
slot per HTTPS call in that service (Lichii fills its 128-slot socket table). Build
and install the mbedTLS curl after the packages above, before `make` (the script run
in the block above):

```bash
bash switch/scripts/build-curl-mbedtls.sh
```

`switch-curl` owns the same files, so run the script again after any `switch-curl`
update or reinstall.

### GitHub Actions

`.github/workflows/switch-nro.yml` builds the NRO on every push that touches `switch/`.
The workflow needs nothing from your machine; it publishes the compiler log and, when the
build succeeds, `vidiio.nro` and `vidiio-anime.nro` to the `switch-build` branch of this
repository:

```bash
git fetch origin switch-build
git show origin/switch-build:build-info.txt     # commit, run id, status
git show origin/switch-build:build.log | tail   # compiler output
git show origin/switch-build:vidiio.nro > vidiio.nro
git show origin/switch-build:vidiio-anime.nro > vidiio-anime.nro
```

## Install on the Switch

1. Copy `vidiio.nro` (full app) and/or `vidiio-anime.nro` (Switch-only One Pace and anime
   NRO) to the SD card as `sdmc:/switch/vidiio.nro` and `sdmc:/switch/vidiio-anime.nro`. The
   app keeps all its own files in the `sdmc:/switch/vidiio/` data folder (it creates it).
2. Hold **R** on any installed game and keep holding it until the homebrew menu opens.
3. Start Vidiio or Vidiio Anime from the homebrew menu (this is application mode: full
   memory, sound).

## Logs

The app writes `sdmc:/switch/vidiio/vidiio.log` on every run (`sdmc:/switch/vidiio/vidiio-anime.log` for
the Vidiio Anime NRO). It records:

- startup steps: launch mode, romfs, sockets, SDL, renderer name, GL version, UI font,
  controller
- input: controller buttons by printed label and raw joystick button numbers, plus the
  keyboard result (`swkbdShow` return code)
- network errors: failed addon manifests, stream requests, catalogues, AniList and curl
  errors
- anime: each AniList section load, detail load (episode count, official links), title match
  result, TMDB fallback match (title, TMDB id, IMDb id, score), "Change match" picker
  (candidates, chosen match, saved choice), season expansion (season and episode counts,
  opened season), episodes that are not in the stream catalogue (series id, season,
  episode) and opened official links
- animematch: saved anime stream matches loaded from and written to the SD card
- downloads: start, 25/50/75 %, done with speed, pause/resume/cancel and errors
- favorites: My List add/remove; progress: item removed from Continue Watching
- UI frame time: every 5 s of running frames the `ui` tag logs one line such as
  `ui: frames: 5.0 s, 300 frames, avg 10.4 ms (96 fps), worst 38.0 ms, 2 slow (over 33 ms), screen Home`
  (frame window, frame count, average frame time and fps, the worst frame, frames over 33 ms
  and the screen that was open).
- Vidiio Anime: One Pace arc progress (finished episode saved, arc finished, next arc chosen)
- torrents: tracker results, metadata, selected file, peers, first bytes, errors
- source checks: each direct link with its status, note, latency and host, and in Vidiio
  Anime `sources: page N checked: N sources, M working` when a page finishes its first pass
- subtitles: tracks found and the selected track
- player: mpv options, audio output (ao_hos or null), hwdec state, video and audio codec,
  first frame and render time, buffer size changes, software decode retries, dropped
  frames, end of file, screen lock and unlock

At each start the old log is moved to `sdmc:/switch/vidiio/vidiio.prev.log`, so the last two runs
are kept. Query strings and fragments (`?...`, `#...`) in URLs are removed before writing.
Send `vidiio.log` (and `vidiio.prev.log` when the app restarted after the failure) to
report a problem.

All app files for both Vidiio and Vidiio Anime live in the `sdmc:/switch/vidiio/` data
folder, so `sdmc:/switch/` holds only the two NROs. The app creates the folder itself. On
every start it moves old Vidiio files left directly in `sdmc:/switch/` into the folder:
the old logs, theme, progress, favorites, anime matches/arcs, the old posters and
downloads folders, old poster cache files (`vidiio_poster_*.bin`, moved into `posters/`)
and any other leftover file whose name starts with `vidiio`. The two NROs stay in
`sdmc:/switch/`. The log shows `storage: moved N old SD card item(s) into
sdmc:/switch/vidiio`; every start logs `storage: data folder: sdmc:/switch/vidiio`.
Leftover temporary subtitle files from older builds are removed.
Files the app writes on the SD card: `sdmc:/switch/vidiio/favorites.json` (My List
favorites), `sdmc:/switch/vidiio/progress.json` (watch progress),
`sdmc:/switch/vidiio/anime_matches.json` (chosen anime stream matches from "Change match"),
`sdmc:/switch/vidiio/posters/*.bin` (poster image cache inside the data folder), `sdmc:/switch/vidiio/subtitle_a/b.*`
(the loaded subtitle file) and `sdmc:/switch/vidiio/downloads/` (downloaded videos and
`index.json`), and `sdmc:/switch/vidiio/anime_arcs.json` (Vidiio Anime: finished One Pace episodes for the arc progress marks and Next Arc).

## Host unit tests (no Switch needed)

The portable core lives in `switch/source/core` and builds on a PC with MSVC:

```bat
switch\tests\run_host_tests.cmd
```

The tests cover manifest parsing, the stream-to-source mapping (including HDHub links),
Cinemeta catalogues/episodes/genre catalogues, the source verification rules, sorting and
retry behaviour, the 10-link page check (live results and the retry pass) and the streaming
addon fan-out, the log, frame-time statistics, subtitle addon parsing and fan-out, the watch-progress
thresholds, the favorites store (add, remove, cap, JSON round trip), next-episode / Up Next /
Skip Intro logic, the poster cache helpers (including the prefetch ranges), the SD card
migration name rules (the NROs stay in sdmc:/switch/, old Vidiio and Vidiio Anime files move), the
AniList anime client (catalogues, search, detail with episode lists and official watch
links, add-on manifest), the Cinemeta matcher, the TMDB fallback and "Change match"
search, the saved anime match store, anime episode rows merged from Cinemeta seasons
(exact Cinemeta episode for streams and subtitles, AniList-only season numbers, no
wrong-season fallback) and the subtitle request for a merged row, the One Pace client (catalogues, search,
add-on labels, arc names from season names and from video id prefixes, episode meta, stream
video ids) and its bundle, the Nami Catalogs client (manifest and URL, the 11 catalogues,
catalogue and meta parsing, AniList / MyAnimeList / IMDb link ids, series and film meta paths
and the request URLs), the bundled add-on list (all 16 manifests: the stream add-ons, the two One Pace add-ons and the subtitle add-ons), the colour themes (table, standard count, lookup, settings file
and fallback), the download helpers and index, the One Pace arc progress store and arc helpers (finished episodes, unmarking an episode and a whole arc, arc completion, arc ends, next arc, JSON round trip), the One Piece watch guide (33 arcs in story order, saga starts, anime episode ranges, One Pace coverage marks, the start arc and the continue arc, arc name matching, finished / in progress arc states, and merged marks across several One Pace titles with the title to open for each arc), and the torrent
core (bencode, SHA-1, magnets, .torrent parsing, BEP 9 metadata, peer wire, peer bitfields,
trackers, piece
mapping, HTTP Range helpers, MSE/PE protocol encryption), and the Vidiio Anime stream stall
guard (pause, seek, EOF, position progress, the 8 s timeout, cache buffering with its
45 s timeout, mode changes that keep the other timer, the failover start position, and
the stall/buffering failover budget with its 60 s progress reset).

## Limitations

- The Switch-only Vidiio Anime NRO (`vidiio-anime.nro`) is built for the Switch only; there
  is no Android version. Its Crunchyroll-style layout (top tab bar, featured banner, titles
  under the posters), anime-only catalogues (AniList, Nami Catalogs and One Pace; it bundles
  the same stream, One Pace and subtitle add-ons as Vidiio), Home shelves, Search and My List
  filters, its own log/theme files, the 4 extra themes, the One Pace arc progress and Next
  Arc feature and the One Piece watch guide were built and host-tested, but the NRO has not
  been run on real Switch hardware yet. AniList titles are matched to Cinemeta for stream
  lookups, with TMDB as a fallback when the Cinemeta search finds no match. A wrong or
  missing match can be replaced from the "Change match" TMDB results card; the pick is
  saved on the SD card. A title with no match on either, or one whose add-ons return no
  streams, keeps its Official links tab.
- Nami Catalogs loads its catalogues and meta from the bundled add-on URL
  (`nami-catalogs.onrender.com`, a free hosted server). When that server is asleep, the
  first request can take up to about a minute: the catalogue then shows the retry notice
  and **A** tries again (the log shows `nami: catalogue "..." failed: ...`). Opening a Nami
  title waits for its Nami meta (HUD "Opening title..."), then opens the AniList details
  page. A title without an AniList link or an IMDb link falls back to the AniList title
  search and the normal Cinemeta / TMDB match.
- Torrent streaming uses UDP (BEP 15) and HTTP(S) trackers on separate parallel lanes (up
  to 4 lanes total, UDP 2 s timeout, HTTP 3 s timeout, retried after a failure). There is
  no DHT and no uTP. Outgoing
  peers try MSE/PE protocol encryption first and fall back to plaintext when a peer does
  not accept it; incoming encrypted connections are not accepted. The cache is in
  RAM (32 MB, or three pieces when pieces are larger); seeking far outside the downloaded
  range waits for new pieces.
- For multi-file torrents the file picker opens once the metadata arrives, and it can be
  opened again while playing with **ZR** or the **Files** button. The addon's file index
  (`fileIdx`) or the best video file is selected first and the list shows every video file
  in the torrent. A switch while playing starts the chosen file from the beginning and
  keeps the selected addon subtitle.
- HLS (`.m3u8`) streams and torrents cannot be downloaded (they play directly).
- Direct streams that report a size over 4 GB are hidden, and torrent files over 4 GB are
  skipped: the Switch player cannot play files that big. HLS playlists are kept and play in
  small segments.
- Keyboard: the Switch system keyboard (`swkbd`) is created with `swkbdCreate` before it
  is configured, shown and closed (the missing create call crashed the app when the search
  bar opened); if it still fails (some applet-mode firmware, emulators), the in-app
  on-screen keyboard takes over. The log shows the `swkbdShow` return code and which
  keyboard was used. The in-app keyboard has letters, digits, space and a few symbols only.
- The Android app's extra scrapers (non-addon sites) are not ported; streams come from the
  Stremio addons only.
- Subtitles use mpv's default renderer on the video frame (no subtitle style or delay
  settings yet). The Switch libass has no system fonts, so the app copies its bundled
  Roboto font to `sdmc:/switch/vidiio/fonts/font.ttf` and gives that folder to mpv
  (`sub-fonts-dir`). Extra `.ttf`/`.otf` files in that folder are used too, but plain
  subtitle tracks use Roboto.
- Source checks run on the console: a probe uses a 2047-byte ranged request with an 8 s
  timeout, up to 10 probes at a time; the retry pass uses 10 s. A host that does not answer
  stays Unverified, then gets one more probe 300 ms later (Vidiio Anime) or 600 ms later
  (Vidiio); HTTP 5xx and network errors are retried too. A host that refuses a Range
  request (HTTP 400/403/405/416/501) is asked again with a plain GET. An add-on torrent
  that reports 0 seeders is dropped from the list. Vidiio
  Anime checks one page of 10 links at a time (the page on screen, plus the next pages when
  **Best stream**, Up Next / Next Arc or a source failover needs them); `vidiio.nro` still
  checks every link of the list, 10 at a time. Slow addons keep their own deadlines (25 s, PenguPlay 60 s)
  and add their links when they answer; Moviezz and FreeClaw can take 10-20 s, so their
  links can arrive after page 1 starts checking and go to later pages.
- Touch input uses the Switch handheld touch screen and SDL finger events; it does not use a
  mouse or a controller pointer. My List keeps at most 200 titles.
- The Switch app has no web browser. The official watch links (AniList streaming services)
  are shown on the anime details page; press A to see the full URL, then open it on a phone
  or PC. AniList lists the services for each title; availability depends on your region.
- Not checked on real Switch hardware yet: sound, speed, hardware decode, downloads, torrent
  streaming, touch, the screen lock, favorites and the button mapping were built and
  unit-tested. In the Lichii emulator (controller keys and mouse as touch) the Android-style
  layout, touch input, screen lock and unlock, My List add/remove and Continue Watching
  removal worked; the same flows were not tried on real hardware.
