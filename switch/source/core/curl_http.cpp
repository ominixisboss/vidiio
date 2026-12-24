// libcurl-backed HttpClient for the Switch build (mbedTLS TLS backend).
// One easy handle per call, so every method is safe to call from any worker thread.
#include "curl_http.h"

#include "log.h"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>

namespace {

void globalInitOnce() {
    static std::once_flag flag;
    std::call_once(flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::string lowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string trimAscii(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

struct WriteState {
    std::string* body = nullptr;
    size_t maxBytes = 0;
    bool truncated = false;
};

size_t writeCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
    WriteState* st = static_cast<WriteState*>(userdata);
    if (!st || !st->body) return 0;
    const size_t total = size * nmemb;
    if (total == 0) return 0;

    const size_t have = st->body->size();
    if (have >= st->maxBytes) {
        // Enough bytes already: abort the transfer. The caller treats this as success.
        st->truncated = true;
        return 0;
    }
    const size_t room = st->maxBytes - have;
    if (total > room) {
        st->body->append(ptr, room);
        st->truncated = true;
        return 0;
    }
    st->body->append(ptr, total);
    return total;
}

struct HeaderState {
    std::string contentType;
    long long contentLength = -1;
};

size_t headerCallback(char* buffer, size_t size, size_t nitems, void* userdata) {
    HeaderState* st = static_cast<HeaderState*>(userdata);
    const size_t len = size * nitems;
    if (!st || len == 0) return 0;

    std::string line(buffer, len);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();

    // A new response block (redirect, 100-continue) starts with the status line:
    // forget what the previous block said.
    if (line.empty() || line.compare(0, 5, "HTTP/") == 0) {
        st->contentType.clear();
        st->contentLength = -1;
        return len;
    }

    const size_t colon = line.find(':');
    if (colon == std::string::npos) return len;
    const std::string name = lowerAscii(trimAscii(line.substr(0, colon)));
    const std::string value = trimAscii(line.substr(colon + 1));

    if (name == "content-type") {
        st->contentType = value;
    } else if (name == "content-length") {
        if (!value.empty()) {
            char* end = nullptr;
            const long long parsed = std::strtoll(value.c_str(), &end, 10);
            if (end != value.c_str() && parsed >= 0) st->contentLength = parsed;
        }
    }
    return len;
}

// Host and port of an http(s) URL. Returns false for other schemes and IPv6 literals.
bool parseHostPort(const std::string& url, std::string& host, std::string& port) {
    size_t schemeEnd = 0;
    if (url.compare(0, 7, "http://") == 0) {
        schemeEnd = 7;
        port = "80";
    } else if (url.compare(0, 8, "https://") == 0) {
        schemeEnd = 8;
        port = "443";
    } else {
        return false;
    }
    const size_t slash = url.find_first_of("/?#", schemeEnd);
    std::string authority =
        url.substr(schemeEnd, slash == std::string::npos ? std::string::npos : slash - schemeEnd);
    const size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    if (authority.empty() || authority.find('[') != std::string::npos) return false;
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        const std::string p = authority.substr(colon + 1);
        if (p.empty() || p.size() > 5) return false;
        for (char c : p) {
            if (c < '0' || c > '9') return false;
        }
        port = p;
        authority = authority.substr(0, colon);
    }
    if (authority.empty()) return false;
    host = authority;
    return true;
}

bool isIPv4Literal(const std::string& host) {
    in_addr addr{};
    return inet_pton(AF_INET, host.c_str(), &addr) == 1;
}

// Every IPv4 address the system resolver returns for host, in resolver order.
std::vector<std::string> resolveIPv4(const std::string& host, const std::string& port) {
    std::vector<std::string> out;
    if (host.empty() || isIPv4Literal(host)) return out;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return out;
    for (addrinfo* ai = res; ai != nullptr; ai = ai->ai_next) {
        if (ai->ai_family != AF_INET || !ai->ai_addr) continue;
        char buf[INET_ADDRSTRLEN] = {};
        const auto* sin = reinterpret_cast<const sockaddr_in*>(ai->ai_addr);
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf))) {
            const std::string ip(buf);
            if (!ip.empty() && std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
        }
    }
    freeaddrinfo(res);
    return out;
}

