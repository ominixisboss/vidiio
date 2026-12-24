// HTTP access used by the core. The Switch build uses libcurl (net_curl.cpp);
// host unit tests use a mock implementation.
#pragma once

#include "models.h"
#include <string>
#include <vector>

struct HttpResponse {
    long code = 0;                  // HTTP status; 0 when the request failed
    std::string body;               // response body (truncated to maxBytes)
    std::string contentType;        // Content-Type header value
    std::string error;              // libcurl error text when code == 0
    bool timedOut = false;          // true when the failure was a timeout
    long long contentLength = -1;   // Content-Length header, -1 when absent
};

class HttpClient {
public:
    virtual ~HttpClient() = default;

    // GET the whole body (capped at maxBytes). Never throws.
    virtual HttpResponse get(const std::string& url,
                             const std::vector<Header>& headers = {},
                             long timeoutMs = 15000,
                             size_t maxBytes = 8 * 1024 * 1024) = 0;

    // GET only the first maxBytes bytes (Range: bytes=0-(maxBytes-1)).
    // code is the HTTP status (200, 206, 403, ...), 0 on network error.
    virtual HttpResponse probe(const std::string& url,
                               const std::vector<Header>& headers = {},
                               long timeoutMs = 12000,
                               size_t maxBytes = 2047) = 0;
};
