// libcurl-backed HttpClient for the Switch build (switch-curl / mbedtls).
// Not compiled into the host tests.
#pragma once

#include "http.h"

class CurlHttpClient : public HttpClient {
public:
    CurlHttpClient();
    ~CurlHttpClient() override;

    CurlHttpClient(const CurlHttpClient&) = delete;
    CurlHttpClient& operator=(const CurlHttpClient&) = delete;

    // Thread-safe: each call uses its own easy handle. Redirects are followed.
    // TLS certificate verification is off: the Switch has no CA store.
    HttpResponse get(const std::string& url,
                     const std::vector<Header>& headers = {},
                     long timeoutMs = 15000,
                     size_t maxBytes = 8 * 1024 * 1024) override;

    HttpResponse probe(const std::string& url,
                       const std::vector<Header>& headers = {},
                       long timeoutMs = 12000,
                       size_t maxBytes = 2047) override;

    HttpResponse post(const std::string& url,
                      const std::string& body,
                      const std::string& contentType = "application/json",
                      const std::vector<Header>& headers = {},
                      long timeoutMs = 15000,
                      size_t maxBytes = 8 * 1024 * 1024) override;
};
