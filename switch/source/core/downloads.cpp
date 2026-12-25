// Download helpers: safe file names, size text and the persisted download index.
#include "downloads.h"

#include "json.hpp"
#include "strutil.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <set>

namespace {

using nlohmann::json;

const char* const kVideoExts[] = {".mp4", ".mkv", ".webm", ".mov", ".m4v", ".avi", ".ts",
                                  ".m2ts", ".mts", ".mpg", ".mpeg", ".vob", ".flv", ".wmv",
                                  ".asf", ".ogv", ".3gp", ".rmvb", ".divx", ".f4v"};
constexpr size_t kMaxStemLen = 80;
constexpr const char* kDot = " \xC2\xB7 ";  // UTF-8 middle dot, same separator the UI uses

bool isAsciiAlnum(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// The video extension a name already ends with (".mkv"), or "".
std::string endingVideoExt(const std::string& name) {
    const std::string lower = strutil::toLower(name);
    for (const char* ext : kVideoExts) {
        const size_t n = std::char_traits<char>::length(ext);
        if (lower.size() > n && lower.compare(lower.size() - n, n, ext) == 0) return ext;
    }
    return "";
}

// Path part of a URL without query or fragment ("https://h/a/b.mp4?x=1" -> "/a/b.mp4").
std::string urlPath(const std::string& url) {
    std::string s = url;
    const size_t scheme = s.find("://");
    if (scheme != std::string::npos) {
        const size_t slash = s.find('/', scheme + 3);
        s = slash == std::string::npos ? std::string() : s.substr(slash);
    }
    const size_t cut = s.find_first_of("?#");
    if (cut != std::string::npos) s = s.substr(0, cut);
    return s;
}

void trimEndJunk(std::string& s) {
    while (!s.empty()) {
        const char c = s.back();
        if (c == ' ' || c == '_' || c == '-' || c == '.') {
            s.pop_back();
        } else {
            break;
        }
    }
}

bool readNumber(const json& obj, const char* key, double& out) {
    auto it = obj.find(key);
    if (it == obj.end()) return false;
    if (it->is_number_integer()) {
        out = static_cast<double>(it->get<long long>());
        return true;
    }
    if (it->is_number_unsigned()) {
        out = static_cast<double>(it->get<unsigned long long>());
        return true;
    }
    if (it->is_number_float()) {
        const double v = it->get<double>();
        if (!std::isfinite(v)) return false;
        out = v;
        return true;
    }
    return false;
}

std::string stringField(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it == obj.end() || !it->is_string()) return std::string();
    return it->get<std::string>();
}

}  // namespace

const char* downloadStateLabel(DownloadState s) {
    switch (s) {
        case DownloadState::Queued: return "Queued";
        case DownloadState::Downloading: return "Downloading";
        case DownloadState::Paused: return "Paused";
        case DownloadState::Done: return "Done";
        case DownloadState::Failed: return "Failed";
        case DownloadState::Cancelled: return "Cancelled";
    }
    return "Paused";
}

const char* downloadStateKey(DownloadState s) {
    switch (s) {
        case DownloadState::Queued: return "queued";
        case DownloadState::Downloading: return "downloading";
        case DownloadState::Paused: return "paused";
        case DownloadState::Done: return "done";
        case DownloadState::Failed: return "failed";
        case DownloadState::Cancelled: return "cancelled";
    }
    return "paused";
}

DownloadState downloadStateFromKey(const std::string& key) {
    if (key == "done") return DownloadState::Done;
    if (key == "failed") return DownloadState::Failed;
    if (key == "cancelled") return DownloadState::Cancelled;
    // "paused", "queued", "downloading", empty or anything unknown: not running any more.
    return DownloadState::Paused;
}

std::string downloadExtensionHint(const std::string& url) {
    const std::string path = urlPath(url);
    const size_t slash = path.rfind('/');
    const std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = base.rfind('.');
    if (dot == std::string::npos || dot == 0) return std::string();
    const std::string ext = strutil::toLower(base.substr(dot));
    for (const char* known : kVideoExts) {
        if (ext == known) return ext;
    }
    return std::string();
}

bool isHlsUrl(const std::string& url) {
    const std::string lower = strutil::toLower(urlPath(url));
    return strutil::endsWith(lower, ".m3u8");
}

namespace {

bool isSepChar(char c) {
    return c == ' ' || c == '_' || c == '-' || c == '.';
}

// ASCII letters/digits stay; separators collapse to one (a space wins inside a run);
// every other byte becomes '_'. Leading and trailing separators are removed.
std::string cleanPart(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (isAsciiAlnum(c)) {
            out.push_back(static_cast<char>(c));
            continue;
        }
        char ch = '_';
        if (c == ' ' || c == '\t') {
            ch = ' ';
        } else if (c == '.' || c == '-' || c == '_') {
            ch = static_cast<char>(c);
        }
        if (out.empty()) continue;  // no leading separators
        if (isSepChar(out.back())) {
            if (ch == ' ' && out.back() != ' ') out.back() = ' ';
            continue;
        }
        out.push_back(ch);
    }
    trimEndJunk(out);
    return out;
}

}  // namespace

std::string sanitizeFileName(const std::string& title,
                             const std::string& quality,
                             const std::string& url) {
    std::string out = cleanPart(title);
    const std::string q = cleanPart(quality);
    if (!q.empty() && strutil::toLower(out).find(strutil::toLower(q)) == std::string::npos) {
        if (!out.empty()) out += " ";
        out += q;
    }
    trimEndJunk(out);
    if (out.size() > kMaxStemLen) {
        out.resize(kMaxStemLen);
        trimEndJunk(out);
    }
    if (out.empty()) out = "video";

    const std::string wantExt = downloadExtensionHint(url);
    const std::string haveExt = endingVideoExt(out);
    if (!wantExt.empty()) {
        if (haveExt == wantExt) return out;
        if (!haveExt.empty()) {
            out.resize(out.size() - haveExt.size());
            trimEndJunk(out);
            if (out.empty()) out = "video";
        }
        return out + wantExt;
    }
    if (!haveExt.empty()) return out;
    return out + ".mp4";
}