struct AttemptResult {
    bool ok = false;
    long code = 0;
    int curlCode = 0;
    std::string error;
    bool timedOut = false;
    std::string body;
    std::string contentType;
    long long contentLength = -1;
};

// One request with its own easy handle. resolveEntry is a CURLOPT_RESOLVE line
// ("host:port:address") that pins the connection to one IPv4 address, or empty.
AttemptResult runAttempt(const std::string& url,
                         const std::vector<Header>& headers,
                         long budgetMs,
                         size_t cap,
                         bool rangeRequest,
                         const std::string* postBody,
                         const std::string& contentType,
                         const std::string& resolveEntry) {
    AttemptResult ar;

    CURL* curl = curl_easy_init();
    if (!curl) {
        ar.error = "curl_easy_init failed";
        ar.curlCode = CURLE_FAILED_INIT;
        return ar;
    }

    struct curl_slist* slist = nullptr;
    for (const Header& h : headers) {
        std::string line = h.name + ": " + h.value;
        struct curl_slist* next = curl_slist_append(slist, line.c_str());
        if (next) slist = next;  // on failure keep the list built so far
    }
    if (postBody && !contentType.empty()) {
        const std::string ct = "Content-Type: " + contentType;
        struct curl_slist* next = curl_slist_append(slist, ct.c_str());
        if (next) slist = next;
    }

    struct curl_slist* hosts = nullptr;
    if (!resolveEntry.empty()) hosts = curl_slist_append(hosts, resolveEntry.c_str());

    WriteState ws;
    ws.body = &ar.body;
    ws.maxBytes = cap;

    HeaderState hs;

    char errbuf[CURL_ERROR_SIZE];
    errbuf[0] = '\0';

    std::string range;
    if (rangeRequest) {
        range = "0-" + std::to_string(cap - 1);
    }

    const long timeout = budgetMs > 0 ? budgetMs : 15000L;
    const long connectTimeout = timeout < 8000L ? timeout : 8000L;

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connectTimeout);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout);
    // The Switch has no CA store, so certificate verification is off.
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "Vidiio/1.0 (Nintendo Switch)");
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ws);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCallback);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &hs);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    if (slist) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, slist);
    if (hosts) curl_easy_setopt(curl, CURLOPT_RESOLVE, hosts);
    if (rangeRequest) curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    if (postBody) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody->data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(postBody->size()));
    }

    const CURLcode res = curl_easy_perform(curl);

    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);

    const std::string errText = errbuf[0] ? std::string(errbuf) : std::string(curl_easy_strerror(res));

    // Aborting the write callback once the cap is reached is expected, not a failure:
    // the server answered (code > 0) and we already hold the bytes we wanted.
    const bool truncatedOk =
        res == CURLE_WRITE_ERROR && ws.truncated && code > 0 && !ar.body.empty();

    ar.code = code;
    ar.curlCode = static_cast<int>(res);
    ar.contentType = hs.contentType;
    ar.contentLength = hs.contentLength;
    ar.timedOut = (res == CURLE_OPERATION_TIMEDOUT);
    ar.ok = (res == CURLE_OK) || truncatedOk;
    ar.error = errText;

    curl_easy_cleanup(curl);
    if (slist) curl_slist_free_all(slist);
    if (hosts) curl_slist_free_all(hosts);
    return ar;
}

