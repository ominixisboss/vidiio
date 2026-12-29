// Vidiio Anime settings and stream choice helpers: Subbed / Dubbed / Both audio, best
// stream auto-play and the paged source list. Plain C++17: no SDL, no libnx. Host-testable.
#pragma once

#include "models.h"

#include <string>
#include <vector>

// Audio choice for anime in the Vidiio Anime NRO.
enum class AnimeAudio { Subbed = 0, Dubbed = 1, Both = 2 };

// Vidiio Anime "Best stream" choice: off, or auto-play the best working stream for one audio.
enum class AnimeBestStream { Off = 0, Subbed = 1, Dubbed = 2 };

struct AnimePrefs {
    AnimeAudio audio = AnimeAudio::Subbed;
    AnimeBestStream bestStream = AnimeBestStream::Off;
};

const char* animeAudioLabel(AnimeAudio audio);   // "Subbed" / "Dubbed" / "Both"
const char* animeAudioDetail(AnimeAudio audio);  // "Japanese audio, English subtitles" / ...
const char* animeBestStreamLabel(AnimeBestStream best);   // "Off" / "Best subbed" / "Best dubbed"
const char* animeBestStreamDetail(AnimeBestStream best);
// Audio the auto-play stream must have; Off maps to Subbed (not used while Off).
AnimeAudio animeBestStreamAudio(AnimeBestStream best);
// Cycle through the choices: delta +1 is Right/A, delta -1 is Left.
AnimeAudio nextAnimeAudio(AnimeAudio audio, int delta);
AnimeBestStream nextAnimeBestStream(AnimeBestStream best, int delta);

// Settings file: "key=value" lines (audio=sub|dub|both, best_stream=off|sub|dub,
// auto_best=0|1 for older files). Missing files, unknown keys or bad values keep the
// defaults (Subbed, best stream off). An older file with auto_best=1 maps to the best
// stream for its audio choice.
AnimePrefs loadAnimePrefs(const std::string& path);
bool saveAnimePrefs(const std::string& path, const AnimePrefs& prefs);

// What a release name says about its audio. Add-on stream names (and torrent names) carry
// tags like "Sub", "Dub", "Dual Audio", "English", "Japanese"; many have no tag at all.
enum class ReleaseAudio { Unknown = 0, Sub = 1, Dub = 2, Dual = 3, Foreign = 4 };
ReleaseAudio releaseAudioTag(const std::string& name);

// 0 = matches the chosen audio (or has both), 1 = no tag (could match), 2 = tagged for
// the other audio, 3 = another language. With Both: Dual 0, Sub/Dub 1, Unknown 2,
// Foreign 3. Used for ordering and for auto-play.
int releaseAudioRank(ReleaseAudio tag, AnimeAudio audio);

// True when a release tag can be the chosen audio: Foreign never; for Both every other
// tag; for Subbed/Dubbed the matching tag, Dual or Unknown.
bool releaseAudioAllowed(ReleaseAudio tag, AnimeAudio audio);

// The preference check on a file's audio track language tags (ISO codes from mpv:
// "jpn"/"ja", "eng"/"en", "und", ...). Unknown tags always pass: a file without language
// tags cannot be told apart. Both accepts a Japanese or an English track.
bool audioTagIsEnglish(const std::string& tag);
bool audioTagIsJapanese(const std::string& tag);
bool audioTagIsUnknown(const std::string& tag);
bool audioMatchesPreference(const std::vector<std::string>& tags, AnimeAudio audio);

// Vidiio Anime auto-play: index of the next source to try, -1 when none is left.
// sources must be ordered best-first (sortSourcesForAudio). Working direct links come
// first; when none is left, torrents with unknown or positive seeders count (One Pace
// offers only torrents). Never a web page / broken playlist, an unverified direct link,
// a dead or 0-seeder torrent, or a release tagged for the other audio (or another
// language).
int pickBestStreamIndex(const std::vector<StreamSource>& sources,
                        AnimeAudio audio,
                        const std::vector<std::string>& triedUrls);

// Paged source list: 10 links per page, so page 1 holds the top working links.
constexpr int kAnimeSourcesPageSize = 10;
int sourcePageCount(int total, int pageSize = kAnimeSourcesPageSize);
int sourcePageFirst(int page, int total, int pageSize = kAnimeSourcesPageSize);
// Move the selection by delta and follow it to its page (clamped to the list).
void moveSourceSelection(int& sel, int& page, int total, int delta,
                         int pageSize = kAnimeSourcesPageSize);
// Jump to a page: clamps the page and selects its first link.
void goToSourcePage(int& sel, int& page, int total, int wantPage,
                    int pageSize = kAnimeSourcesPageSize);
