// Switch download engine: one worker thread streams a link with libcurl into
// sdmc:/switch/vidiio/downloads/ and keeps an index so downloads survive restarts.
// Switch-only: libcurl, pthreads and POSIX file calls.
#include "download_engine.h"

#include "../core/log.h"
#include "../core/strutil.h"

#include <curl/curl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace vidiio::downloads {
namespace {

constexpr const char* kStorageDir = "sdmc:/switch/vidiio/downloads/";
constexpr const char* kDirNoSlash = "sdmc:/switch/vidiio/downloads";
constexpr const char* kSwitchDir = "sdmc:/switch";
constexpr const char* kRootDir = "sdmc:/switch/vidiio";
constexpr const char* kUserAgent = "Vidiio/1.0 (Nintendo Switch)";

// Abort kinds stored in Impl::abortKind.
constexpr int kAbortPause = 1;
constexpr int kAbortCancel = 2;

struct Impl {
    std::mutex m;
    std::condition_variable cv;      // wakes the worker when an entry becomes Queued
    std::condition_variable doneCv;  // wakes removeFile() when the worker stops an entry
    std::thread worker;
    bool started = false;
    bool stopping = false;
    std::vector<DownloadEntry> entries;
    std::string activeId;            // entry being downloaded now (empty when idle)
    std::string eraseId;             // entry removeFile() wants erased once the worker stops it
    std::atomic<int> abortKind{0};   // 0 none, kAbortPause, kAbortCancel
    std::atomic<long long> liveDone{0};
    std::atomic<long long> liveTotal{-1};
    long long idSeq = 0;
};

// Never destroyed: the worker thread and atexit ordering stay simple.
Impl& impl() {
    static Impl* p = new Impl();
    return *p;
}

std::string indexFilePath() {
    return std::string(kStorageDir) + "index.json";
}

bool isHttpUrl(const std::string& url) {
    return strutil::startsWith(url, "http://") || strutil::startsWith(url, "https://");
}

void ensureCurl() {
    static std::once_flag flag;
    std::call_once(flag, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

void ensureDir() {
    mkdir(kSwitchDir, 0777);
    mkdir(kRootDir, 0777);
    mkdir(kDirNoSlash, 0777);
}

long long fileSize(const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) != 0) return -1;
    return static_cast<long long>(st.st_size);
}

bool fileExists(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

bool readWholeFile(const std::string& path, std::string& out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    const bool ok = std::ferror(f) == 0;
    std::fclose(f);
    return ok;
}

bool writeWholeFile(const std::string& path, const std::string& data) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const size_t written = std::fwrite(data.data(), 1, data.size(), f);
    std::fflush(f);
    fsync(fileno(f));
    const bool closed = std::fclose(f) == 0;
    return written == data.size() && closed;
}

// Caller holds Impl::m.
void saveIndexLocked(Impl& im) {
    const std::string path = indexFilePath();
    const std::string tmp = path + ".tmp";
    const std::string data = downloadIndexToJson(im.entries);
    if (!writeWholeFile(tmp, data)) {
        std::remove(tmp.c_str());
        applog::warn("downloads", "could not write download index " + path);
        return;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        // The Switch SD filesystem refuses to rename onto an existing file: remove it first.
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) != 0) {
            std::remove(tmp.c_str());
            applog::warn("downloads", "could not replace download index " + path);
        }
    }
}

std::vector<DownloadEntry>::iterator findEntryLocked(Impl& im, const std::string& id) {
    return std::find_if(im.entries.begin(), im.entries.end(),
                        [&id](const DownloadEntry& e) { return e.id == id; });
}

std::vector<DownloadEntry>::iterator findQueuedLocked(Impl& im) {
    return std::find_if(im.entries.begin(), im.entries.end(),
                        [](const DownloadEntry& e) { return e.state == DownloadState::Queued; });
}

bool hasQueuedLocked(const Impl& im) {
    for (const DownloadEntry& e : im.entries) {
        if (e.state == DownloadState::Queued) return true;
    }
    return false;
}

std::string shorten(const std::string& s, size_t maxLen) {
    if (s.size() <= maxLen) return s;
    return s.substr(0, maxLen) + "...";
}

// State shared between the curl callbacks and runDownload().
struct DlState {
    std::FILE* f = nullptr;
    std::string path;
    std::string title;
    std::atomic<long long>* done = nullptr;
    std::atomic<long long>* total = nullptr;
    std::atomic<int>* abortKind = nullptr;
    bool resumeAsked = false;     // CURLOPT_RESUME_FROM_LARGE was set
    bool restartOnWrite = false;  // server ignored the Range and answered 200
    bool restarted = false;
    long long startOffset = 0;
    long lastStatus = 0;
    long long lastContentLength = -1;
    int nextLogPct = 25;
    std::string ioError;
};

