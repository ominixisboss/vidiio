// Vidiio Anime settings, audio tag detection and source paging.
#include "animeprefs.h"

#include "strutil.h"

#include <algorithm>
#include <cstdio>
#include <regex>
#include <string>

namespace {

bool writeWholeFile(const std::string& path, const std::string& data) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(data.data(), 1, data.size(), f);
    const bool closed = std::fclose(f) == 0;
    return written == data.size() && closed;
}

std::string normalizedLangTag(const std::string& tag) {
    std::string t = strutil::toLower(strutil::trim(tag));
    const size_t cut = t.find_first_of("-_");
    if (cut != std::string::npos) t.resize(cut);
    return t;
}

// "Dual Audio", "Dual-Audio", "Multi Audio", "Dual Language", ...
const std::regex& dualAudioRegex() {
    static const std::regex re("(^|[^a-z0-9])(dual|multi)[ ._-]?(audio|lang(uage)?)([^a-z0-9]|$)");
    return re;
}

// "Dub", "Dubbed", "MultiDub", "[Dubs-Empire]", "English Dub" (the word dub is enough).
const std::regex& dubRegex() {
    static const std::regex re("(^|[^a-z0-9])(dub|dubbed|dubs|dubbing|multidub)([^a-z0-9]|$)");
    return re;
}

// "Sub", "Subbed", "Multi-Subs", "Hardsub", "SubsPlease", "Erai-raws". Words like
// "Subtitle" or "Substitute" do not match.
const std::regex& subRegex() {
    static const std::regex re(
        "(^|[^a-z0-9])(sub|subbed|subs|hardsub|softsub|hardsubs|softsubs|subsplease|erai[ ._-]?raws)([^a-z0-9]|$)");
    return re;
}

const std::regex& japaneseRegex() {
    static const std::regex re("(^|[^a-z0-9])(japanese|jpn|jap)([^a-z0-9]|$)");
    return re;
}

const std::regex& englishRegex() {
    static const std::regex re("(^|[^a-z0-9])(english|eng)([^a-z0-9]|$)");
    return re;
}

// Other languages: a stream that says one of these (and not English or Japanese) is not
// a subbed or dubbed release for this choice. Same list as the Android app.
const std::regex& foreignRegex() {
    static const std::regex re(
        "(^|[^a-z0-9])(ita|italian|italiano|french|truefrench|vostfr|vff|vfq|german|deutsch|ger|"
        "spanish|espanol|latino|castellano|portuguese|pt-br|dublado|russian|rus|hindi|tamil|telugu|"
        "malayalam|polish|pl-dub|turkish|thai|arabic|czech|dutch|swedish|nordic|hungarian|"
        "korean-dub|chinese|mandarin|cantonese)([^a-z0-9]|$)");
    return re;
}

}  // namespace

const char* animeAudioLabel(AnimeAudio audio) {
    if (audio == AnimeAudio::Dubbed) return "Dubbed";
    if (audio == AnimeAudio::Both) return "Both";
    return "Subbed";
}

const char* animeAudioDetail(AnimeAudio audio) {
    if (audio == AnimeAudio::Dubbed) return "English audio";
    if (audio == AnimeAudio::Both) return "Japanese or English audio";
    return "Japanese audio, English subtitles";
}

const char* animeBestStreamLabel(AnimeBestStream best) {
    if (best == AnimeBestStream::Subbed) return "Best subbed";
    if (best == AnimeBestStream::Dubbed) return "Best dubbed";
    return "Off";
}

const char* animeBestStreamDetail(AnimeBestStream best) {
    if (best == AnimeBestStream::Subbed) return "find and play the best working subbed stream";
    if (best == AnimeBestStream::Dubbed) return "find and play the best working dubbed stream";
    return "pick a source from the list (page 1 has the top working links)";
}

AnimeAudio animeBestStreamAudio(AnimeBestStream best) {
    return best == AnimeBestStream::Dubbed ? AnimeAudio::Dubbed : AnimeAudio::Subbed;
}

AnimeAudio nextAnimeAudio(AnimeAudio audio, int delta) {
    const int count = 3;
    int v = (static_cast<int>(audio) + delta) % count;
    if (v < 0) v += count;
    return static_cast<AnimeAudio>(v);
}

AnimeBestStream nextAnimeBestStream(AnimeBestStream best, int delta) {
    const int count = 3;
    int v = (static_cast<int>(best) + delta) % count;
    if (v < 0) v += count;
    return static_cast<AnimeBestStream>(v);
}

