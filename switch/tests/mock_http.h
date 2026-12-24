// In-memory HttpClient for the host tests. Thread-safe: fetchStreams/verifySources call it
// from several worker threads.
#pragma once

#include "core/http.h"

#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class MockHttpClient : public HttpClient {
public:
    // Route a GET (or probe) whose URL starts with prefix. Longest prefix wins.
    void onGet(const std::string& prefix, const HttpResponse& response) {
        std::lock_guard<std::mutex> lock(mu_);
        getRoutes_[prefix] = response;
    }
    void onProbe(const std::string& prefix, const HttpResponse& response) {
        std::lock_guard<std::mutex> lock(mu_);
        probeRoutes_[prefix] = response;
    }
    // Route a POST whose URL starts with prefix. Longest prefix wins.
    void onPost(const std::string& prefix, const HttpResponse& response) {
        std::lock_guard<std::mutex> lock(mu_);
        postRoutes_[prefix] = response;
    }
    // Last POST body received for routes starting with prefix.
    std::string lastPostBody(const std::string& prefix) const {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = postBodies_.find(prefix);
        return it == postBodies_.end() ? std::string() : it->second;
    }
    // Responses for probe(), consumed in order before probeRoutes_ is consulted.
    void queueProbe(const std::string& prefix, const HttpResponse& response) {
        std::lock_guard<std::mutex> lock(mu_);
        probeQueue_[prefix].push_back(response);
    }

    HttpResponse get(const std::string& url,
                     const std::vector<Header>&,
                     long,
                     size_t) override {
        std::lock_guard<std::mutex> lock(mu_);
        ++getCounts_[url];
        HttpResponse r = matchLocked(getRoutes_, url);
        if (r.code == 0 && r.error.empty()) r.error = "no mock GET route for " + url;
        return r;
    }

    HttpResponse probe(const std::string& url,
                       const std::vector<Header>&,
                       long,
                       size_t) override {
        std::lock_guard<std::mutex> lock(mu_);
        ++probeCounts_[url];
        for (auto& kv : probeQueue_) {
            if (url.compare(0, kv.first.size(), kv.first) == 0 && !kv.second.empty()) {
                HttpResponse r = kv.second.front();
                kv.second.pop_front();
                return r;
            }
        }
        HttpResponse r = matchLocked(probeRoutes_, url);
        if (r.code == 0 && r.error.empty()) r.error = "no mock probe route for " + url;
        return r;
    }

    HttpResponse post(const std::string& url,
                      const std::string& body,
                      const std::string&,
                      const std::vector<Header>&,
                      long,
                      size_t) override {
        std::lock_guard<std::mutex> lock(mu_);
        ++postCounts_[url];
        for (const auto& kv : postRoutes_) {
            if (url.compare(0, kv.first.size(), kv.first) == 0) postBodies_[kv.first] = body;
        }
        HttpResponse r = matchLocked(postRoutes_, url);
        if (r.code == 0 && r.error.empty()) r.error = "no mock POST route for " + url;
        return r;
    }

    int getCount(const std::string& url) const {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = getCounts_.find(url);
        return it == getCounts_.end() ? 0 : it->second;
    }
    int probeCount(const std::string& url) const {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = probeCounts_.find(url);
        return it == probeCounts_.end() ? 0 : it->second;
    }
    // Total get + probe calls whose URL starts with prefix.
    int totalRequestsMatching(const std::string& prefix) const {
        std::lock_guard<std::mutex> lock(mu_);
        int total = 0;
        for (const auto& kv : getCounts_)
            if (kv.first.compare(0, prefix.size(), prefix) == 0) total += kv.second;
        for (const auto& kv : probeCounts_)
            if (kv.first.compare(0, prefix.size(), prefix) == 0) total += kv.second;
        return total;
    }

private:
    static HttpResponse matchLocked(const std::map<std::string, HttpResponse>& routes,
                                    const std::string& url) {
        const std::string* best = nullptr;
        size_t bestLen = 0;
        for (const auto& kv : routes) {
            const std::string& prefix = kv.first;
            if (prefix.size() >= bestLen && url.compare(0, prefix.size(), prefix) == 0) {
                best = &prefix;
                bestLen = prefix.size();
            }
        }
        if (best == nullptr) return HttpResponse{};
        return routes.at(*best);
    }

    mutable std::mutex mu_;
    std::map<std::string, HttpResponse> getRoutes_;
    std::map<std::string, HttpResponse> probeRoutes_;
    std::map<std::string, std::deque<HttpResponse>> probeQueue_;
    std::map<std::string, int> getCounts_;
    std::map<std::string, int> probeCounts_;
    std::map<std::string, HttpResponse> postRoutes_;
    std::map<std::string, std::string> postBodies_;
    std::map<std::string, int> postCounts_;
};