size_t writeCb(char* ptr, size_t size, size_t nmemb, void* ud) {
    DlState* st = static_cast<DlState*>(ud);
    const size_t n = size * nmemb;
    if (!st || !st->f) return 0;
    if (st->restartOnWrite) {
        st->restartOnWrite = false;
        std::fclose(st->f);
        st->f = std::fopen(st->path.c_str(), "wb");
        if (!st->f) {
            st->ioError = "cannot write file";
            return 0;
        }
        st->restarted = true;
        st->done->store(0);
        st->total->store(-1);
        st->nextLogPct = 25;
    }
    const size_t w = std::fwrite(ptr, 1, n, st->f);
    if (w != n) {
        st->ioError = "SD card write failed";
        return 0;
    }
    st->done->fetch_add(static_cast<long long>(w));
    return w;
}

size_t headerCb(char* buffer, size_t size, size_t nitems, void* ud) {
    DlState* st = static_cast<DlState*>(ud);
    const size_t len = size * nitems;
    if (!st || len == 0) return 0;
    std::string line(buffer, len);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.compare(0, 5, "HTTP/") == 0) {
        const size_t sp = line.find(' ');
        const long code = sp == std::string::npos ? 0 : std::strtol(line.c_str() + sp + 1, nullptr, 10);
        st->lastStatus = code;
        st->lastContentLength = -1;
        if (code == 200 && st->resumeAsked && !st->restarted) st->restartOnWrite = true;
        return len;
    }
    const size_t colon = line.find(':');
    if (colon == std::string::npos) return len;
    std::string name = strutil::toLower(strutil::trim(line.substr(0, colon)));
    if (name == "content-length") {
        const std::string value = strutil::trim(line.substr(colon + 1));
        if (!value.empty()) {
            char* end = nullptr;
            const long long parsed = std::strtoll(value.c_str(), &end, 10);
            if (end != value.c_str() && parsed >= 0) st->lastContentLength = parsed;
        }
    }
    return len;
}

int xferCb(void* ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    DlState* st = static_cast<DlState*>(ud);
    (void)dlnow;
    if (!st) return 0;
    if (st->abortKind->load() != 0) return 1;
    if (st->total->load() <= 0 && dltotal > 0) {
        const long long base =
            (st->resumeAsked && !st->restarted && st->lastStatus == 206) ? st->startOffset : 0;
        st->total->store(base + static_cast<long long>(dltotal));
    }
    if (st->nextLogPct <= 75) {
        const long long total = st->total->load();
        const long long done = st->done->load();
        if (total > 0) {
            int pct = static_cast<int>(done * 100 / total);
            if (pct > 100) pct = 100;
            if (pct >= st->nextLogPct) {
                applog::info("downloads", st->title + ": " + std::to_string(pct) + "% (" +
                                               formatBytes(done) + " / " + formatBytes(total) + ")");
                st->nextLogPct += 25;
            }
        }
    }
    return 0;
}

struct DlResult {
    DownloadState state = DownloadState::Failed;
    long long bytesDone = 0;
    long long bytesTotal = -1;
    std::string error;
    bool deleteFile = false;
};