std::string uniqueFileName(const std::string& wanted, const std::vector<std::string>& taken) {
    std::set<std::string> used;
    for (const std::string& t : taken) used.insert(strutil::toLower(t));
    const std::string base = wanted.empty() ? "video.mp4" : wanted;
    if (!used.count(strutil::toLower(base))) return base;

    const std::string ext = endingVideoExt(base);
    const std::string stem = ext.empty() ? base : base.substr(0, base.size() - ext.size());
    for (int i = 2; i < 10000; ++i) {
        const std::string candidate = stem + " (" + std::to_string(i) + ")" + ext;
        if (!used.count(strutil::toLower(candidate))) return candidate;
    }
    return stem + " (copy)" + ext;
}

std::string formatBytes(long long bytes) {
    if (bytes <= 0) return "0 B";
    if (bytes < 1024) return std::to_string(bytes) + " B";
    static const char* const units[] = {"KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes) / 1024.0;
    int unit = 0;
    while (v >= 1024.0 && unit < 3) {
        v /= 1024.0;
        ++unit;
    }
    // Same one-decimal style as the Android Downloads screen.
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%.1f %s", v, units[unit]);
    return buf;
}

std::string downloadProgressText(const DownloadEntry& entry) {
    switch (entry.state) {
        case DownloadState::Done: {
            const long long size = entry.bytesTotal > 0 ? entry.bytesTotal
                                    : (entry.bytesDone > 0 ? entry.bytesDone : 0);
            if (size > 0) return std::string("Done") + kDot + formatBytes(size);
            return "Done";
        }
        case DownloadState::Failed:
            if (!entry.error.empty()) return std::string("Failed") + kDot + entry.error;
            return "Failed";
        case DownloadState::Cancelled:
            return "Cancelled";
        default:
            break;
    }
    if (entry.bytesTotal > 0) {
        long long pct = entry.bytesDone * 100 / entry.bytesTotal;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        return std::to_string(pct) + "%" + kDot + formatBytes(entry.bytesDone) + " / " +
               formatBytes(entry.bytesTotal);
    }
    return formatBytes(entry.bytesDone);
}

std::string downloadIndexToJson(const std::vector<DownloadEntry>& entries) {
    json root;
    root["version"] = 1;
    json arr = json::array();
    for (const DownloadEntry& e : entries) {
        json o;
        o["id"] = e.id;
        o["title"] = e.title;
        o["url"] = e.url;
        o["fileName"] = e.fileName;
        o["filePath"] = e.filePath;
        o["quality"] = e.quality;
        o["bytesDone"] = e.bytesDone;
        o["bytesTotal"] = e.bytesTotal;
        o["state"] = downloadStateKey(e.state);
        o["error"] = e.error;
        json hs = json::array();
        for (const Header& h : e.headers) {
            json ho;
            ho["name"] = h.name;
            ho["value"] = h.value;
            hs.push_back(std::move(ho));
        }
        o["headers"] = std::move(hs);
        arr.push_back(std::move(o));
    }
    root["entries"] = std::move(arr);
    return root.dump();
}

std::vector<DownloadEntry> downloadIndexFromJson(const std::string& text) {
    std::vector<DownloadEntry> out;
    if (text.empty()) return out;

    json root;
    try {
        root = json::parse(text, nullptr, false);
    } catch (...) {
        return out;
    }
    if (root.is_discarded() || !root.is_object()) return out;
    auto arrIt = root.find("entries");
    if (arrIt == root.end() || !arrIt->is_array()) return out;

    try {
        out.reserve(arrIt->size());
        for (const json& obj : *arrIt) {
            if (!obj.is_object()) continue;
            DownloadEntry e;
            e.id = stringField(obj, "id");
            e.url = stringField(obj, "url");
            if (e.id.empty()) continue;
            e.title = stringField(obj, "title");
            e.fileName = stringField(obj, "fileName");
            e.filePath = stringField(obj, "filePath");
            e.quality = stringField(obj, "quality");
            e.error = stringField(obj, "error");
            if (e.title.empty() && !e.fileName.empty()) e.title = e.fileName;

            double num = 0.0;
            if (readNumber(obj, "bytesDone", num) && num > 0.0) {
                e.bytesDone = static_cast<long long>(num);
            } else {
                e.bytesDone = 0;
            }
            if (readNumber(obj, "bytesTotal", num) && num > 0.0) {
                e.bytesTotal = static_cast<long long>(num);
            } else {
                e.bytesTotal = -1;
            }
            if (e.bytesTotal > 0 && e.bytesDone > e.bytesTotal) e.bytesDone = e.bytesTotal;

            e.state = downloadStateFromKey(stringField(obj, "state"));
            if (e.state == DownloadState::Done && e.bytesTotal <= 0 && e.bytesDone > 0) {
                e.bytesTotal = e.bytesDone;
            }
            if (e.state != DownloadState::Failed) e.error.clear();

            auto hsIt = obj.find("headers");
            if (hsIt != obj.end() && hsIt->is_array()) {
                for (const json& ho : *hsIt) {
                    if (!ho.is_object()) continue;
                    Header h;
                    h.name = stringField(ho, "name");
                    h.value = stringField(ho, "value");
                    if (!h.name.empty()) e.headers.push_back(std::move(h));
                }
            }
            out.push_back(std::move(e));
        }
    } catch (...) {
        return std::vector<DownloadEntry>();
    }
    return out;
}
