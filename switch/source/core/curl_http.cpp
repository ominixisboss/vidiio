// libcurl-backed HttpClient for the Switch build (switch-curl / mbedtls).
// One easy handle per call, so every method is safe to call from any worker thread.
#include "curl_http.h"

#include "log.h"

#include <curl/curl.h>

#include <chrono>

#include <cctype>
#include <cstdlib>
#include <mutex>
#include <string>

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

HttpResponse performRequest(const std::string& url,
                            const std::vector<Header>& headers,
                            long timeoutMs,
                            size_t maxBytes,
                            bool rangeRequest,
                            const std::string* postBody = nullptr,
                            const std::string& contentType = "") {
    HttpResponse out;

    CURL* curl = curl_easy_init();
    if (!curl) {
        out.error = "curl_easy_init failed";
        return out;
    }

    // Cap the body at maxBytes; 0 would make the range "0-0" and the write cap useless.
    const size_t cap = maxBytes > 0 ? maxBytes : 1;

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

    WriteState ws;
    ws.body = &out.body;
    ws.maxBytes = cap;

    HeaderState hs;

    char errbuf[CURL_ERROR_SIZE];
    errbuf[0] = '\0';

    std::string range;
    if (rangeRequest) {
        range = "0-" + std::to_string(cap - 1);
    }

    const long timeout = timeoutMs > 0 ? timeoutMs : 15000L;

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 8000L);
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
    if (rangeRequest) curl_easy_setopt(curl, CURLOPT_RANGE, range.c_str());
    if (postBody) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postBody->data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(postBody->size()));
    }

    const auto started = std::chrono::steady_clock::now();
    const CURLcode res = curl_easy_perform(curl);
    const long long elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::steady_clock::now() - started)
                                    .count();

    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);

    const std::string errText = errbuf[0] ? std::string(errbuf) : std::string(curl_easy_strerror(res));

    // Aborting the write callback once the cap is reached is expected, not a failure:
    // the server answered (code > 0) and we already hold the bytes we wanted.
    const bool truncatedOk =
        res == CURLE_WRITE_ERROR && ws.truncated && code > 0 && !out.body.empty();

    out.code = code;
    out.contentType = hs.contentType;
    out.contentLength = hs.contentLength;
    out.timedOut = (res == CURLE_OPERATION_TIMEDOUT);
    if (res != CURLE_OK && !truncatedOk) {
        out.error = errText;
        applog::warn("http", std::string(rangeRequest ? "probe" : (postBody ? "post" : "get")) + " " + url + " -> " +
                                 (out.timedOut ? "timeout" : errText) + " after " +
                                 std::to_string(elapsedMs) + " ms (curl " +
                                 std::to_string(static_cast<int>(res)) + ", http " +
                                 std::to_string(code) + ")");
    }

    curl_easy_cleanup(curl);
    if (slist) curl_slist_free_all(slist);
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