// Runs on the worker thread. Does not hold Impl::m.
DlResult runDownload(const DownloadEntry& job, Impl& im) {
    DlResult res;
    const std::string path =
        job.filePath.empty() ? std::string(kStorageDir) + job.fileName : job.filePath;
    if (isHlsUrl(job.url)) {
        res.error = "HLS streams cannot be downloaded";
        applog::warn("downloads", "\"" + job.title + "\": " + res.error);
        return res;
    }
    if (!isHttpUrl(job.url)) {
        res.error = "not an http(s) link";
        applog::warn("downloads", "\"" + job.title + "\": " + res.error);
        return res;
    }

    ensureCurl();
    CURL* curl = curl_easy_init();
    if (!curl) {
        res.error = "curl init failed";
        applog::error("downloads", "\"" + job.title + "\": " + res.error);
        return res;
    }

    long long have = fileSize(path);
    if (have < 0) have = 0;
    if (job.bytesTotal > 0 && have > job.bytesTotal) {
        std::remove(path.c_str());
        have = 0;
    }

    const auto started = std::chrono::steady_clock::now();

    for (int attempt = 0; attempt < 2; ++attempt) {
        const bool wantResume = have > 0 && attempt == 0;
        if (attempt == 1) {
            std::remove(path.c_str());
            have = 0;
        }
        const long long startOffset = wantResume ? have : 0;

        DlState st;
        st.path = path;
        st.title = job.title;
        st.done = &im.liveDone;
        st.total = &im.liveTotal;
        st.abortKind = &im.abortKind;
        st.resumeAsked = wantResume;
        st.startOffset = startOffset;
        im.liveDone.store(startOffset);
        im.liveTotal.store(job.bytesTotal > 0 ? job.bytesTotal : -1);

        st.f = std::fopen(path.c_str(), wantResume ? "ab" : "wb");
        if (!st.f) {
            res.error = "cannot open file";
            res.bytesDone = 0;
            res.bytesTotal = job.bytesTotal;
            break;
        }

        struct curl_slist* slist = nullptr;
        for (const Header& h : job.headers) {
            if (h.name.empty()) continue;
            const std::string line = h.name + ": " + h.value;
            struct curl_slist* next = curl_slist_append(slist, line.c_str());
            if (next) slist = next;
        }

        char errbuf[CURL_ERROR_SIZE];
        errbuf[0] = '\0';
        curl_easy_reset(curl);
        curl_easy_setopt(curl, CURLOPT_URL, job.url.c_str());
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, kUserAgent);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &st);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerCb);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &st);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &st);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
        if (slist) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, slist);
        if (wantResume) {
            curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, static_cast<curl_off_t>(startOffset));
        }

        const CURLcode rc = curl_easy_perform(curl);
        if (slist) curl_slist_free_all(slist);

        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        const std::string curlErr =
            errbuf[0] ? std::string(errbuf) : std::string(curl_easy_strerror(rc));

        if (st.f) {
            std::fflush(st.f);
            fsync(fileno(st.f));
            std::fclose(st.f);
            st.f = nullptr;
        }

        const int abort = im.abortKind.load();
        const long long done = im.liveDone.load();
        long long total = -1;
        if (st.lastContentLength >= 0 && (st.lastStatus == 200 || st.lastStatus == 206)) {
            const long long base = st.lastStatus == 206
                                       ? (st.restarted ? 0 : (wantResume ? startOffset : 0))
                                       : 0;
            total = base + st.lastContentLength;
        } else if (job.bytesTotal > 0) {
            total = job.bytesTotal;
        }

        if (abort == kAbortPause) {
            res.state = DownloadState::Paused;
            res.bytesDone = done > 0 ? done : 0;
            res.bytesTotal = total;
            res.error.clear();
            applog::info("downloads", "paused \"" + job.title + "\" at " + formatBytes(res.bytesDone));
            break;
        }
        if (abort == kAbortCancel) {
            res.state = DownloadState::Cancelled;
            res.bytesDone = 0;
            res.bytesTotal = -1;
            res.deleteFile = true;
            applog::info("downloads", "cancelled \"" + job.title + "\"");
            break;
        }
        if (code == 416 && attempt == 0 && have > 0) {
            // The partial file was already complete or larger than the remote file: start over.
            continue;
        }
        if (rc == CURLE_OK && code >= 200 && code < 300) {
            if (done <= 0) {
                res.error = "empty download";
                res.bytesDone = 0;
                res.bytesTotal = total;
                break;
            }
            res.state = DownloadState::Done;
            res.bytesDone = done;
            res.bytesTotal = total > 0 ? total : done;
            res.error.clear();
            const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - started)
                                     .count();
            const double secs = ms > 0 ? static_cast<double>(ms) / 1000.0 : 0.001;
            const double mbps = (static_cast<double>(done) / (1024.0 * 1024.0)) / secs;
            char speed[32];
            std::snprintf(speed, sizeof(speed), "%.2f", mbps);
            char secText[32];
            std::snprintf(secText, sizeof(secText), "%.1f", secs);
            applog::info("downloads", "done \"" + job.title + "\" " + formatBytes(res.bytesDone) +
                                           " in " + secText + " s (" + speed + " MB/s) -> " +
                                           job.fileName);
            break;
        }

        if (!st.ioError.empty()) {
            res.error = st.ioError;
        } else if (code >= 400) {
            res.error = "HTTP " + std::to_string(code);
        } else if (rc != CURLE_OK) {
            res.error = shorten(curlErr.empty() ? "network error" : curlErr, 90);
        } else {
            res.error = "HTTP " + std::to_string(code);
        }
        res.bytesDone = done > 0 ? done : 0;
        res.bytesTotal = total;
        applog::warn("downloads", "\"" + job.title + "\" failed: " + res.error + " (" +
                                       std::to_string(res.bytesDone) + " bytes kept)");
        break;
    }

    curl_easy_cleanup(curl);
    return res;
}

