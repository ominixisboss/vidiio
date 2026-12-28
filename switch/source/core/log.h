// Small thread-safe diagnostics log shared by the core and the Switch UI.
// On the Switch it writes to sdmc:/switch/vidiio/vidiio.log; host tests can attach a sink.
#pragma once

#include <functional>
#include <string>

namespace applog {

enum class Level { Info, Warn, Error };

// Open path for writing and rotate the old file: <path> becomes <path>.prev (with ".log"
// replaced by ".prev.log" when present). A failed open leaves logging off; it never throws.
bool openFile(const std::string& path);
void close();

// Send lines to a custom function instead of a file (host tests). Pass nullptr to clear.
// The sink must not call back into applog.
void setSink(std::function<void(const std::string& line)> sink);

// True when a file or a sink is attached.
bool enabled();

// One line per call: "<date> <time> [LEVEL] tag: message\n". Multi-line messages are
// folded into one line and the query/fragment of every http(s) URL is removed, so tokens
// in query strings never reach the log file. The file stops growing at 4 MiB per run.
void write(Level level, const char* tag, const std::string& message);
void info(const char* tag, const std::string& message);
void warn(const char* tag, const std::string& message);
void error(const char* tag, const std::string& message);

// Replace the query string and fragment of every http(s) URL in text with "?<redacted>"
// (or "#<redacted>"). Everything else, including magnet URIs, is left as is.
std::string redactUrls(const std::string& text);

// Host part of an http(s) URL ("cdn.example.com" for "https://cdn.example.com:8080/a.mkv"),
// or "" when the URL has no http(s) scheme.
std::string urlHost(const std::string& url);

}  // namespace applog