HttpResponse performRequest(const std::string& url,
                            const std::vector<Header>& headers,
                            long timeoutMs,
                            size_t maxBytes,
                            bool rangeRequest,
                            const std::string* postBody = nullptr,
                            const std::string& contentType = "") {
    HttpResponse out;

    // Cap the body at maxBytes; 0 would make the range "0-0" and the write cap useless.
    const size_t cap = maxBytes > 0 ? maxBytes : 1;
    const long timeout = timeoutMs > 0 ? timeoutMs : 15000L;

    // A host can have several IPv4 addresses where one accepts the connection but never
    // answers (seen with hd.plavio.site). curl waits on that address until the timeout,
    // so try the remaining resolver addresses with the leftover time.
    std::string host, port;
    std::vector<std::string> addrs;
    if (parseHostPort(url, host, port)) addrs = resolveIPv4(host, port);

    const auto started = std::chrono::steady_clock::now();
    auto elapsedMs = [&started]() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - started)
            .count();
    };

    AttemptResult last;
    bool ok = false;
    if (addrs.size() <= 1) {
        last = runAttempt(url, headers, timeout, cap, rangeRequest, postBody, contentType, "");
        ok = last.ok;
    } else {
        for (size_t i = 0; i < addrs.size(); ++i) {
            const long long left = static_cast<long long>(timeout) - elapsedMs();
            if (left < 1500) break;
            const long long addrsLeft = static_cast<long long>(addrs.size() - i);
            long long share = left;
            if (addrsLeft > 1) {
                // Cap the first address at about 8 s and keep at least 4 s for the next one:
                // a healthy multi-address host keeps most of the configured timeout, while a
                // stalled address is dropped early enough to try the others.
                share = std::min<long long>(8000, left - 4000);
                if (share < 2500) share = 2500;
                if (share > left) share = left;
            }
            // Keep the RESOLVE host lowercase: curl matches it against the normalised URL host.
            const std::string forced = lowerAscii(host) + ":" + port + ":" + addrs[i];
            AttemptResult a = runAttempt(url, headers, static_cast<long>(share), cap, rangeRequest,
                                         postBody, contentType, forced);
            last = a;
            if (a.ok) {
                ok = true;
                break;
            }
            // The server answered (or the transfer was aborted); another address will not help.
            if (a.code != 0 || a.curlCode == CURLE_WRITE_ERROR) break;
        }
    }

    out.code = last.code;
    out.body = std::move(last.body);
    out.contentType = std::move(last.contentType);
    out.contentLength = last.contentLength;
    out.timedOut = last.timedOut;
    if (!ok) {
        out.error = last.error.empty()
                        ? std::string(curl_easy_strerror(static_cast<CURLcode>(last.curlCode)))
                        : last.error;
        applog::warn("http", std::string(rangeRequest ? "probe" : (postBody ? "post" : "get")) + " " + url + " -> " +
                                 (out.timedOut ? "timeout" : out.error) + " after " +
                                 std::to_string(elapsedMs()) + " ms (curl " +
                                 std::to_string(last.curlCode) + ", http " +
                                 std::to_string(out.code) + ")");
    }
    return out;
}

}  // namespace

CurlHttpClient::CurlHttpClient() {
    globalInitOnce();
}

CurlHttpClient::~CurlHttpClient() = default;

HttpResponse CurlHttpClient::get(const std::string& url,
                                 const std::vector<Header>& headers,
                                 long timeoutMs,
                                 size_t maxBytes) {
    // Make sure the global init happened even if this object was built before main ran.
    globalInitOnce();
    return performRequest(url, headers, timeoutMs, maxBytes, false);
}

HttpResponse CurlHttpClient::probe(const std::string& url,
                                   const std::vector<Header>& headers,
                                   long timeoutMs,
                                   size_t maxBytes) {
    globalInitOnce();
    return performRequest(url, headers, timeoutMs, maxBytes, true);
}

HttpResponse CurlHttpClient::post(const std::string& url,
                                  const std::string& body,
                                  const std::string& contentType,
                                  const std::vector<Header>& headers,
                                  long timeoutMs,
                                  size_t maxBytes) {
    globalInitOnce();
    return performRequest(url, headers, timeoutMs, maxBytes, false, &body, contentType);
}
