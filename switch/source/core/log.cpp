// Diagnostics log: file output with rotation, a test sink, URL redaction and formatting.
#include "log.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <utility>

namespace applog {

namespace {

std::mutex g_mutex;
std::FILE* g_file = nullptr;
std::function<void(const std::string&)> g_sink;
size_t g_bytes = 0;
bool g_limitLogged = false;

// Stop writing after this many bytes per run so a repeating error cannot fill the SD card.
constexpr size_t kMaxFileBytes = 4u * 1024u * 1024u;

bool startsWithNoCase(const std::string& s, size_t pos, const char* prefix) {
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (pos + i >= s.size()) return false;
        char a = s[pos + i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
        ++i;
    }
    return true;
}

// Characters that end a URL inside a log message.
bool isUrlStop(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\'' || c == '"' ||
           c == '(' || c == ')' || c == '<' || c == '>' || c == '`';
}

std::string timestamp() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    long long ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
    if (ms < 0) ms += 1000;
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d.%03d", tm.tm_year + 1900,
                  tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec,
                  static_cast<int>(ms));
    return std::string(buf);
}

const char* levelName(Level level) {
    switch (level) {
        case Level::Warn: return "WARN";
        case Level::Error: return "ERROR";
        case Level::Info:
        default: return "INFO";
    }
}

}  // namespace

std::string redactUrls(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size()) {
        const bool https = startsWithNoCase(text, i, "https://");
        const bool http = !https && startsWithNoCase(text, i, "http://");
        if (https || http) {
            size_t end = i + (https ? 8u : 7u);
            while (end < text.size() && !isUrlStop(text[end])) ++end;
            const std::string url = text.substr(i, end - i);
            const size_t cut = url.find_first_of("?#");
            if (cut == std::string::npos) {
                out += url;
            } else {
                out += url.substr(0, cut);
                out += (url[cut] == '#') ? "#<redacted>" : "?<redacted>";
            }
            i = end;
            continue;
        }
        out += text[i];
        ++i;
    }
    return out;
}

std::string urlHost(const std::string& url) {
    size_t start = std::string::npos;
    if (startsWithNoCase(url, 0, "https://")) {
        start = 8;
    } else if (startsWithNoCase(url, 0, "http://")) {
        start = 7;
    }
    if (start == std::string::npos || start >= url.size()) return std::string();
    size_t end = start;
    while (end < url.size() && url[end] != '/' && url[end] != '?' && url[end] != '#' &&
           url[end] != ':') {
        ++end;
    }
    return url.substr(start, end - start);
}

bool openFile(const std::string& path) {
    if (path.empty()) return false;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        std::fclose(g_file);
        g_file = nullptr;
    }
    g_sink = nullptr;

    // Keep the previous run's log for comparison: vidiio.log -> vidiio.prev.log.
    std::string prev = path + ".prev";
    if (path.size() > 4 && path.compare(path.size() - 4, 4, ".log") == 0) {
        prev = path.substr(0, path.size() - 4) + ".prev.log";
    }
    std::remove(prev.c_str());
    std::rename(path.c_str(), prev.c_str());  // no old file is fine
    g_file = std::fopen(path.c_str(), "wb");
    g_bytes = 0;
    g_limitLogged = false;
    return g_file != nullptr;
}

void close() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        std::fclose(g_file);
        g_file = nullptr;
    }
}

void setSink(std::function<void(const std::string&)> sink) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sink = std::move(sink);
}

bool enabled() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_file != nullptr || static_cast<bool>(g_sink);
}

void write(Level level, const char* tag, const std::string& message) {
    std::string msg = redactUrls(message);
    for (char& c : msg) {
        if (c == '\r' || c == '\n') c = ' ';
    }
    std::string line = timestamp() + " [" + levelName(level) + "] " + (tag ? tag : "app") + ": " +
                       msg + "\n";

    std::function<void(const std::string&)> sink;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_file) {
            if (g_bytes + line.size() > kMaxFileBytes) {
                if (!g_limitLogged) {
                    g_limitLogged = true;
                    const std::string note =
                        timestamp() + " [WARN] log: size limit of " +
                        std::to_string(kMaxFileBytes) + " bytes reached, further lines are skipped\n";
                    std::fwrite(note.data(), 1, note.size(), g_file);
                    std::fflush(g_file);
                }
                return;
            }
            std::fwrite(line.data(), 1, line.size(), g_file);
            g_bytes += line.size();
            std::fflush(g_file);
            return;
        }
        sink = g_sink;
    }
    if (sink) {
        while (!line.empty() && line.back() == '\n') line.pop_back();
        sink(line);
    }
}

void info(const char* tag, const std::string& message) { write(Level::Info, tag, message); }
void warn(const char* tag, const std::string& message) { write(Level::Warn, tag, message); }
void error(const char* tag, const std::string& message) { write(Level::Error, tag, message); }

}  // namespace applog