// Runs on the worker thread right after runDownload(). Takes Impl::m.
void applyResult(Impl& im, const std::string& id, const DlResult& res) {
    std::lock_guard<std::mutex> lk(im.m);
    im.activeId.clear();
    auto it = findEntryLocked(im, id);
    if (im.eraseId == id) {
        im.eraseId.clear();
        if (it != im.entries.end()) {
            if (!it->filePath.empty()) std::remove(it->filePath.c_str());
            im.entries.erase(it);
        }
    } else if (it != im.entries.end()) {
        it->state = res.state;
        it->bytesDone = res.bytesDone;
        it->bytesTotal = res.bytesTotal;
        it->error = res.error;
        if (res.deleteFile && !it->filePath.empty()) std::remove(it->filePath.c_str());
    }
    saveIndexLocked(im);
    im.doneCv.notify_all();
}

void workerLoop() {
    Impl& im = impl();
    for (;;) {
        DownloadEntry job;
        {
            std::unique_lock<std::mutex> lk(im.m);
            im.cv.wait(lk, [&im]() { return im.stopping || hasQueuedLocked(im); });
            if (im.stopping) break;
            auto it = findQueuedLocked(im);
            if (it == im.entries.end()) continue;
            it->state = DownloadState::Downloading;
            it->error.clear();
            job = *it;
            im.activeId = job.id;
            im.abortKind.store(0);
            im.liveDone.store(0);
            im.liveTotal.store(job.bytesTotal > 0 ? job.bytesTotal : -1);
            saveIndexLocked(im);
        }
        applog::info("downloads", "starting \"" + job.title + "\" (" + job.fileName + ")");
        DlResult res = runDownload(job, im);
        applyResult(im, job.id, res);
    }
}

}  // namespace

const char* storageDir() {
    return kStorageDir;
}

void init() {
    Impl& im = impl();
    std::lock_guard<std::mutex> lk(im.m);
    if (im.started) return;
    ensureCurl();
    ensureDir();

    std::string text;
    if (readWholeFile(indexFilePath(), text) && !text.empty()) {
        im.entries = downloadIndexFromJson(text);
    }

    std::vector<std::string> taken;
    for (const DownloadEntry& e : im.entries) {
        if (!e.fileName.empty()) taken.push_back(e.fileName);
    }
    bool changed = false;
    for (DownloadEntry& e : im.entries) {
        if (e.fileName.empty()) {
            e.fileName = uniqueFileName(sanitizeFileName(e.title, e.quality, e.url), taken);
            taken.push_back(e.fileName);
            changed = true;
        }
        const std::string wantPath = std::string(kStorageDir) + e.fileName;
        if (e.filePath != wantPath) {
            e.filePath = wantPath;
            changed = true;
        }
        if (e.state == DownloadState::Done && !fileExists(e.filePath)) {
            e.state = DownloadState::Failed;
            e.error = "File missing";
            e.bytesDone = 0;
            e.bytesTotal = -1;
            changed = true;
        }
    }
    if (changed && !im.entries.empty()) saveIndexLocked(im);

    im.stopping = false;
    im.activeId.clear();
    im.eraseId.clear();
    im.abortKind.store(0);
    im.started = true;
    im.worker = std::thread(workerLoop);
    applog::info("downloads", "ready: " + std::to_string(im.entries.size()) + " entries in " +
                                   kStorageDir);
}

void shutdown() {
    Impl& im = impl();
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lk(im.m);
        if (!im.started) return;
        im.stopping = true;
        if (!im.activeId.empty()) im.abortKind.store(kAbortPause);
        toJoin = std::move(im.worker);
    }
    im.cv.notify_all();
    if (toJoin.joinable()) toJoin.join();

    std::lock_guard<std::mutex> lk(im.m);
    im.started = false;
    im.activeId.clear();
    im.eraseId.clear();
    bool changed = false;
    for (DownloadEntry& e : im.entries) {
        if (e.state == DownloadState::Downloading || e.state == DownloadState::Queued) {
            e.state = DownloadState::Paused;
            changed = true;
        }
    }
    if (changed) saveIndexLocked(im);
    applog::info("downloads", "stopped");
}