AnimePrefs loadAnimePrefs(const std::string& path) {
    AnimePrefs prefs;
    if (path.empty()) return prefs;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return prefs;
    char buf[512];
    const size_t n = std::fread(buf, 1, sizeof(buf), f);
    std::fclose(f);
    const std::string text(buf, n);
    bool haveBestStream = false;
    bool legacyAutoBest = false;
    size_t pos = 0;
    while (pos < text.size()) {
        const size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? text.size() : nl + 1;
        line = strutil::trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = strutil::toLower(strutil::trim(line.substr(0, eq)));
        const std::string val = strutil::toLower(strutil::trim(line.substr(eq + 1)));
        if (key == "audio") {
            if (val == "dub" || val == "dubbed") prefs.audio = AnimeAudio::Dubbed;
            else if (val == "both" || val == "dual") prefs.audio = AnimeAudio::Both;
            else if (val == "sub" || val == "subbed") prefs.audio = AnimeAudio::Subbed;
        } else if (key == "best_stream") {
            if (val == "off" || val == "0" || val == "none" || val == "false") {
                prefs.bestStream = AnimeBestStream::Off;
                haveBestStream = true;
            } else if (val == "sub" || val == "subbed") {
                prefs.bestStream = AnimeBestStream::Subbed;
                haveBestStream = true;
            } else if (val == "dub" || val == "dubbed") {
                prefs.bestStream = AnimeBestStream::Dubbed;
                haveBestStream = true;
            }
        } else if (key == "auto_best" || key == "autoplay" || key == "auto_play") {
            if (val == "1" || val == "on" || val == "true" || val == "yes") legacyAutoBest = true;
            else if (val == "0" || val == "off" || val == "false" || val == "no") legacyAutoBest = false;
        }
    }
    // Older files have only auto_best=1: auto-play the best stream for the saved audio.
    if (!haveBestStream && legacyAutoBest) {
        prefs.bestStream = prefs.audio == AnimeAudio::Dubbed ? AnimeBestStream::Dubbed
                                                             : AnimeBestStream::Subbed;
    }
    return prefs;
}

bool saveAnimePrefs(const std::string& path, const AnimePrefs& prefs) {
    if (path.empty()) return false;
    std::string data = "audio=";
    data += prefs.audio == AnimeAudio::Dubbed ? "dub\n" : (prefs.audio == AnimeAudio::Both ? "both\n" : "sub\n");
    data += "best_stream=";
    data += prefs.bestStream == AnimeBestStream::Dubbed
                ? "dub\n"
                : (prefs.bestStream == AnimeBestStream::Subbed ? "sub\n" : "off\n");
    // Kept for older builds: they read auto_best=1 as auto-play on (their audio choice).
    data += "auto_best=";
    data += prefs.bestStream != AnimeBestStream::Off ? "1\n" : "0\n";
    const std::string tmp = path + ".tmp";
    if (!writeWholeFile(tmp, data)) {
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // Same fallback as theme.cpp: the Switch SD filesystem and the Windows CRT refuse
        // to rename onto an existing file.
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) == 0) return true;
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

ReleaseAudio releaseAudioTag(const std::string& name) {
    if (name.empty()) return ReleaseAudio::Unknown;
    const std::string s = strutil::toLower(name);
    const bool dualAudio = std::regex_search(s, dualAudioRegex());
    const bool dub = std::regex_search(s, dubRegex());
    const bool sub = std::regex_search(s, subRegex());
    const bool japanese = std::regex_search(s, japaneseRegex());
    const bool english = std::regex_search(s, englishRegex());
    // "Sub & Dub", "Multi-Dub ... Multi-Sub", or a multi-audio file that lists both
    // English and Japanese: both languages are in it.
    if (dualAudio || (dub && sub) || (japanese && english)) return ReleaseAudio::Dual;
    if (dub) return ReleaseAudio::Dub;
    if (sub || japanese) return ReleaseAudio::Sub;
    if (english) return ReleaseAudio::Dub;
    if (std::regex_search(s, foreignRegex())) return ReleaseAudio::Foreign;
    return ReleaseAudio::Unknown;
}

int releaseAudioRank(ReleaseAudio tag, AnimeAudio audio) {
    if (tag == ReleaseAudio::Dual) return 0;
    if (audio == AnimeAudio::Both) {
        if (tag == ReleaseAudio::Sub || tag == ReleaseAudio::Dub) return 1;
        if (tag == ReleaseAudio::Unknown) return 2;
        return 3;
    }
    if (audio == AnimeAudio::Subbed) {
        if (tag == ReleaseAudio::Sub) return 0;
        if (tag == ReleaseAudio::Unknown) return 1;
        if (tag == ReleaseAudio::Dub) return 2;
        return 3;
    }
    if (tag == ReleaseAudio::Dub) return 0;
    if (tag == ReleaseAudio::Unknown) return 1;
    if (tag == ReleaseAudio::Sub) return 2;
    return 3;
}

