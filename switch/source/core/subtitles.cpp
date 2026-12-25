// Stremio subtitle addons: response parsing, language names and the concurrent fetch.
#include "subtitles.h"

#include "json.hpp"
#include "log.h"
#include "strutil.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <thread>
#include <utility>

namespace {

using nlohmann::json;

constexpr size_t kMaxTracksPerAddon = 60;
constexpr size_t kMaxMergedTracks = 2 * kMaxTracksPerAddon;
constexpr long kTimeoutMs = 15000;
constexpr int kMaxWorkers = 6;

// String field of a JSON object, or "" when absent / not a string.
std::string strField(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

bool isHttpUrl(const std::string& url) {
    const std::string lower = strutil::toLower(url);
    return strutil::startsWith(lower, "http://") || strutil::startsWith(lower, "https://");
}

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

// Last part of a URL path, without query or fragment ("https://h/sub/a.srt?x=1" -> "a.srt").
std::string lastPathSegment(const std::string& url) {
    std::string path = url;
    const size_t cut = path.find_first_of("?#");
    if (cut != std::string::npos) path = path.substr(0, cut);
    while (!path.empty() && path.back() == '/') path.pop_back();
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

}  // namespace

std::string subtitleLanguageName(const std::string& lang) {
    const std::string code = strutil::toLower(strutil::trim(lang));
    if (code.empty()) return "Unknown";

    struct Entry {
        const char* code;
        const char* name;
    };
    // Same ISO 639-1 (2 letters) and ISO 639-2 (3 letters, bibliographic and terminologic)
    // table as the Android SubtitleTrack.languageLabel.
    static const Entry kNames[] = {
        {"en", "English"},   {"es", "Spanish"},    {"fr", "French"},     {"de", "German"},
        {"it", "Italian"},   {"pt", "Portuguese"}, {"nl", "Dutch"},      {"pl", "Polish"},
        {"ru", "Russian"},   {"ar", "Arabic"},     {"tr", "Turkish"},    {"ja", "Japanese"},
        {"ko", "Korean"},    {"zh", "Chinese"},    {"hi", "Hindi"},      {"sv", "Swedish"},
        {"da", "Danish"},    {"fi", "Finnish"},    {"no", "Norwegian"},  {"cs", "Czech"},
        {"el", "Greek"},     {"he", "Hebrew"},     {"hu", "Hungarian"},  {"ro", "Romanian"},
        {"id", "Indonesian"},{"th", "Thai"},       {"vi", "Vietnamese"}, {"uk", "Ukrainian"},
        {"eng", "English"},  {"spa", "Spanish"},   {"fre", "French"},    {"fra", "French"},
        {"ger", "German"},   {"deu", "German"},    {"ita", "Italian"},   {"por", "Portuguese"},
        {"dut", "Dutch"},    {"nld", "Dutch"},     {"pol", "Polish"},    {"rus", "Russian"},
        {"ara", "Arabic"},   {"tur", "Turkish"},   {"jpn", "Japanese"},  {"kor", "Korean"},
        {"chi", "Chinese"},  {"zho", "Chinese"},   {"hin", "Hindi"},     {"swe", "Swedish"},
        {"dan", "Danish"},   {"fin", "Finnish"},   {"nor", "Norwegian"}, {"cze", "Czech"},
        {"ces", "Czech"},    {"gre", "Greek"},     {"ell", "Greek"},     {"heb", "Hebrew"},
        {"hun", "Hungarian"},{"rum", "Romanian"},  {"ron", "Romanian"},  {"ind", "Indonesian"},
        {"tha", "Thai"},     {"vie", "Vietnamese"},{"ukr", "Ukrainian"},
    };
    for (const Entry& e : kNames) {
        if (code == e.code) return e.name;
    }

    // Unrecognised: show the code as sent, with its first letter uppercased.
    std::string out = strutil::trim(lang);
    if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') {
        out[0] = static_cast<char>(out[0] - 'a' + 'A');
    }
    return out;
}

std::string formatSubtitleLabel(const SubtitleTrack& track) {
    const std::string langName = subtitleLanguageName(track.lang);
    std::string main = !track.label.empty() ? track.label : track.addonName;
    if (main.empty()) main = "Subtitle";
    std::string out = langName + " - " + main;
    if (!track.addonName.empty() && main != track.addonName) {
        out += " (" + track.addonName + ")";
    }
    return out;
}

std::vector<SubtitleTrack> parseSubtitlesResponse(const std::string& jsonText,
                                                  const std::string& addonName) {
    std::vector<SubtitleTrack> out;
    if (jsonText.empty()) return out;

    const json root = json::parse(jsonText, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return out;

    auto subtitlesIt = root.find("subtitles");
    if (subtitlesIt == root.end() || !subtitlesIt->is_array()) return out;

    std::vector<std::string> seenUrls;
    seenUrls.reserve(kMaxTracksPerAddon);
    for (const json& s : *subtitlesIt) {
        if (out.size() >= kMaxTracksPerAddon) break;
        if (!s.is_object()) continue;

        const std::string url = strutil::trim(strField(s, "url"));
        if (!isHttpUrl(url)) continue;

        const std::string rawId = strutil::trim(strField(s, "id"));
        const std::string lang = strutil::trim(strField(s, "lang"));

        std::string subId = rawId.empty() ? lastPathSegment(url) : rawId;
        if (subId.empty()) subId = url;

        SubtitleTrack track;
        track.addonName = addonName;
        track.id = "stremio:" + addonName + ":" + subId;
        track.url = url;
        track.lang = lang;
        // Same rule as the Android app: a meaningful id (longer than 3 characters and not
        // only digits) names the release, anything else shows the addon name.
        track.label = (rawId.size() > 3 && !allDigits(rawId)) ? rawId : addonName;
        if (track.label.empty()) track.label = subId;

        if (std::find(seenUrls.begin(), seenUrls.end(), url) != seenUrls.end()) continue;
        seenUrls.push_back(url);
        out.push_back(std::move(track));
    }
    return out;
}

void sortSubtitles(std::vector<SubtitleTrack>& tracks) {
    auto englishRank = [](const SubtitleTrack& t) {
        return subtitleLanguageName(t.lang) == "English" ? 0 : 1;
    };
    std::stable_sort(tracks.begin(), tracks.end(),
                     [&englishRank](const SubtitleTrack& a, const SubtitleTrack& b) {
                         const int ra = englishRank(a);
                         const int rb = englishRank(b);
                         if (ra != rb) return ra < rb;

                         const std::string langA = strutil::toLower(subtitleLanguageName(a.lang));
                         const std::string langB = strutil::toLower(subtitleLanguageName(b.lang));
                         if (langA != langB) return langA < langB;

                         const std::string labelA = strutil::toLower(a.label);
                         const std::string labelB = strutil::toLower(b.label);
                         if (labelA != labelB) return labelA < labelB;

                         return a.addonName < b.addonName;
                     });
}

std::vector<SubtitleTrack> fetchSubtitles(
    HttpClient& http,
    const std::vector<AddonManifest>& addons,
    const std::string& type,
    const std::string& id,
    const std::function<void(int, int)>& progress,
    int* failedCount) {
    if (failedCount) *failedCount = 0;
    std::vector<const AddonManifest*> jobs;
    for (const AddonManifest& addon : addons) {
        if (!addon.hasResource("subtitles")) continue;
        if (!addon.types.empty() && !addon.hasType(type)) continue;
        jobs.push_back(&addon);
    }

    const int total = static_cast<int>(jobs.size());
    if (total == 0) {
        applog::info("subtitles", "no enabled addon offers subtitles for " + type + " " + id);
        return {};
    }
    applog::info("subtitles", "request: " + type + " " + id + " | subtitle addons: " +
                                  std::to_string(total));

    std::vector<std::vector<SubtitleTrack>> results(static_cast<size_t>(total));
    std::atomic<int> next{0};
    std::atomic<int> done{0};
    std::atomic<int> failed{0};

    auto worker = [&]() {
        for (;;) {
            const int k = next.fetch_add(1);
            if (k >= total) break;
            const AddonManifest& addon = *jobs[static_cast<size_t>(k)];
            const std::string url =
                addon.baseUrl + "subtitles/" + type + "/" + strutil::urlEncode(id) + ".json";

            const auto started = std::chrono::steady_clock::now();
            const HttpResponse r = http.get(url, {}, kTimeoutMs);
            const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                            std::chrono::steady_clock::now() - started)
                                            .count();
            const std::string took = " in " + std::to_string(elapsedMs) + " ms";

            if (r.code >= 200 && r.code < 300 && !r.body.empty()) {
                std::vector<SubtitleTrack> tracks = parseSubtitlesResponse(r.body, addon.name);
                applog::info("subtitles", "subtitles from " + addon.name + ": " +
                                              std::to_string(tracks.size()) + took);
                results[static_cast<size_t>(k)] = std::move(tracks);
            } else {
                const std::string why = (r.code >= 200 && r.code < 300)
                                            ? std::string("empty body")
                                            : describeHttp(r);
                failed.fetch_add(1);
                applog::warn("subtitles", "subtitles from " + addon.name + " failed: " + why +
                                              took + " " + url);
            }

            const int finished = done.fetch_add(1) + 1;
            if (progress) progress(finished, total);
        }
    };

    const int workers = std::min(total, kMaxWorkers);
    std::vector<std::thread> threads;
    threads.reserve(static_cast<size_t>(workers));
    for (int i = 0; i < workers; ++i) threads.emplace_back(worker);
    for (std::thread& t : threads) t.join();

    std::vector<SubtitleTrack> out;
    std::vector<std::string> seenUrls;
    seenUrls.reserve(kMaxMergedTracks);
    for (std::vector<SubtitleTrack>& list : results) {
        for (SubtitleTrack& track : list) {
            if (out.size() >= kMaxMergedTracks) break;
            if (std::find(seenUrls.begin(), seenUrls.end(), track.url) != seenUrls.end()) {
                continue;
            }
            seenUrls.push_back(track.url);
            out.push_back(std::move(track));
        }
    }
    sortSubtitles(out);
    applog::info("subtitles", "found " + std::to_string(out.size()) + " subtitle tracks for " + id +
                                  " | addons failed: " + std::to_string(failed.load()) + " of " +
                                  std::to_string(total));
    if (failedCount) *failedCount = failed.load();
    return out;
}