std::string enqueue(const std::string& title,
                    const std::string& url,
                    const std::vector<Header>& headers,
                    const std::string& quality) {
    if (!isHttpUrl(url)) return std::string();
    Impl& im = impl();
    std::lock_guard<std::mutex> lk(im.m);
    if (!im.started || im.stopping) return std::string();

    DownloadEntry e;
    e.title = title.empty() ? "Untitled" : title;
    e.url = url;
    e.headers = headers;
    e.quality = quality;
    const long long now = static_cast<long long>(std::time(nullptr));
    for (int tries = 0; tries < 1000; ++tries) {
        e.id = "dl" + std::to_string(now) + "_" + std::to_string(++im.idSeq);
        if (findEntryLocked(im, e.id) == im.entries.end()) break;
    }
    std::vector<std::string> taken;
    taken.reserve(im.entries.size());
    for (const DownloadEntry& x : im.entries) {
        if (!x.fileName.empty()) taken.push_back(x.fileName);
    }
    e.fileName = uniqueFileName(sanitizeFileName(e.title, e.quality, e.url), taken);
    e.filePath = std::string(kStorageDir) + e.fileName;
    e.state = DownloadState::Queued;
    im.entries.push_back(e);
    saveIndexLocked(im);
    im.cv.notify_all();
    applog::info("downloads", "queued \"" + e.title + "\" -> " + e.fileName);
    return e.id;
}

std::vector<DownloadEntry> snapshot() {
    Impl& im = impl();
    std::lock_guard<std::mutex> lk(im.m);
    std::vector<DownloadEntry> out = im.entries;
    if (!im.activeId.empty()) {
        const long long done = im.liveDone.load();
        const long long total = im.liveTotal.load();
        for (DownloadEntry& e : out) {
            if (e.id == im.activeId && e.state == DownloadState::Downloading) {
                e.bytesDone = done;
                e.bytesTotal = total;
            }
        }
    }
    return out;
}

bool pause(const std::string& id) {
    Impl& im = impl();
    std::lock_guard<std::mutex> lk(im.m);
    auto it = findEntryLocked(im, id);
    if (it == im.entries.end()) return false;
    if (it->state == DownloadState::Queued) {
        it->state = DownloadState::Paused;
        saveIndexLocked(im);
        applog::info("downloads", "paused \"" + it->title + "\" before it started");
        return true;
    }
    if (it->state == DownloadState::Downloading && im.activeId == id) {
        im.abortKind.store(kAbortPause);
        return true;
    }
    return false;
}

bool resume(const std::string& id) {
    Impl& im = impl();
    std::lock_guard<std::mutex> lk(im.m);
    auto it = findEntryLocked(im, id);
    if (it == im.entries.end()) return false;
    if (it->state != DownloadState::Paused && it->state != DownloadState::Failed &&
        it->state != DownloadState::Cancelled) {
        return false;
    }
    if (it->state == DownloadState::Cancelled) {
        it->bytesDone = 0;
        it->bytesTotal = -1;
    }
    it->state = DownloadState::Queued;
    it->error.clear();
    saveIndexLocked(im);
    im.cv.notify_all();
    applog::info("downloads", "resuming \"" + it->title + "\"");
    return true;
}

bool cancel(const std::string& id) {
    Impl& im = impl();
    std::lock_guard<std::mutex> lk(im.m);
    auto it = findEntryLocked(im, id);
    if (it == im.entries.end()) return false;
    if (it->state == DownloadState::Done || it->state == DownloadState::Cancelled) return false;
    if (it->state == DownloadState::Downloading && im.activeId == id) {
        im.abortKind.store(kAbortCancel);
        return true;
    }
    it->state = DownloadState::Cancelled;
    it->bytesDone = 0;
    it->bytesTotal = -1;
    it->error.clear();
    if (!it->filePath.empty()) std::remove(it->filePath.c_str());
    saveIndexLocked(im);
    applog::info("downloads", "cancelled \"" + it->title + "\"");
    return true;
}

bool retry(const std::string& id) {
    return resume(id);
}

bool removeFile(const std::string& id) {
    Impl& im = impl();
    std::unique_lock<std::mutex> lk(im.m);
    auto it = findEntryLocked(im, id);
    if (it == im.entries.end()) return false;
    if (it->state == DownloadState::Downloading && im.activeId == id) {
        im.abortKind.store(kAbortCancel);
        im.eraseId = id;
        im.doneCv.wait_for(lk, std::chrono::seconds(15),
                           [&im, &id]() { return im.activeId != id; });
        it = findEntryLocked(im, id);
        if (it == im.entries.end()) return true;
        // The worker did not finish in time: erase now; its late result is dropped.
        if (im.eraseId == id) im.eraseId.clear();
    }
    if (!it->filePath.empty()) std::remove(it->filePath.c_str());
    im.entries.erase(it);
    saveIndexLocked(im);
    applog::info("downloads", "removed download " + id);
    return true;
}

}  // namespace vidiio::downloads