bool releaseAudioAllowed(ReleaseAudio tag, AnimeAudio audio) {
    if (tag == ReleaseAudio::Foreign) return false;
    if (tag == ReleaseAudio::Dual || tag == ReleaseAudio::Unknown) return true;
    if (audio == AnimeAudio::Both) return true;
    if (audio == AnimeAudio::Subbed) return tag == ReleaseAudio::Sub;
    return tag == ReleaseAudio::Dub;
}

bool audioTagIsEnglish(const std::string& tag) {
    const std::string t = normalizedLangTag(tag);
    return t == "en" || t == "eng";
}

bool audioTagIsJapanese(const std::string& tag) {
    const std::string t = normalizedLangTag(tag);
    return t == "ja" || t == "jpn" || t == "jp";
}

bool audioTagIsUnknown(const std::string& tag) {
    const std::string t = normalizedLangTag(tag);
    return t.empty() || t == "und" || t == "mis" || t == "zxx" || t == "unknown";
}

bool audioMatchesPreference(const std::vector<std::string>& tags, AnimeAudio audio) {
    if (tags.empty()) return true;
    bool anyUnknown = false;
    for (const std::string& tag : tags) {
        if (audioTagIsUnknown(tag)) {
            anyUnknown = true;
            continue;
        }
        if ((audio == AnimeAudio::Subbed || audio == AnimeAudio::Both) && audioTagIsJapanese(tag)) return true;
        if ((audio == AnimeAudio::Dubbed || audio == AnimeAudio::Both) && audioTagIsEnglish(tag)) return true;
    }
    // A file with an untagged track cannot be judged from its tags alone: accept it.
    return anyUnknown;
}

int pickBestStreamIndex(const std::vector<StreamSource>& sources,
                        AnimeAudio audio,
                        const std::vector<std::string>& triedUrls) {
    // Working direct links first, then torrents (One Pace offers only torrents). Inside
    // each group: best audio rank first, then list order (the sorted best-first order).
    int bestDirect = -1;
    int bestDirectRank = 99;
    int bestTorrent = -1;
    int bestTorrentRank = 99;
    for (int i = 0; i < static_cast<int>(sources.size()); ++i) {
        const StreamSource& s = sources[static_cast<size_t>(i)];
        if (s.url.empty()) continue;
        bool tried = false;
        for (const std::string& url : triedUrls) {
            if (url == s.url) {
                tried = true;
                break;
            }
        }
        if (tried) continue;
        const bool torrent = s.isTorrent || s.url.compare(0, 7, "magnet:") == 0;
        if (torrent) {
            // Torrents are judged by seeders: dead or 0-seeder torrents never play;
            // unknown seeders stay (One Pace sends no seeder count). Unknown direct links
            // are still left out.
            if (s.health.status == SourceStatus::DEAD || s.health.status == SourceStatus::CHECKING) continue;
            if (s.seeders == 0) continue;
        } else {
            if (s.health.status != SourceStatus::WORKING) continue;
            if (isNonVideoSource(s)) continue;
        }
        const ReleaseAudio tag = releaseAudioTag(s.serverName);
        if (!releaseAudioAllowed(tag, audio)) continue;  // other audio, or another language
        const int rank = releaseAudioRank(tag, audio);
        if (torrent) {
            if (bestTorrent < 0 || rank < bestTorrentRank) {
                bestTorrent = i;
                bestTorrentRank = rank;
            }
        } else if (bestDirect < 0 || rank < bestDirectRank) {
            bestDirect = i;
            bestDirectRank = rank;
        }
    }
    return bestDirect >= 0 ? bestDirect : bestTorrent;
}

int sourcePageCount(int total, int pageSize) {
    if (pageSize <= 0) pageSize = 1;
    if (total <= 0) return 1;
    return (total + pageSize - 1) / pageSize;
}

int sourcePageFirst(int page, int total, int pageSize) {
    if (pageSize <= 0) pageSize = 1;
    if (total <= 0) return 0;
    const int pages = sourcePageCount(total, pageSize);
    page = std::max(0, std::min(pages - 1, page));
    const int first = page * pageSize;
    return first < total ? first : 0;
}

void moveSourceSelection(int& sel, int& page, int total, int delta, int pageSize) {
    if (pageSize <= 0) pageSize = 1;
    if (total <= 0) {
        sel = 0;
        page = 0;
        return;
    }
    sel = std::max(0, std::min(total - 1, sel + delta));
    page = std::max(0, std::min(sourcePageCount(total, pageSize) - 1, sel / pageSize));
}

void goToSourcePage(int& sel, int& page, int total, int wantPage, int pageSize) {
    if (pageSize <= 0) pageSize = 1;
    const int pages = sourcePageCount(total, pageSize);
    page = std::max(0, std::min(pages - 1, wantPage));
    sel = sourcePageFirst(page, total, pageSize);
}
