// Embedded BitTorrent video streaming for the Switch build (Switch-only, POSIX sockets).
// See torrentstream.h for the public API. The worker thread runs one poll() loop that
// handles trackers (HTTP announce through CurlHttpClient), peer sockets, BEP 9 metadata,
// piece downloads (SHA-1 checked) and the local HTTP Range server that mpv reads from.
#include "torrentstream.h"

#include "../core/curl_http.h"
#include "../core/log.h"
#include "../core/models.h"
#include "../core/mse.h"
#include "../core/strutil.h"
#include "../core/torrent.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <memory>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <set>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace {

constexpr int kDefaultPort = 18765;
constexpr int kPortTries = 12;
constexpr int kOurUtMetadataId = 1;
constexpr int kOurPexId = 2;
// 36 peers + 12 dials in flight + 8 HTTP clients + the listener stay under 64 poll fds (so
// libnx poll() keeps its stack buffer) and inside the bsd socket buffer pool.
constexpr int kMaxPeers = 36;
constexpr int kMaxPendingConnects = 12;
constexpr int kMaxHttpClients = 8;
constexpr int kPipelineBlocks = 32;  // first in-flight limit; grows with peer speed
constexpr int kMaxPipelineBlocks = 128;
constexpr long long kConnectTimeoutMs = 6000;
constexpr long long kMseHandshakeTimeoutMs = 8000;  // MSE has one more round trip
constexpr long long kConnectRetryMs = 10000;
constexpr long long kPeerIdleMs = 180000;  // keep choked peers: they may get an upload slot
constexpr long long kBlockStallMs = 15000;
constexpr long long kBlockReclaimMs = 5000;
constexpr int kReadAheadBytes = 4 * 1024 * 1024;
constexpr long long kTailPrefetchBytes = 4LL * 1024 * 1024;
constexpr int kMetaPieceBytes = 16384;
constexpr size_t kMaxMetadataBytes = 8 * 1024 * 1024;
constexpr long long kCacheCapBytes = 32LL * 1024 * 1024;
constexpr long long kMetaRequestTimeoutMs = 12000;  // silent metadata peers: start a piece over after this
constexpr long long kMetaRetryMs = 3000;            // ask a second peer for a piece after this
constexpr int kMetaMaxPeersPerPiece = 3;            // most peers asked for one metadata piece at once
constexpr long long kStallMs = 12000;

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void setNonBlocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void closeFd(int& fd) {
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

bool parseIpv4(const std::string& ip, uint32_t& hostOrderOut) {
    int parts[4] = {0, 0, 0, 0};
    int idx = 0;
    int cur = 0;
    bool any = false;
    for (char c : ip) {
        if (c >= '0' && c <= '9') {
            cur = cur * 10 + (c - '0');
            if (cur > 255) return false;
            any = true;
        } else if (c == '.') {
            if (!any || idx >= 3) return false;
            parts[idx++] = cur;
            cur = 0;
            any = false;
        } else {
            return false;
        }
    }
    if (!any || idx != 3) return false;
    parts[3] = cur;
    hostOrderOut = (static_cast<uint32_t>(parts[0]) << 24) | (static_cast<uint32_t>(parts[1]) << 16) |
                   (static_cast<uint32_t>(parts[2]) << 8) | static_cast<uint32_t>(parts[3]);
    return true;
}

std::string peerKey(const std::string& ip, int port) {
    return ip + ":" + std::to_string(port);
}

long long readU32(const std::string& s, size_t off) {
    return (static_cast<long long>(static_cast<unsigned char>(s[off])) << 24) |
           (static_cast<long long>(static_cast<unsigned char>(s[off + 1])) << 16) |
           (static_cast<long long>(static_cast<unsigned char>(s[off + 2])) << 8) |
           static_cast<long long>(static_cast<unsigned char>(s[off + 3]));
}

// ---------------------------------------------------------------------------
// Tracker announcer. Runs on lane threads (joined at stop): a slow or dead tracker must
// never block peer traffic or the local HTTP server. Peers found go into a queue that the
// worker loop drains. UDP (BEP 15) and HTTP(S) trackers run on separate parallel lanes, so
// dead UDP trackers cannot hold up HTTP announces (and the other way round).
// ---------------------------------------------------------------------------

struct AnnounceQueue {
    std::mutex mu;
    std::vector<std::pair<std::string, int>> peers;
    std::atomic<bool> stop{false};
    std::atomic<bool> finished{false};
    std::atomic<int> lanesRunning{1};  // announcer threads still in runAnnouncer
};

// One tracker to ask for peers: an HTTP(S) URL (with the two prebuilt announce URLs) or a
// BEP 15 UDP tracker (host and port; the announce packet is built for each request).
struct TrackerTarget {
    std::string url;
    std::string firstUrl;  // HTTP: event=started
    std::string againUrl;  // HTTP: regular re-announce, no event key
    UdpTrackerAddress udp;
    bool isUdp = false;
};

struct AnnouncerConfig {
    std::string infoHashHex;
    std::string peerId;
    int port = 0;
    unsigned int key = 0;
};

// Short name of a tracker for the log: "host:port" for UDP trackers, the host otherwise.
std::string trackerLabel(const std::string& url) {
    const UdpTrackerAddress addr = parseUdpTrackerUrl(url);
    if (addr.ok) return addr.host + ":" + std::to_string(addr.port);
    const std::string host = applog::urlHost(url);
    return host.empty() ? url : host;
}

// Wait for one UDP datagram on fd. Empty when nothing arrived before the timeout or when
// *stop becomes true (so a stop request does not wait for a tracker timeout).
std::string udpReceive(int fd, size_t maxBytes, long long timeoutMs,
                       const std::atomic<bool>* stop) {
    const long long deadline = nowMs() + timeoutMs;
    for (;;) {
        if (stop && stop->load()) return std::string();
        const long long left = deadline - nowMs();
        if (left <= 0) return std::string();
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        const int waitMs = static_cast<int>(left > 500 ? 500 : left);
        const int pr = poll(&pfd, 1, waitMs);
        if (pr < 0) {
            if (errno == EINTR) continue;
            return std::string();
        }
        if (pr == 0) continue;
        if (pfd.revents & (POLLERR | POLLNVAL)) return std::string();
        if (!(pfd.revents & POLLIN)) continue;
        std::string buf(maxBytes, '\0');
        const ssize_t n = recv(fd, &buf[0], buf.size(), 0);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            return std::string();
        }
        buf.resize(static_cast<size_t>(n));
        return buf;
    }
}

// One BEP 15 announce: connect (to get a connection id), then announce. The UDP socket is
// connected to the tracker address, so the announce goes to the same server address that
// sent the connection id (a tracker ignores an id that arrives from another address).
AnnounceResult udpTrackerAnnounce(const UdpTrackerAddress& addr,
                                  const AnnouncerConfig& cfg,
                                  long long timeoutMs,
                                  const std::atomic<bool>& stop) {
    AnnounceResult res;
    if (!addr.ok) {
        res.error = "bad udp tracker url";
        return res;
    }
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    struct addrinfo* list = nullptr;
    const std::string portStr = std::to_string(addr.port);
    if (getaddrinfo(addr.host.c_str(), portStr.c_str(), &hints, &list) != 0 || !list) {
        res.error = "dns failed";
        return res;
    }
    int tried = 0;
    for (struct addrinfo* ai = list; ai && tried < 2; ai = ai->ai_next) {
        if (ai->ai_family != AF_INET || !ai->ai_addr) continue;
        ++tried;
        int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) {
            res.error = "socket failed";
            continue;
        }
        setNonBlocking(fd);
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) != 0) {
            res.error = "connect failed";
            closeFd(fd);
            continue;
        }
        const unsigned int tx1 = cfg.key ^ static_cast<unsigned int>(nowMs());
        const std::string connectReq = buildUdpConnectRequest(tx1);
        if (send(fd, connectReq.data(), connectReq.size(), 0) !=
            static_cast<ssize_t>(connectReq.size())) {
            res.error = "send failed";
            closeFd(fd);
            continue;
        }
        const std::string connectReply = udpReceive(fd, 2048, timeoutMs, &stop);
        unsigned long long connectionId = 0;
        if (connectReply.empty()) {
            res.error = "connect timeout";
            closeFd(fd);
            continue;
        }
        if (!parseUdpConnectResponse(connectReply, tx1, connectionId)) {
            res.error = "bad connect response";
            closeFd(fd);
            continue;
        }
        const unsigned int tx2 = (tx1 * 2654435761u) ^ 0x9E3779B9u;
        const std::string announce = buildUdpAnnounceRequest(
            connectionId, tx2, cfg.infoHashHex, cfg.peerId, 16384, kUdpEventStarted, cfg.port, 100,
            cfg.key);
        if (send(fd, announce.data(), announce.size(), 0) !=
            static_cast<ssize_t>(announce.size())) {
            res.error = "send failed";
            closeFd(fd);
            continue;
        }
        const std::string reply = udpReceive(fd, 8 * 1024, timeoutMs + 1500, &stop);
        closeFd(fd);
        if (reply.empty()) {
            res.error = "announce timeout";
            continue;
        }
        res = parseUdpTrackerResponse(reply, tx2);
        break;  // the tracker answered (peers or an error)
    }
    freeaddrinfo(list);
    if (tried == 0) res.error = "no address";
    return res;
}

void runAnnouncer(std::shared_ptr<AnnounceQueue> q,
                  std::vector<TrackerTarget> targets,
                  AnnouncerConfig cfg,
                  std::string kind) {
    // Mark the queue finished when its last lane exits (every exit path goes through here).
    struct FinishGuard {
        const std::shared_ptr<AnnounceQueue>& q;
        ~FinishGuard() {
            if (q->lanesRunning.fetch_sub(1) <= 1) q->finished.store(true);
        }
    } finishGuard{q};
    applog::info("torrent", "announcer lane running (" + std::to_string(targets.size()) + " " +
                                kind + " trackers)");
    CurlHttpClient http;

    struct State {
        bool sentStarted = false;
        bool everOk = false;
        long long nextAtMs = 0;
        long long lastLogMs = 0;
    };
    std::vector<State> states(targets.size());

    constexpr long long kHttpTimeoutMs = 3000;  // short: a dead HTTP tracker gives up fast
    constexpr size_t kHttpMaxBytes = 2 * 1024 * 1024;
    constexpr long long kUdpTimeoutMs = 2000;
    constexpr long long kOkRefreshMs = 60000;   // ask a working tracker again after a minute
    constexpr long long kFailRetryMs = 40000;   // give a failing tracker another chance sooner
    constexpr long long kLoopBudgetMs = 12000;  // per pass, so dead trackers do not block the rest

    while (!q->stop.load()) {
        const long long batchStart = nowMs();
        bool triedAny = false;
        for (;;) {
            if (q->stop.load()) return;
            const long long now = nowMs();
            // The due tracker that has waited longest. All are due at start, so the first
            // pass asks every tracker that answers quickly.
            int pick = -1;
            for (int i = 0; i < static_cast<int>(targets.size()); ++i) {
                if (states[static_cast<size_t>(i)].nextAtMs > now) continue;
                if (pick < 0 || states[static_cast<size_t>(i)].nextAtMs <
                                    states[static_cast<size_t>(pick)].nextAtMs) {
                    pick = i;
                }
            }
            if (pick < 0) break;
            if (triedAny && now - batchStart >= kLoopBudgetMs) break;
            triedAny = true;

            TrackerTarget& t = targets[static_cast<size_t>(pick)];
            State& st = states[static_cast<size_t>(pick)];
            AnnounceResult ar;
            if (t.isUdp) {
                ar = udpTrackerAnnounce(t.udp, cfg, kUdpTimeoutMs, q->stop);
            } else {
                const std::string& url = st.sentStarted ? t.againUrl : t.firstUrl;
                const HttpResponse r = http.get(url, {}, kHttpTimeoutMs, kHttpMaxBytes);
                if (r.code == 200 && !r.body.empty()) {
                    ar = parseTrackerResponse(r.body);
                } else {
                    ar.error = (r.code == 200) ? std::string("empty body") : describeHttp(r);
                }
            }
            st.sentStarted = true;
            const long long doneAt = nowMs();
            const bool logIt = st.lastLogMs == 0 || doneAt - st.lastLogMs > 120000 ||
                               (!ar.ok && st.everOk);
            if (ar.ok) {
                {
                    std::lock_guard<std::mutex> lock(q->mu);
                    q->peers.insert(q->peers.end(), ar.peers.begin(), ar.peers.end());
                }
                st.nextAtMs = doneAt + kOkRefreshMs;
                if (logIt) {
                    std::string msg = "tracker " + trackerLabel(t.url) + ": " +
                                      std::to_string(ar.peers.size()) + " peers";
                    if (ar.seeders > 0) msg += ", " + std::to_string(ar.seeders) + " seeds";
                    msg += ", interval " + std::to_string(ar.intervalSec) + "s";
                    applog::info("torrent", msg);
                }
                st.everOk = true;
            } else {
                st.nextAtMs = doneAt + kFailRetryMs;
                if (logIt) {
                    applog::warn("torrent", "tracker " + trackerLabel(t.url) + " -> " +
                                                (ar.error.empty() ? std::string("no peers") : ar.error));
                }
            }
            if (logIt) st.lastLogMs = doneAt;
        }
        // Wait until the next tracker is due; poll the stop flag while waiting so a stop
        // request joins this thread at once.
        while (!q->stop.load()) {
            const long long now = nowMs();
            long long soonest = 0;
            bool any = false;
            for (const State& st : states) {
                if (!any || st.nextAtMs < soonest) {
                    soonest = st.nextAtMs;
                    any = true;
                }
            }
            if (!any || soonest <= now) break;
            const long long wait = soonest - now;
            std::this_thread::sleep_for(std::chrono::milliseconds(wait < 100 ? wait : 100));
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------

struct TorrentStream::Impl {
    struct Peer {
        int fd = -1;
        std::string addr;
        int port = 0;
        long long connectStartMs = 0;
        long long lastRecvMs = 0;
        long long lastBlockMs = 0;
        bool useMse = false;   // outgoing connection runs MSE/PE first
        bool mseDone = false;  // MSE handshake finished
        mse::Initiator mse;
        bool handshaked = false;
        bool supportsExt = false;
        bool choking = true;
        bool isSeed = false;
        std::string bitfield;        // raw peer bitfield (piece i = bit 0x80 >> (i % 8) of byte i / 8)
        bool bitfieldValid = false;  // a bitfield or have message has been seen
        int theirUtMetadataId = 0;
        int theirMetaSize = 0;  // metadata_size the peer advertised (0: none)
        int pendingMeta = -1;
        std::set<int> metaRejected;
        std::string inBuf;
        std::string outBuf;
        int curPiece = -1;
        std::set<int> pendingBlocks;
        int pipelineLimit = kPipelineBlocks;
        int blocksRecv = 0;      // blocks received in the current rate window
        long long rateMs = 0;    // start of the current rate window
        int badPieces = 0;
    };

    // One piece being downloaded, shared by one or more peers. Big pieces (16 MiB on
    // large torrents, 1024 blocks) finish much sooner when several peers request
    // different blocks of the same piece, and received blocks survive a peer drop.
    struct ActivePiece {
        std::vector<unsigned char> buf;
        std::vector<unsigned char> blockState;  // 0 = free, 1 = requested, 2 = have
        std::vector<long long> blockReqMs;      // when a block was requested
        int blocksTotal = 0;
        int haveBlocks = 0;
        int freeBlocks = 0;
        int holders = 0;
        int scan = 0;
    };

    struct PendingConnect {
        int fd = -1;
        std::string addr;
        int port = 0;
        long long startedMs = 0;
    };

    struct HttpClientState {
        int fd = -1;
        long long openedMs = 0;
        std::string req;
        std::string out;
        size_t outSent = 0;
        bool parsed = false;
        bool headersDone = false;
        bool headOnly = false;
        bool streaming = false;
        bool closeAfterHeaders = false;
        long long start = 0;
        long long end = -1;
        long long next = 0;
        long long bytesSent = 0;
    };

    struct CachedPiece {
        std::vector<unsigned char> data;
        long long lastUse = 0;
    };

    // Shared with the UI thread, guarded by mu.
    mutable std::mutex mu;
    Status shared;
    std::vector<FileEntry> sharedFiles;
    std::string sharedUrl;
    int pendingSelectFile = -1;
    bool selectRequested = false;

    std::atomic<bool> stopFlag{false};
    std::atomic<bool> activeFlag{false};
    std::thread worker;

    // Worker-only state.
    TorrentInfo info;
    std::string peerId;
    int listenFd = -1;
    int localPort = 0;
    CurlHttpClient http;

    std::vector<std::string> trackers;  // http(s) and udp
    std::vector<std::pair<std::string, int>> candidates;
    std::map<std::string, long long> triedAt;
    std::set<std::string> plainOnly;  // MSE failed here: dial this peer plain next time
    std::shared_ptr<AnnounceQueue> announceQ;  // written by the worker; read by the announcer copy
    // Announcer threads stay joinable: std::thread::detach() throws on devkitA64 because
    // pthread_detach() returns ENOSYS. Finished ones are joined here (start, cleanup, stop).
    std::vector<std::pair<std::shared_ptr<AnnounceQueue>, std::thread>> announcers;

    std::vector<Peer> peers;
    std::vector<PendingConnect> connecting;
    std::vector<HttpClientState> clients;

    // Metadata (BEP 9).
    struct MetaPieceAsk {
        int asked = 0;            // peers asked for this piece right now (rejects give it back)
        long long firstAskMs = 0; // first request; silent peers are dropped after the timeout
        long long lastAskMs = 0;  // last request; a second peer is asked after kMetaRetryMs
    };
    bool metaDone = false;
    bool metaInitFailed = false;
    int metaSize = 0;
    int metaPieceCount = 0;
    std::vector<unsigned char> metaBuf;
    std::vector<unsigned char> metaHave;
    std::vector<MetaPieceAsk> metaAsks;  // one per metadata piece

    // Selected file and piece cache.
    int preferredFile = -1;  // addon-chosen file (Stremio fileIdx), -1 = auto
    int fileIndex = -1;
    long long fileSize = 0;
    long long fileOffset = 0;
    int firstPiece = 0;
    int lastPiece = 0;
    long long totalPiecesInFile = 0;
    long long havePieces = 0;
    std::vector<unsigned char> pieceHave;
    std::map<int, ActivePiece> active;  // pieces in progress
    std::map<int, CachedPiece> cache;
    long long cacheBytes = 0;
    long long cacheCapBytes = kCacheCapBytes;
    // The header piece and the tail index are prefetched once at open. Fetching them
    // again after the cache evicted them would take peers away from the reader.
    bool headPrefetched = false;
    bool tailPrefetched = false;
    long long fallbackCursor = 0;
    std::vector<int> wantList;
    size_t urgentPieces = 0;  // leading wantList entries: reader pieces and prefetch
    long long lastReclaimMs = 0;

    // Connection diagnostics (logged as a summary in the first two minutes).
    long long sessionStartMs = 0;
    long long lastConnLogMs = 0;
    int connectTried = 0;
    long long lastSocketFailLogMs = 0;  // last "socket() failed" warning
    long long dialPauseUntilMs = 0;     // pause new dials after the socket pool is full
    int connectOk = 0;
    int connectRefused = 0;
    int connectTimeout = 0;
    int connectUnreachable = 0;
    int connectOther = 0;
    int preHsClosed = 0;
    int preHsBad = 0;
    int preHsTimeout = 0;
    int pexPeers = 0;
    int mseOk = 0;
    int mseRc4Count = 0;
    int msePlainCount = 0;
    int mseFailed = 0;
    unsigned long long rngState = 0;

    // Stats.
    long long lastProgressMs = 0;
    long long bytesWindow = 0;
    long long speedWindowStartMs = 0;
    double speedKBps = 0.0;
    long long lastStatusPushMs = 0;
    std::string lastPhase;
    std::string curPhase = "Starting";
    int curPeers = 0;
    int curSeeds = 0;
    std::string fatalError;

    Impl() { shared.phase = "Stopped"; }

    ~Impl() {
        stopFlag = true;
        if (worker.joinable()) worker.join();
        reapAnnouncers(true);
    }

    void resetSession();
    void run(const std::string& input);
    bool setupServer();
    void closeServer();
    bool loadSource(const std::string& raw, std::string& err);
    void startAnnouncer();
    void drainAnnouncedPeers();
    void addPeers(const std::vector<std::pair<std::string, int>>& list);
    int livePeerCount() const;
    void startConnects();
    void sweepConnecting();
    void logConnectStats(long long now);
    unsigned long long nextRandom64();
    std::string randomBytes(int n);
    void openPeer(int fd, const std::string& addr, int port);
    void handleMseFailed(Peer& p, const std::string& why);
    void queuePeer(Peer& p, const std::string& data);
    void dropPeer(Peer& p, const std::string& why);
    void sweepPeers();
    void closeClient(HttpClientState& c);
    void sweepClients();
    void handlePeerReadable(Peer& p, long long now);
    void processPeerMessage(Peer& p, const PeerMessage& m, long long now);
    void sendPeerWrites(Peer& p);
    void acceptClients(long long now);
    void handleClientReadable(HttpClientState& c, long long now);
    void parseClientRequest(HttpClientState& c, long long now);
    void sendClient(HttpClientState& c, long long now);
    void initMeta(int size);
    void scheduleMetadataRequests(long long now);
    void expireMetaRequests(long long now);
    bool checkMetadataReady();
    int pickInitialFile() const;
    bool setupSelectedFile(int idx);
    std::vector<int> computeWantedPieces();
    bool pieceCanTakePeer(int piece, int cap) const;
    int findPieceInRange(size_t from, size_t to, int cap, const Peer* peer) const;
    bool peerHasPiece(const Peer& p, int piece) const;
    void schedulePeers(long long now);
    void requestMoreBlocks(Peer& p);
    void reclaimStaleBlocks(long long now);
    void releaseCurrentPiece(Peer& p);
    bool pieceNeededNow(int piece) const;
    bool commitPiece(int idx, std::vector<unsigned char>&& data);
    void fail(const std::string& msg);
    void cleanup();
    void reapAnnouncers(bool waitAll);
    void updatePhase(long long now);
    void pushStatus(long long now);
};

void TorrentStream::Impl::resetSession() {
    info = TorrentInfo();
    peerId.clear();
    trackers.clear();
    candidates.clear();
    triedAt.clear();
    plainOnly.clear();
    rngState = 0;
    if (announceQ) announceQ->stop.store(true);
    announceQ.reset();
    peers.clear();
    connecting.clear();
    clients.clear();
    metaDone = false;
    metaInitFailed = false;
    metaSize = 0;
    metaPieceCount = 0;
    metaBuf.clear();
    metaHave.clear();
    metaAsks.clear();
    fileIndex = -1;
    fileSize = 0;
    fileOffset = 0;
    firstPiece = 0;
    lastPiece = 0;
    totalPiecesInFile = 0;
    havePieces = 0;
    pieceHave.clear();
    active.clear();
    cache.clear();
    cacheBytes = 0;
    cacheCapBytes = kCacheCapBytes;
    headPrefetched = false;
    tailPrefetched = false;
    fallbackCursor = 0;
    wantList.clear();
    urgentPieces = 0;
    lastReclaimMs = 0;
    sessionStartMs = nowMs();
    lastConnLogMs = sessionStartMs;
    connectTried = 0;
    lastSocketFailLogMs = 0;
    dialPauseUntilMs = 0;
    connectOk = 0;
    connectRefused = 0;
    connectTimeout = 0;
    connectUnreachable = 0;
    connectOther = 0;
    preHsClosed = 0;
    preHsBad = 0;
    preHsTimeout = 0;
    pexPeers = 0;
    mseOk = 0;
    mseRc4Count = 0;
    msePlainCount = 0;
    mseFailed = 0;
    lastProgressMs = 0;
    bytesWindow = 0;
    speedKBps = 0.0;
    speedWindowStartMs = 0;
    lastStatusPushMs = 0;
    lastPhase.clear();
    curPhase = "Starting";
    curPeers = 0;
    curSeeds = 0;
    fatalError.clear();
    listenFd = -1;
    localPort = 0;
}

bool TorrentStream::Impl::setupServer() {
    int lastErrno = 0;
    for (int i = 0; i < kPortTries; ++i) {
        const int port = kDefaultPort + i;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            lastErrno = errno;
            continue;
        }
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        setNonBlocking(fd);

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<unsigned short>(port));
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
            if (listen(fd, 8) == 0) {
                listenFd = fd;
                localPort = port;
                applog::info("torrent", "local server listening on 127.0.0.1:" + std::to_string(port));
                return true;
            }
            lastErrno = errno;
        } else {
            lastErrno = errno;
        }
        closeFd(fd);
    }
    applog::warn("torrent", "local server could not listen on 127.0.0.1:" + std::to_string(kDefaultPort) +
                                "-" + std::to_string(kDefaultPort + kPortTries - 1) + " (errno " +
                                std::to_string(lastErrno) + ")");
    return false;
}

void TorrentStream::Impl::closeServer() {
    closeFd(listenFd);
}

bool TorrentStream::Impl::loadSource(const std::string& raw, std::string& err) {
    const std::string input = strutil::trim(raw);
    const std::string lower = strutil::toLower(input);

    if (lower.compare(0, 7, "magnet:") == 0) {
        info = torrentFromMagnet(input);
        if (!info.ok) {
            err = info.error.empty() ? std::string("Bad magnet link") : info.error;
            return false;
        }
    } else if (lower.compare(0, 7, "http://") == 0 || lower.compare(0, 8, "https://") == 0) {
        applog::info("torrent", "fetching .torrent from " + applog::urlHost(input));
        const HttpResponse r = http.get(input, {}, 15000, 20 * 1024 * 1024);
        if (r.code != 200) {
            err = "Torrent file download failed: " + describeHttp(r);
            return false;
        }
        info = torrentFromTorrentBytes(r.body);
        if (!info.ok) {
            err = "Bad torrent file: " + (info.error.empty() ? std::string("parse error") : info.error);
            return false;
        }
    } else {
        std::string hex;
        hex.reserve(input.size());
        for (char c : input) hex.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        std::string bytes;
        if (hex.size() != 40 || !hexToBytes(hex, bytes) || bytes.size() != 20) {
            err = "Unsupported torrent link";
            return false;
        }
        info = torrentFromMagnet("magnet:?xt=urn:btih:" + hex);
        if (!info.ok) {
            err = "Bad torrent link";
            return false;
        }
    }

    // Built-in public trackers that still answer. They are always added before the link's
    // own trackers because many magnets only list dead trackers. UDP (BEP 15) trackers come
    // first, then HTTP ones (announced over the libcurl client); there is still no DHT.
    static const char* const kBuiltinTrackers[] = {
        "udp://tracker.opentrackr.org:1337/announce",
        "udp://open.stealth.si:80/announce",
        "udp://tracker.torrent.eu.org:451/announce",
        "udp://open.demonii.com:1337/announce",
        "udp://open.tracker.cl:1337/announce",
        "udp://tracker.qu.ax:6969/announce",
        "udp://tracker.dler.org:6969/announce",
        "http://tracker.opentrackr.org:1337/announce",
        "http://tracker.dler.org:6969/announce",
        "http://tracker2.dler.org:80/announce",
        "http://tracker.qu.ax:6969/announce",
        "http://open.tracker.cl:1337/announce",
    };
    for (const char* bt : kBuiltinTrackers) {
        trackers.push_back(bt);
    }
    for (const std::string& t : info.trackers) {
        const std::string tl = strutil::toLower(strutil::trim(t));
        if (tl.compare(0, 7, "http://") == 0 || tl.compare(0, 8, "https://") == 0 ||
            tl.compare(0, 6, "udp://") == 0) {
            const std::string trimmed = strutil::trim(t);
            if (std::find(trackers.begin(), trackers.end(), trimmed) == trackers.end()) {
                trackers.push_back(trimmed);
            }
        }
    }

    // Peer id: "-VD0001-" + 12 random alphanumeric characters (20 bytes total).
    static const char kChars[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    unsigned long long seed = static_cast<unsigned long long>(nowMs()) ^ 0x9E3779B97F4A7C15ULL;
    peerId = "-VD0001-";
    for (int i = 0; i < 12; ++i) {
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        peerId.push_back(kChars[(seed >> 33) % 36]);
    }

    applog::info("torrent", "source: " + (info.name.empty() ? std::string("(magnet)") : info.name) +
                                ", hash " + info.infoHash.substr(0, 12) + "...");
    startAnnouncer();
    return true;
}

void TorrentStream::Impl::reapAnnouncers(bool waitAll) {
    for (size_t i = 0; i < announcers.size();) {
        auto& a = announcers[i];
        if (waitAll || a.first->finished.load()) {
            if (a.second.joinable()) a.second.join();
            announcers.erase(announcers.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
}

void TorrentStream::Impl::startAnnouncer() {
    if (announceQ) announceQ->stop.store(true);
    // Runs on the worker thread, so waiting for an old announcer to finish is safe here.
    reapAnnouncers(true);
    auto q = std::make_shared<AnnounceQueue>();
    announceQ = q;
    // Split by kind so UDP (BEP 15) and HTTP(S) trackers never share a lane.
    std::vector<TrackerTarget> udpTargets;
    std::vector<TrackerTarget> httpTargets;
    for (const std::string& tr : trackers) {
        const std::string lower = strutil::toLower(strutil::trim(tr));
        if (strutil::startsWith(lower, "udp://")) {
            const UdpTrackerAddress addr = parseUdpTrackerUrl(tr);
            if (!addr.ok) continue;
            TrackerTarget t;
            t.url = strutil::trim(tr);
            t.udp = addr;
            t.isUdp = true;
            udpTargets.push_back(t);
            continue;
        }
        // left=16384 is a small placeholder; trackers only use it for statistics.
        const std::string first = buildAnnounceUrl(tr, info.infoHash, peerId, localPort, 16384,
                                                   "started", 100);
        if (first.empty()) continue;
        const std::string again = buildAnnounceUrl(tr, info.infoHash, peerId, localPort, 16384,
                                                   "", 100);
        TrackerTarget t;
        t.url = strutil::trim(tr);
        t.firstUrl = first;
        t.againUrl = again;
        httpTargets.push_back(t);
    }
    const int udpCount = static_cast<int>(udpTargets.size());
    const int httpCount = static_cast<int>(httpTargets.size());
    const size_t total = udpTargets.size() + httpTargets.size();
    applog::info("torrent", "starting announcer for " + std::to_string(total) + " trackers (" +
                                std::to_string(udpTargets.size()) + " UDP, " +
                                std::to_string(httpTargets.size()) + " HTTP, separate lanes)");
    if (total == 0) return;
    // UDP and HTTP(S) trackers never share a lane, so dead UDP trackers cannot hold up
    // HTTP announces (and the other way round). Both kinds start at once; the 4-lane
    // budget is split by tracker count, with at least one lane for each kind present.
    constexpr int kAnnounceLanes = 4;
    int udpLanes = 0;
    int httpLanes = 0;
    if (udpCount > 0 && httpCount > 0) {
        const int all = udpCount + httpCount;
        udpLanes = std::max(1, kAnnounceLanes * udpCount / all);
        if (udpLanes > udpCount) udpLanes = udpCount;
        httpLanes = kAnnounceLanes - udpLanes;
        if (httpLanes > httpCount) {
            httpLanes = httpCount;
            udpLanes = std::min(udpCount, kAnnounceLanes - httpLanes);
        }
    } else if (udpCount > 0) {
        udpLanes = std::min(udpCount, kAnnounceLanes);
    } else {
        httpLanes = std::min(httpCount, kAnnounceLanes);
    }
    AnnouncerConfig cfg;
    cfg.infoHashHex = info.infoHash;
    cfg.peerId = peerId;
    cfg.port = localPort > 0 ? localPort : 6881;
    cfg.key = static_cast<unsigned int>(nowMs() * 2654435761u) | 1u;
    const int laneCount = udpLanes + httpLanes;
    q->lanesRunning.store(laneCount);
    auto launchLanes = [&](std::vector<TrackerTarget>& list, int lanes, const char* kind) {
        for (int i = 0; i < lanes; ++i) {
            std::vector<TrackerTarget> lane;
            for (size_t j = static_cast<size_t>(i); j < list.size(); j += static_cast<size_t>(lanes)) {
                lane.push_back(std::move(list[j]));
            }
            announcers.emplace_back(q, std::thread(runAnnouncer, q, std::move(lane), cfg,
                                                   std::string(kind)));
        }
    };
    launchLanes(udpTargets, udpLanes, "UDP");
    launchLanes(httpTargets, httpLanes, "HTTP");
}

void TorrentStream::Impl::drainAnnouncedPeers() {
    reapAnnouncers(false);
    if (!announceQ) return;
    std::vector<std::pair<std::string, int>> got;
    {
        std::lock_guard<std::mutex> lock(announceQ->mu);
        got.swap(announceQ->peers);
    }
    if (!got.empty()) addPeers(got);
}

int TorrentStream::Impl::livePeerCount() const {
    int live = 0;
    for (const Peer& p : peers) {
        if (p.fd >= 0) ++live;
    }
    return live;
}

void TorrentStream::Impl::addPeers(const std::vector<std::pair<std::string, int>>& list) {
    const long long now = nowMs();
    for (const auto& pr : list) {
        if (candidates.size() >= 150) break;
        uint32_t host = 0;
        if (!parseIpv4(pr.first, host) || pr.second <= 0 || pr.second > 65535) continue;
        // Never dial private, loopback, link-local or multicast addresses.
        const unsigned a = (host >> 24) & 0xff;
        const unsigned b = (host >> 16) & 0xff;
        if (a == 0 || a == 10 || a == 127 || a >= 224 || a == 255) continue;
        if (a == 100 && b >= 64 && b <= 127) continue;
        if (a == 169 && b == 254) continue;
        if (a == 172 && b >= 16 && b <= 31) continue;
        if (a == 192 && b == 168) continue;
        const std::string key = peerKey(pr.first, pr.second);
        auto tit = triedAt.find(key);
        if (tit != triedAt.end() && now - tit->second < kConnectRetryMs) continue;
        bool dup = false;
        for (const auto& c : candidates) {
            if (c.first == pr.first && c.second == pr.second) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            for (const Peer& p : peers) {
                if (p.fd >= 0 && p.addr == pr.first && p.port == pr.second) {
                    dup = true;
                    break;
                }
            }
        }
        if (!dup) {
            for (const PendingConnect& pc : connecting) {
                if (pc.fd >= 0 && pc.addr == pr.first && pc.port == pr.second) {
                    dup = true;
                    break;
                }
            }
        }
        if (!dup) candidates.push_back(pr);
    }
}

void TorrentStream::Impl::startConnects() {
    if (nowMs() < dialPauseUntilMs) return;
    while (!stopFlag && !candidates.empty()) {
        int live = 0;
        for (const Peer& p : peers) {
            if (p.fd >= 0) ++live;
        }
        if (live + static_cast<int>(connecting.size()) >= kMaxPeers) break;
        if (static_cast<int>(connecting.size()) >= kMaxPendingConnects) break;

        const auto pr = candidates.back();
        candidates.pop_back();
        ++connectTried;
        const std::string key = peerKey(pr.first, pr.second);
        triedAt[key] = nowMs();

        uint32_t host = 0;
        if (!parseIpv4(pr.first, host)) continue;

        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            // The BSD socket pool or the handle table is full: keep this peer for later and
            // pause dials for a moment instead of spinning through the whole list.
            const int e = errno;
            const long long now = nowMs();
            candidates.push_back(pr);
            triedAt[key] = now - kConnectRetryMs + 3000;
            dialPauseUntilMs = now + 500;
            if (now - lastSocketFailLogMs >= 10000) {
                lastSocketFailLogMs = now;
                applog::warn("torrent", "socket() failed (errno " + std::to_string(e) +
                                            "), socket pool full?; live peers " + std::to_string(live) +
                                            ", dials waiting " + std::to_string(candidates.size()));
            }
            break;
        }
        setNonBlocking(fd);

        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<unsigned short>(pr.second));
        addr.sin_addr.s_addr = htonl(host);

        const int rc = connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr));
        if (rc == 0) {
            openPeer(fd, pr.first, pr.second);
            continue;
        }
        if (errno == EINPROGRESS || errno == EWOULDBLOCK) {
            PendingConnect pc;
            pc.fd = fd;
            pc.addr = pr.first;
            pc.port = pr.second;
            pc.startedMs = nowMs();
            connecting.push_back(pc);
            continue;
        }
        int tmp = fd;
        closeFd(tmp);
    }
}

void TorrentStream::Impl::sweepConnecting() {
    const long long now = nowMs();
    for (PendingConnect& pc : connecting) {
        if (pc.fd >= 0 && now - pc.startedMs > 8000) {
            ++connectTimeout;
            closeFd(pc.fd);
        }
    }
    connecting.erase(std::remove_if(connecting.begin(), connecting.end(),
                                    [](const PendingConnect& pc) { return pc.fd < 0; }),
                     connecting.end());
}

void TorrentStream::Impl::logConnectStats(long long now) {
    if (now - sessionStartMs > 120000) return;
    if (now - lastConnLogMs < 10000) return;
    lastConnLogMs = now;
    if (connectTried == 0) return;
    int live = 0;
    for (const Peer& p : peers) {
        if (p.fd >= 0 && p.handshaked) ++live;
    }
    applog::info("torrent", "peers: tried " + std::to_string(connectTried) + ", connected " +
                                std::to_string(live) + " (" + std::to_string(connectOk) +
                                " tcp ok) | refused " + std::to_string(connectRefused) +
                                ", unreachable " + std::to_string(connectUnreachable) +
                                ", connect timeout " + std::to_string(connectTimeout) +
                                ", other error " + std::to_string(connectOther) +
                                ", closed before handshake " + std::to_string(preHsClosed) +
                                ", bad handshake " + std::to_string(preHsBad) +
                                ", handshake timeout " + std::to_string(preHsTimeout) +
                                " | mse ok " + std::to_string(mseOk) + " (rc4 " +
                                std::to_string(mseRc4Count) + ", plaintext " +
                                std::to_string(msePlainCount) + "), mse failed " +
                                std::to_string(mseFailed) +
                                ", pex peers " + std::to_string(pexPeers) +
                                ", candidates " + std::to_string(candidates.size()) +
                                ", connecting " + std::to_string(connecting.size()));
}

unsigned long long TorrentStream::Impl::nextRandom64() {
    if (rngState == 0) {
        rngState = static_cast<unsigned long long>(nowMs()) ^ 0x9E3779B97F4A7C15ULL;
        rngState ^= static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(this));
        rngState ^= static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&rngState));
        if (rngState == 0) rngState = 0x2545F4914F6CDD1DULL;
    }
    rngState ^= rngState >> 12;
    rngState ^= rngState << 25;
    rngState ^= rngState >> 27;
    return rngState * 2685821657736338717ULL;
}

std::string TorrentStream::Impl::randomBytes(int n) {
    std::string out(static_cast<size_t>(n), '\0');
    for (int i = 0; i < n; ++i) {
        out[static_cast<size_t>(i)] = static_cast<char>((nextRandom64() >> 24) & 0xFF);
    }
    return out;
}

void TorrentStream::Impl::openPeer(int fd, const std::string& addr, int port) {
    ++connectOk;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    Peer p;
    p.fd = fd;
    p.addr = addr;
    p.port = port;
    p.connectStartMs = nowMs();
    p.lastRecvMs = p.connectStartMs;
    p.lastBlockMs = p.connectStartMs;
    // Try MSE/PE (protocol encryption) first so peers that refuse plaintext
    // handshakes can connect. Peers where MSE fails are retried in plaintext.
    if (plainOnly.find(peerKey(addr, port)) == plainOnly.end()) {
        std::string skey;
        if (hexToBytes(info.infoHash, skey) && skey.size() == 20) {
            std::string priv = randomBytes(20);
            priv[0] = static_cast<char>(static_cast<unsigned char>(priv[0]) | 0x80);
            const unsigned long long range = static_cast<unsigned long long>(mse::kMaxPad + 1);
            const int padALen = static_cast<int>(nextRandom64() % range);
            const int padCLen = static_cast<int>(nextRandom64() % range);
            if (p.mse.start(skey, buildHandshake(info, peerId), priv, randomBytes(padALen),
                            randomBytes(padCLen))) {
                p.useMse = true;
            }
        }
    }
    if (p.useMse) {
        p.outBuf = p.mse.takeWire();  // packet 1: DH public key + random pad
    } else {
        p.outBuf = buildHandshake(info, peerId);
    }
    peers.push_back(std::move(p));
}

void TorrentStream::Impl::handleMseFailed(Peer& p, const std::string& why) {
    ++mseFailed;
    plainOnly.insert(peerKey(p.addr, p.port));
    applog::info("torrent", "peer " + p.addr + ":" + std::to_string(p.port) +
                                " mse failed (" + why + ", " + p.mse.stateName() +
                                "), retrying plaintext");
    // A peer without MSE closes, times out or answers with a plain BitTorrent
    // handshake: dial it again without MSE.
    bool dup = false;
    for (const auto& c : candidates) {
        if (c.first == p.addr && c.second == p.port) {
            dup = true;
            break;
        }
    }
    if (!dup && candidates.size() < 150) candidates.emplace_back(p.addr, p.port);
    dropPeer(p, "");
}

void TorrentStream::Impl::queuePeer(Peer& p, const std::string& data) {
    if (data.empty()) return;
    if (p.useMse && p.mseDone && p.mse.rc4()) {
        std::string enc = data;
        p.mse.encryptOutgoing(enc);
        p.outBuf += enc;
    } else {
        p.outBuf += data;
    }
}

void TorrentStream::Impl::releaseCurrentPiece(Peer& p) {
    if (p.curPiece >= 0) {
        auto it = active.find(p.curPiece);
        if (it != active.end()) {
            ActivePiece& ap = it->second;
            for (int b : p.pendingBlocks) {
                if (b >= 0 && b < ap.blocksTotal &&
                    ap.blockState[static_cast<size_t>(b)] == 1) {
                    ap.blockState[static_cast<size_t>(b)] = 0;
                    ++ap.freeBlocks;
                }
            }
            if (ap.holders > 0) --ap.holders;
            if (ap.holders <= 0) active.erase(it);
        }
        p.curPiece = -1;
    }
    p.pendingBlocks.clear();
}

void TorrentStream::Impl::dropPeer(Peer& p, const std::string& why) {
    if (p.fd < 0) return;
    if (!p.handshaked) {
        if (why == "bad handshake") ++preHsBad;
        else if (why == "handshake timeout") ++preHsTimeout;
        else if (!why.empty()) ++preHsClosed;
    }
    if (!why.empty() && p.handshaked) {
        applog::warn("torrent", "peer " + p.addr + ":" + std::to_string(p.port) + " dropped: " + why);
    }
    closeFd(p.fd);
    if (p.pendingMeta >= 0) {
        if (!metaDone && p.pendingMeta < static_cast<int>(metaAsks.size()) &&
            !metaHave[static_cast<size_t>(p.pendingMeta)]) {
            // Give the piece back so another peer can take it at once.
            MetaPieceAsk& a = metaAsks[static_cast<size_t>(p.pendingMeta)];
            if (a.asked > 0) --a.asked;
            a.lastAskMs = 0;
        }
        p.pendingMeta = -1;
    }
    releaseCurrentPiece(p);
}

void TorrentStream::Impl::sweepPeers() {
    peers.erase(std::remove_if(peers.begin(), peers.end(), [](const Peer& p) { return p.fd < 0; }),
                peers.end());
}

void TorrentStream::Impl::closeClient(HttpClientState& c) {
    closeFd(c.fd);
}

void TorrentStream::Impl::sweepClients() {
    clients.erase(std::remove_if(clients.begin(), clients.end(),
                                 [](const HttpClientState& c) { return c.fd < 0; }),
                  clients.end());
}

void TorrentStream::Impl::initMeta(int size) {
    if (metaInitFailed) return;
    if (size <= 0 || static_cast<size_t>(size) > kMaxMetadataBytes) {
        metaInitFailed = true;
        fail("Torrent metadata too large (" + std::to_string(size) + " bytes)");
        return;
    }
    if (metaSize > 0) return;
    metaSize = size;
    metaPieceCount = (size + kMetaPieceBytes - 1) / kMetaPieceBytes;
    metaBuf.assign(static_cast<size_t>(size), 0);
    metaHave.assign(static_cast<size_t>(metaPieceCount), 0);
    metaAsks.assign(static_cast<size_t>(metaPieceCount), MetaPieceAsk());
    applog::info("torrent", "metadata size " + std::to_string(size) + " bytes (" +
                                std::to_string(metaPieceCount) + " pieces)");
}

void TorrentStream::Impl::scheduleMetadataRequests(long long now) {
    if (metaPieceCount <= 0) return;
    // Peers that advertise metadata_size in their extended handshake are known to have the
    // metadata: they are asked first. Other peers are only tried after them.
    for (int pass = 0; pass < 2; ++pass) {
        for (Peer& p : peers) {
            if (p.fd < 0 || !p.handshaked || p.pendingMeta >= 0 || p.theirUtMetadataId <= 0) continue;
            if (p.outBuf.size() > 256 * 1024) continue;
            const bool advertised = p.theirMetaSize > 0;
            if (advertised && metaSize > 0 && p.theirMetaSize != metaSize) continue;  // other metadata
            if ((pass == 0) != advertised) continue;
            // First a piece that no peer was asked for yet (several peers fetch several
            // pieces at once), then a piece whose request is about 3 s old (ask a backup
            // peer for it), up to kMetaMaxPeersPerPiece peers per piece.
            int pick = -1;
            for (int i = 0; i < metaPieceCount; ++i) {
                if (metaHave[static_cast<size_t>(i)]) continue;
                if (metaAsks[static_cast<size_t>(i)].asked != 0) continue;
                if (p.metaRejected.count(i)) continue;
                pick = i;
                break;
            }
            if (pick < 0) {
                for (int i = 0; i < metaPieceCount; ++i) {
                    if (metaHave[static_cast<size_t>(i)]) continue;
                    const MetaPieceAsk& a = metaAsks[static_cast<size_t>(i)];
                    if (a.asked <= 0 || a.asked >= kMetaMaxPeersPerPiece) continue;
                    if (now - a.lastAskMs < kMetaRetryMs) continue;
                    if (p.metaRejected.count(i)) continue;
                    pick = i;
                    break;
                }
            }
            if (pick < 0) continue;
            queuePeer(p, buildExtendedMsg(p.theirUtMetadataId, buildMetadataRequest(kOurUtMetadataId, pick)));
            MetaPieceAsk& a = metaAsks[static_cast<size_t>(pick)];
            if (a.asked == 0) a.firstAskMs = now;
            ++a.asked;
            a.lastAskMs = now;
            p.pendingMeta = pick;
        }
    }
}

void TorrentStream::Impl::expireMetaRequests(long long now) {
    for (int i = 0; i < metaPieceCount; ++i) {
        if (metaHave[static_cast<size_t>(i)]) continue;
        MetaPieceAsk& a = metaAsks[static_cast<size_t>(i)];
        if (a.asked <= 0 || now - a.firstAskMs <= kMetaRequestTimeoutMs) continue;
        // No answer from any peer that was asked: free them and start this piece over.
        for (Peer& p : peers) {
            if (p.pendingMeta == i) p.pendingMeta = -1;
        }
        a = MetaPieceAsk();
    }
}

bool TorrentStream::Impl::checkMetadataReady() {
    if (metaPieceCount <= 0 || metaSize <= 0) return false;
    for (int i = 0; i < metaPieceCount; ++i) {
        if (!metaHave[static_cast<size_t>(i)]) return false;
    }
    const std::string raw(reinterpret_cast<const char*>(metaBuf.data()), metaBuf.size());
    if (!applyMetadata(info, raw)) {
        fail("Bad torrent metadata: " + (info.error.empty() ? std::string("parse error") : info.error));
        return false;
    }
    applog::info("torrent", "metadata ok: " + info.name + ", " + std::to_string(info.totalLength) +
                                " bytes, " + std::to_string(info.files.size()) + " files" +
                                (info.hashVerified ? "" : " (HASH MISMATCH)"));
    metaBuf.clear();
    metaBuf.shrink_to_fit();
    metaHave.clear();
    metaAsks.clear();
    {
        std::lock_guard<std::mutex> lock(mu);
        shared.name = info.name;
        shared.fileCount = static_cast<int>(info.files.size());
    }
    return true;
}

// File to stream first: the file the addon chose (Stremio fileIdx) when it is in range
// and fits the Switch 4 GB stream limit, else the best video file, else the first file.
int TorrentStream::Impl::pickInitialFile() const {
    auto fits = [](long long len) { return len > 0 && len <= kMaxPlayableStreamBytes; };
    if (preferredFile >= 0 && preferredFile < static_cast<int>(info.files.size()) &&
        fits(info.files[static_cast<size_t>(preferredFile)].length)) {
        return preferredFile;
    }
    if (info.videoFileIndex >= 0 && info.videoFileIndex < static_cast<int>(info.files.size()) &&
        fits(info.files[static_cast<size_t>(info.videoFileIndex)].length)) {
        return info.videoFileIndex;
    }
    return info.videoFileIndex >= 0 ? info.videoFileIndex : 0;
}

bool TorrentStream::Impl::setupSelectedFile(int idx) {
    if (idx < 0 || idx >= static_cast<int>(info.files.size()) || info.files[static_cast<size_t>(idx)].length <= 0) {
        return false;
    }
    const long long fp = filePieceStart(info, idx);
    const long long lp = filePieceEnd(info, idx);
    if (fp < 0 || lp <= fp) return false;

    fileIndex = idx;
    fileSize = info.files[static_cast<size_t>(idx)].length;
    fileOffset = info.files[static_cast<size_t>(idx)].offset;
    firstPiece = static_cast<int>(fp);
    lastPiece = static_cast<int>(lp);
    totalPiecesInFile = lastPiece - firstPiece;
    pieceHave.assign(static_cast<size_t>(info.pieceCount()), 0);
    active.clear();
    cache.clear();
    cacheBytes = 0;
    // Keep the current piece, the read-ahead pieces and some slack for 16 MiB pieces.
    cacheCapBytes = std::max<long long>(kCacheCapBytes, info.pieceLength * 3);
    headPrefetched = false;
    tailPrefetched = false;
    havePieces = 0;
    fallbackCursor = 0;
    wantList.clear();
    urgentPieces = 0;
    lastReclaimMs = 0;

    for (Peer& p : peers) releaseCurrentPiece(p);
    active.clear();
    for (HttpClientState& c : clients) closeClient(c);

    std::vector<FileEntry> list;
    list.reserve(info.files.size());
    for (int i = 0; i < static_cast<int>(info.files.size()); ++i) {
        FileEntry fe;
        fe.index = i;
        fe.path = info.files[static_cast<size_t>(i)].path;
        fe.size = info.files[static_cast<size_t>(i)].length;
        fe.isVideo = guessVideoContentType(fe.path) != "application/octet-stream";
        list.push_back(fe);
    }

    const long long now = nowMs();
    lastProgressMs = now;
    speedWindowStartMs = now;
    bytesWindow = 0;
    {
        std::lock_guard<std::mutex> lock(mu);
        sharedFiles = list;
        shared.fileIndex = fileIndex;
        shared.fileCount = static_cast<int>(info.files.size());
        shared.totalBytes = fileSize;
        shared.progressPct = 0;
        shared.downloadedBytes = 0;
        sharedUrl = "http://127.0.0.1:" + std::to_string(localPort) + "/stream";
    }
    applog::info("torrent", "streaming file " + std::to_string(idx) + ": " +
                                info.files[static_cast<size_t>(idx)].path + " (" +
                                std::to_string(fileSize) + " bytes, pieces " +
                                std::to_string(firstPiece) + "-" + std::to_string(lastPiece - 1) + ")");
    return true;
}

std::vector<int> TorrentStream::Impl::computeWantedPieces() {
    if (fileIndex < 0 || info.pieceLength <= 0) {
        urgentPieces = 0;
        return {};
    }
    std::vector<long long> cursors;
    for (const HttpClientState& c : clients) {
        if (c.fd >= 0 && c.streaming && c.next <= c.end) cursors.push_back(c.next);
    }
    if (cursors.empty()) cursors.push_back(fallbackCursor);
    // Urgent pieces: the pieces readers wait on plus the one-time header/tail prefetch.
    urgentPieces = planStreamPieces(info, fileIndex, cursors, 0, kTailPrefetchBytes,
                                    !headPrefetched, !tailPrefetched).size();
    // The full plan adds read-ahead pieces behind the urgent ones.
    return planStreamPieces(info, fileIndex, cursors, kReadAheadBytes, kTailPrefetchBytes,
                            !headPrefetched, !tailPrefetched);
}

bool TorrentStream::Impl::pieceCanTakePeer(int piece, int cap) const {
    if (piece < firstPiece || piece >= lastPiece) return false;
    if (piece < static_cast<int>(pieceHave.size()) && pieceHave[static_cast<size_t>(piece)]) {
        return false;
    }
    auto it = active.find(piece);
    if (it == active.end()) return true;
    if (it->second.holders >= cap) return false;
    return it->second.freeBlocks > 0;
}

bool TorrentStream::Impl::peerHasPiece(const Peer& p, int piece) const {
    // Before a bitfield or have message arrives the peer is tried anyway: a peer that does
    // not have the piece stays quiet and its blocks are reclaimed for the other peers.
    if (!p.bitfieldValid) return true;
    return bitfieldHasPiece(p.bitfield, piece);
}

int TorrentStream::Impl::findPieceInRange(size_t from, size_t to, int cap, const Peer* peer) const {
    if (to > wantList.size()) to = wantList.size();
    for (size_t i = from; i < to; ++i) {
        const int p = wantList[i];
        if (!pieceCanTakePeer(p, cap)) continue;
        if (peer && !peerHasPiece(*peer, p)) continue;
        return p;
    }
    return -1;
}

void TorrentStream::Impl::requestMoreBlocks(Peer& p) {
    if (p.curPiece < 0) return;
    auto it = active.find(p.curPiece);
    if (it == active.end()) return;
    ActivePiece& ap = it->second;
    const int plen = pieceLengthAt(info, p.curPiece);
    const long long now = nowMs();
    while (static_cast<int>(p.pendingBlocks.size()) < p.pipelineLimit &&
           ap.freeBlocks > 0) {
        int block = -1;
        for (int i = 0; i < ap.blocksTotal; ++i) {
            const int b = (ap.scan + i) % ap.blocksTotal;
            if (ap.blockState[static_cast<size_t>(b)] == 0) {
                block = b;
                ap.scan = (b + 1) % ap.blocksTotal;
                break;
            }
        }
        if (block < 0) break;
        const int begin = block * kTorrentBlockSize;
        int len = plen - begin;
        if (len <= 0) break;
        if (len > kTorrentBlockSize) len = kTorrentBlockSize;
        ap.blockState[static_cast<size_t>(block)] = 1;
        ap.blockReqMs[static_cast<size_t>(block)] = now;
        --ap.freeBlocks;
        p.pendingBlocks.insert(block);
        queuePeer(p, buildRequestMsg(p.curPiece, begin, len));
    }
}

void TorrentStream::Impl::reclaimStaleBlocks(long long now) {
    int reclaimed = 0;
    std::set<Peer*> penalized;
    for (auto& kv : active) {
        ActivePiece& ap = kv.second;
        for (int b = 0; b < ap.blocksTotal; ++b) {
            if (ap.blockState[static_cast<size_t>(b)] != 1) continue;
            if (now - ap.blockReqMs[static_cast<size_t>(b)] <= kBlockReclaimMs) continue;
            Peer* owner = nullptr;
            for (Peer& q : peers) {
                if (q.fd < 0 || q.curPiece != kv.first) continue;
                if (q.pendingBlocks.count(b)) {
                    owner = &q;
                    break;
                }
            }
            if (owner) {
                // Only take blocks from peers that are slow or have stalled. A fast
                // peer with a deep pipeline needs time for its last queued blocks.
                const bool slow = owner->pipelineLimit <= 8 || now - owner->lastBlockMs > kBlockReclaimMs;
                if (!slow) continue;
                owner->pendingBlocks.erase(b);
                if (penalized.insert(owner).second) {
                    owner->pipelineLimit = std::max(4, owner->pipelineLimit / 2);
                }
            }
            ap.blockState[static_cast<size_t>(b)] = 0;
            ++ap.freeBlocks;
            ++reclaimed;
        }
    }
    if (reclaimed > 0) {
        applog::info("torrent", "reclaimed " + std::to_string(reclaimed) + " slow blocks");
    }
}

void TorrentStream::Impl::schedulePeers(long long now) {
    if (fileIndex < 0 || info.pieceLength <= 0) return;
    int unchoked = 0;
    for (const Peer& p : peers) {
        if (p.fd >= 0 && p.handshaked && !p.choking) ++unchoked;
    }
    size_t urgent = urgentPieces;
    if (urgent > wantList.size()) urgent = wantList.size();
    // One urgent piece (the piece the reader waits on) gets the whole swarm. Several
    // urgent pieces (start: header plus tail index) split the swarm evenly. Read-ahead
    // pieces share the peers that are left over.
    const int urgentCap = urgent <= 1
                              ? std::max(2, unchoked)
                              : std::max(2, (unchoked + static_cast<int>(urgent) - 1) /
                                                static_cast<int>(urgent));
    const int aheadCap = std::max(2, unchoked / 2);
    for (Peer& p : peers) {
        if (p.fd < 0 || !p.handshaked || p.choking) continue;
        if (p.outBuf.size() > 512 * 1024) continue;
        if (p.curPiece >= 0) {
            if (static_cast<int>(p.pendingBlocks.size()) < p.pipelineLimit) {
                requestMoreBlocks(p);
            }
            continue;
        }
        int piece = findPieceInRange(0, urgent, urgentCap, &p);
        if (piece < 0) piece = findPieceInRange(urgent, wantList.size(), aheadCap, &p);
        if (piece < 0) break;  // every piece is cached or has enough peers
        const int plen = pieceLengthAt(info, piece);
        if (plen <= 0) {
            pieceHave[static_cast<size_t>(piece)] = 1;
            continue;
        }
        auto it = active.find(piece);
        if (it == active.end()) {
            ActivePiece ap;
            ap.blocksTotal = (plen + kTorrentBlockSize - 1) / kTorrentBlockSize;
            ap.buf.assign(static_cast<size_t>(plen), 0);
            ap.blockState.assign(static_cast<size_t>(ap.blocksTotal), 0);
            ap.blockReqMs.assign(static_cast<size_t>(ap.blocksTotal), 0);
            ap.freeBlocks = ap.blocksTotal;
            it = active.emplace(piece, std::move(ap)).first;
        }
        it->second.holders++;
        p.curPiece = piece;
        p.pendingBlocks.clear();
        p.lastBlockMs = now;
        requestMoreBlocks(p);
    }
}

bool TorrentStream::Impl::pieceNeededNow(int piece) const {
    if (info.pieceLength <= 0 || fileIndex < 0) return false;
    // Keep the pieces the scheduler is working on so they are not re-downloaded.
    for (int p : wantList) {
        if (p == piece) return true;
    }
    auto protect = [&](long long cursor) {
        if (cursor < 0 || cursor >= fileSize) return false;
        const int p0 = static_cast<int>((fileOffset + cursor) / info.pieceLength);
        return piece >= p0 && piece <= p0 + 2;
    };
    bool anyClient = false;
    for (const HttpClientState& c : clients) {
        if (c.fd >= 0 && c.streaming && c.next <= c.end) {
            anyClient = true;
            if (protect(c.next)) return true;
        }
    }
    if (!anyClient && protect(fallbackCursor)) return true;
    return false;
}

bool TorrentStream::Impl::commitPiece(int idx, std::vector<unsigned char>&& data) {
    if (idx < 0 || idx >= static_cast<int>(pieceHave.size())) return false;
    auto old = cache.find(idx);
    if (old != cache.end()) {
        cacheBytes -= static_cast<long long>(old->second.data.size());
        if (pieceHave[static_cast<size_t>(idx)] && idx >= firstPiece && idx < lastPiece) --havePieces;
        cache.erase(old);
    }
    const long long now = nowMs();
    const long long pieceBytes = static_cast<long long>(data.size());
    CachedPiece cp;
    cp.data = std::move(data);
    cp.lastUse = now;
    cache.emplace(idx, std::move(cp));
    cacheBytes += pieceBytes;
    pieceHave[static_cast<size_t>(idx)] = 1;
    if (idx >= firstPiece && idx < lastPiece) ++havePieces;
    if (idx == firstPiece) headPrefetched = true;
    if (idx == lastPiece - 1) tailPrefetched = true;
    bytesWindow += pieceBytes;
    lastProgressMs = now;

    // Evict least recently used pieces that no active reader needs right now.
    while (cacheBytes > cacheCapBytes) {
        int victim = -1;
        long long oldest = 0;
        for (const auto& kv : cache) {
            if (kv.first == idx) continue;
            if (pieceNeededNow(kv.first)) continue;
            if (victim < 0 || kv.second.lastUse < oldest) {
                victim = kv.first;
                oldest = kv.second.lastUse;
            }
        }
        if (victim < 0) break;
        auto vit = cache.find(victim);
        cacheBytes -= static_cast<long long>(vit->second.data.size());
        if (pieceHave[static_cast<size_t>(victim)] && victim >= firstPiece && victim < lastPiece) {
            --havePieces;
        }
        pieceHave[static_cast<size_t>(victim)] = 0;
        cache.erase(vit);
    }
    return true;
}

void TorrentStream::Impl::handlePeerReadable(Peer& p, long long now) {
    char buf[16384];
    for (;;) {
        const ssize_t n = recv(p.fd, buf, sizeof(buf), 0);
        if (n > 0) {
            p.lastRecvMs = now;
            if (p.useMse) {
                const mse::Initiator::Status st = p.mse.feed(std::string(buf, static_cast<size_t>(n)));
                const std::string wire = p.mse.takeWire();
                if (!wire.empty()) p.outBuf += wire;  // packet 3
                if (st == mse::Initiator::Status::Failed) {
                    handleMseFailed(p, p.mse.failReason());
                    return;
                }
                const std::string payload = p.mse.takePayload();
                if (!payload.empty()) p.inBuf += payload;
                if (!p.mseDone && st == mse::Initiator::Status::Done) {
                    p.mseDone = true;
                    ++mseOk;
                    if (p.mse.rc4()) ++mseRc4Count; else ++msePlainCount;
                }
            } else {
                p.inBuf.append(buf, static_cast<size_t>(n));
            }
            // Parse after ~512 KiB instead of draining the socket into memory: a fast
            // peer with a deep pipeline can send several MiB in one burst.
            if (p.inBuf.size() >= 512 * 1024) break;
            continue;
        }
        if (n == 0) {
            if (p.useMse && !p.mseDone) {
                handleMseFailed(p, "closed");
            } else {
                dropPeer(p, "closed");
            }
            return;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        if (errno == EINTR) continue;
        if (p.useMse && !p.mseDone) {
            handleMseFailed(p, "recv error");
        } else {
            dropPeer(p, "recv error");
        }
        return;
    }

    if (!p.handshaked) {
        if (p.useMse && !p.mseDone) return;  // wait for the MSE handshake first
        if (p.inBuf.size() < 68) return;
        const std::string hs = p.inBuf.substr(0, 68);
        if (!parseHandshake(hs, info.infoHash)) {
            dropPeer(p, "bad handshake");
            return;
        }
        p.supportsExt = handshakeSupportsExtended(hs);
        p.inBuf.erase(0, 68);
        p.handshaked = true;
        p.lastBlockMs = now;
        p.rateMs = now;
        p.blocksRecv = 0;
        if (p.supportsExt) {
            queuePeer(p, buildExtendedMsg(0, buildExtHandshake(kOurUtMetadataId, metaSize > 0 ? metaSize : -1)));
        }
        queuePeer(p, buildInterestedMsg());
        int live = 0;
        for (const Peer& q : peers) {
            if (q.fd >= 0 && q.handshaked) ++live;
        }
        applog::info("torrent", "peer ready " + p.addr + ":" + std::to_string(p.port) + " (" +
                                    std::to_string(live) + " connected" +
                                    (p.supportsExt ? ", ext" : "") +
                                    (p.useMse ? (p.mse.rc4() ? ", mse rc4" : ", mse plaintext") : "") +
                                    ")");
    }

    while (p.fd >= 0) {
        PeerMessage m;
        const size_t consumed = tryParsePeerMessage(p.inBuf, m);
        if (consumed == 0) break;
        if (m.id == -2) {
            dropPeer(p, "bad message length");
            return;
        }
        p.inBuf.erase(0, consumed);
        processPeerMessage(p, m, now);
        if (p.fd < 0) return;
    }
}

void TorrentStream::Impl::processPeerMessage(Peer& p, const PeerMessage& m, long long now) {
    switch (m.id) {
        case 0:  // choke
            p.choking = true;
            releaseCurrentPiece(p);
            break;
        case 1:  // unchoke
            p.choking = false;
            p.lastBlockMs = now;
            break;
        case 4: {  // have
            if (metaDone && m.payload.size() >= 4 && info.pieceCount() > 0) {
                const long long index = readU32(m.payload, 0);
                if (index >= 0 && index < info.pieceCount()) {
                    const size_t bit = static_cast<size_t>(index);
                    const size_t need = (static_cast<size_t>(info.pieceCount()) + 7) / 8;
                    if (p.bitfield.size() < need) p.bitfield.resize(need, '\0');
                    p.bitfieldValid = true;
                    p.bitfield[bit / 8] = static_cast<char>(
                        static_cast<unsigned char>(p.bitfield[bit / 8]) | (0x80u >> (bit % 8)));
                    if (!p.isSeed && bitfieldHasAll(p.bitfield, info.pieceCount())) p.isSeed = true;
                }
            }
            break;
        }
        case 5: {  // bitfield: kept per peer so requests only go to peers that have the piece
            p.bitfield = m.payload;
            p.bitfieldValid = true;
            if (metaDone && info.pieceCount() > 0) p.isSeed = bitfieldHasAll(p.bitfield, info.pieceCount());
            break;
        }
        case 6:  // request from the peer: we never upload
            break;
        case 7: {  // piece data
            if (m.payload.size() < 8) break;
            const long long index = readU32(m.payload, 0);
            const long long begin = readU32(m.payload, 4);
            if (p.curPiece < 0 || index != p.curPiece) break;
            auto it = active.find(p.curPiece);
            if (it == active.end()) break;
            ActivePiece& ap = it->second;
            if (begin < 0 || begin % kTorrentBlockSize != 0 ||
                begin >= static_cast<long long>(ap.buf.size())) {
                break;
            }
            const int blockIdx = static_cast<int>(begin / kTorrentBlockSize);
            if (!p.pendingBlocks.count(blockIdx)) break;
            const size_t off = static_cast<size_t>(begin);
            size_t len = m.payload.size() - 8;
            if (off + len > ap.buf.size()) len = ap.buf.size() - off;
            if (len > 0) memcpy(ap.buf.data() + off, m.payload.data() + 8, len);
            p.pendingBlocks.erase(blockIdx);
            p.lastBlockMs = now;
            ++p.blocksRecv;
            if (ap.blockState[static_cast<size_t>(blockIdx)] != 2) {
                ap.blockState[static_cast<size_t>(blockIdx)] = 2;
                ++ap.haveBlocks;
            }

            if (ap.haveBlocks >= ap.blocksTotal) {
                const int piece = p.curPiece;
                std::string data(reinterpret_cast<const char*>(ap.buf.data()), ap.buf.size());
                std::vector<unsigned char> pieceData = std::move(ap.buf);
                // Free every peer that worked on this piece.
                for (Peer& q : peers) {
                    if (q.curPiece == piece) {
                        q.curPiece = -1;
                        q.pendingBlocks.clear();
                    }
                }
                active.erase(it);
                if (verifyPiece(info, piece, data)) {
                    p.badPieces = 0;
                    commitPiece(piece, std::move(pieceData));
                    if (havePieces <= 4 || piece == lastPiece - 1) {
                        applog::info("torrent", "piece " + std::to_string(piece) + " ready (" +
                                                    std::to_string(havePieces) + "/" +
                                                    std::to_string(totalPiecesInFile) + " pieces, " +
                                                    std::to_string(static_cast<int>(speedKBps)) +
                                                    " KB/s)");
                    }
                } else {
                    ++p.badPieces;
                    applog::warn("torrent", "piece " + std::to_string(piece) +
                                                " failed SHA-1 from " + p.addr + ":" + std::to_string(p.port));
                    if (p.badPieces >= 2) dropPeer(p, "bad pieces");
                }
            } else {
                requestMoreBlocks(p);
            }
            break;
        }
        case 20: {  // extended protocol (BEP 10)
            if (m.payload.empty()) break;
            const int extId = static_cast<unsigned char>(m.payload[0]);
            const std::string sub = m.payload.substr(1);
            if (extId == 0) {
                int theirId = 0;
                int theirSize = 0;
                bool has = false;
                if (parseExtHandshakeBytes(sub, theirId, theirSize, has)) {
                    p.supportsExt = true;
                    p.theirUtMetadataId = has ? theirId : 0;
                    p.theirMetaSize = has ? theirSize : 0;
                    if (theirSize > 0 && !metaDone && metaSize == 0) initMeta(theirSize);
                }
            } else if (extId == kOurUtMetadataId && !metaDone) {
                const MetadataPiece mp = parseMetadataMessage(sub);
                if (!mp.ok) break;
                if (mp.msgType == 1) {
                    if (metaSize == 0 && mp.totalSize > 0) initMeta(mp.totalSize);
                    if (metaSize > 0 && mp.piece >= 0 && mp.piece < metaPieceCount) {
                        const size_t off = static_cast<size_t>(mp.piece) * kMetaPieceBytes;
                        if (off < static_cast<size_t>(metaSize)) {
                            size_t len = mp.data.size();
                            if (off + len > static_cast<size_t>(metaSize)) {
                                len = static_cast<size_t>(metaSize) - off;
                            }
                            if (len > 0) memcpy(metaBuf.data() + off, mp.data.data(), len);
                            const int piece = mp.piece;
                            if (!metaHave[static_cast<size_t>(piece)]) {
                                metaHave[static_cast<size_t>(piece)] = 1;
                                lastProgressMs = now;
                                applog::info("torrent", "metadata piece " + std::to_string(piece + 1) + "/" +
                                                            std::to_string(metaPieceCount) + " from " + p.addr +
                                                            ":" + std::to_string(p.port));
                            }
                            // This peer, and any backup peer that was asked for the same
                            // piece, can take new pieces now.
                            metaAsks[static_cast<size_t>(piece)] = MetaPieceAsk();
                            for (Peer& q : peers) {
                                if (q.pendingMeta == piece) q.pendingMeta = -1;
                            }
                        }
                    }
                } else if (mp.msgType == 2) {
                    const int rejected =
                        (mp.piece >= 0 && mp.piece < metaPieceCount) ? mp.piece : p.pendingMeta;
                    if (rejected >= 0 && rejected < metaPieceCount) {
                        p.metaRejected.insert(rejected);
                        if (!metaHave[static_cast<size_t>(rejected)]) {
                            // Another peer may take this piece at once.
                            MetaPieceAsk& a = metaAsks[static_cast<size_t>(rejected)];
                            if (a.asked > 0) --a.asked;
                            a.lastAskMs = 0;
                        }
                        if (p.pendingMeta == rejected) p.pendingMeta = -1;
                    }
                }
            } else if (extId == kOurPexId) {
                // Peer exchange (BEP 11): connected peers send us more peers.
                const auto got = parsePexAdded(sub);
                if (!got.empty()) {
                    pexPeers += static_cast<int>(got.size());
                    addPeers(got);
                }
            }
            break;
        }
        default:
            break;
    }
}

void TorrentStream::Impl::sendPeerWrites(Peer& p) {
    while (p.fd >= 0 && !p.outBuf.empty()) {
        const ssize_t n = send(p.fd, p.outBuf.data(), p.outBuf.size(), 0);
        if (n > 0) {
            p.outBuf.erase(0, static_cast<size_t>(n));
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n < 0 && errno == EINTR) continue;
        dropPeer(p, "send error");
        return;
    }
}

void TorrentStream::Impl::acceptClients(long long now) {
    for (int i = 0; i < 4; ++i) {
        struct sockaddr_in addr;
        socklen_t alen = sizeof(addr);
        const int fd = accept(listenFd, reinterpret_cast<struct sockaddr*>(&addr), &alen);
        if (fd < 0) break;
        int live = 0;
        for (const HttpClientState& c : clients) {
            if (c.fd >= 0) ++live;
        }
        if (live >= kMaxHttpClients) {
            int tmp = fd;
            closeFd(tmp);
            continue;
        }
        setNonBlocking(fd);
        int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        HttpClientState c;
        c.fd = fd;
        c.openedMs = now;
        clients.push_back(std::move(c));
    }
}

void TorrentStream::Impl::handleClientReadable(HttpClientState& c, long long now) {
    char buf[4096];
    for (;;) {
        const ssize_t n = recv(c.fd, buf, sizeof(buf), 0);
        if (n > 0) {
            c.req.append(buf, static_cast<size_t>(n));
            if (c.req.find("\r\n\r\n") != std::string::npos || c.req.size() > 16384) {
                parseClientRequest(c, now);
                return;
            }
            continue;
        }
        if (n == 0) {
            closeClient(c);
            return;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) return;
        if (errno == EINTR) continue;
        closeClient(c);
        return;
    }
}

void TorrentStream::Impl::parseClientRequest(HttpClientState& c, long long now) {
    const size_t lineEnd = c.req.find("\r\n");
    const std::string line = c.req.substr(0, lineEnd == std::string::npos ? c.req.size() : lineEnd);
    c.parsed = true;
    c.outSent = 0;

    const size_t sp1 = line.find(' ');
    if (sp1 == std::string::npos) {
        c.out = buildHttpErrorResponse(400, "Bad Request", "");
        c.closeAfterHeaders = true;
        return;
    }
    const std::string method = line.substr(0, sp1);
    const size_t sp2 = line.find(' ', sp1 + 1);
    const std::string path = line.substr(sp1 + 1, sp2 == std::string::npos ? std::string::npos : sp2 - sp1 - 1);
    c.headOnly = (method == "HEAD");
    if (method != "GET" && method != "HEAD") {
        c.out = buildHttpErrorResponse(405, "Method Not Allowed", "");
        c.closeAfterHeaders = true;
        return;
    }
    const std::string pathOnly = path.substr(0, path.find('?'));
    if (pathOnly != "/stream" && pathOnly != "/") {
        c.out = buildHttpErrorResponse(404, "Not Found", "");
        c.closeAfterHeaders = true;
        return;
    }

    std::string rangeHeader;
    size_t pos = (lineEnd == std::string::npos) ? c.req.size() : lineEnd + 2;
    while (pos < c.req.size()) {
        const size_t e = c.req.find("\r\n", pos);
        if (e == std::string::npos || e == pos) break;
        const std::string hline = c.req.substr(pos, e - pos);
        const size_t colon = hline.find(':');
        if (colon != std::string::npos) {
            const std::string name = strutil::toLower(strutil::trim(hline.substr(0, colon)));
            if (name == "range") rangeHeader = strutil::trim(hline.substr(colon + 1));
        }
        pos = e + 2;
    }
    c.req.clear();

    if (fileIndex < 0 || fileSize <= 0 || fileIndex >= static_cast<int>(info.files.size())) {
        c.out = buildHttpErrorResponse(503, "Service Unavailable", "Metadata not ready");
        c.closeAfterHeaders = true;
        return;
    }
    const std::string ct = guessVideoContentType(info.files[static_cast<size_t>(fileIndex)].path);
    if (c.headOnly) {
        c.out = buildHttpFullResponseHeaders(fileSize, ct);
        c.closeAfterHeaders = true;
        return;
    }
    if (!rangeHeader.empty()) {
        const ByteRange br = parseHttpRange(rangeHeader, fileSize);
        if (!br.valid) {
            c.out = buildHttpErrorResponse(416, "Range Not Satisfiable", "");
            c.closeAfterHeaders = true;
            return;
        }
        c.start = br.start;
        c.end = br.end;
        c.next = br.start;
        c.streaming = true;
        c.out = buildHttpRangeResponseHeaders(br.start, br.end, fileSize, ct);
        applog::info("torrent", "http stream range " + std::to_string(br.start) + "-" +
                                    std::to_string(br.end) + " of " + std::to_string(fileSize));
    } else {
        c.start = 0;
        c.end = fileSize - 1;
        c.next = 0;
        c.streaming = true;
        c.out = buildHttpFullResponseHeaders(fileSize, ct);
        applog::info("torrent", "http stream full " + std::to_string(fileSize) + " bytes");
    }
    lastProgressMs = now;  // the stall clock starts with each request
}

void TorrentStream::Impl::sendClient(HttpClientState& c, long long now) {
    if (!c.headersDone) {
        while (c.outSent < c.out.size()) {
            const ssize_t n = send(c.fd, c.out.data() + c.outSent, c.out.size() - c.outSent, 0);
            if (n > 0) {
                c.outSent += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
            if (n < 0 && errno == EINTR) continue;
            closeClient(c);
            return;
        }
        c.headersDone = true;
        c.out.clear();
        if (c.closeAfterHeaders || !c.streaming) {
            closeClient(c);
            return;
        }
    }
    if (!c.streaming) return;

    const int pieceLen = static_cast<int>(info.pieceLength);
    if (pieceLen <= 0) return;
    while (c.next <= c.end) {
        const long long g = fileOffset + c.next;
        const int piece = static_cast<int>(g / pieceLen);
        const size_t off = static_cast<size_t>(g % pieceLen);
        auto it = cache.find(piece);
        if (it == cache.end() || off >= it->second.data.size()) break;  // wait for this piece

        long long remaining = c.end - c.next + 1;
        size_t chunk = it->second.data.size() - off;
        if (static_cast<long long>(chunk) > remaining) chunk = static_cast<size_t>(remaining);
        if (chunk > 32768) chunk = 32768;

        const ssize_t n = send(c.fd, it->second.data.data() + off, chunk, 0);
        if (n > 0) {
            c.next += n;
            c.bytesSent += n;
            it->second.lastUse = now;
            fallbackCursor = c.next;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        if (n < 0 && errno == EINTR) continue;
        closeClient(c);
        return;
    }
    if (c.next > c.end) closeClient(c);
}

void TorrentStream::Impl::fail(const std::string& msg) {
    if (!fatalError.empty()) return;
    fatalError = msg;
    applog::error("torrent", msg);
    std::lock_guard<std::mutex> lock(mu);
    shared.phase = "Error";
    shared.error = msg;
}

void TorrentStream::Impl::cleanup() {
    if (announceQ) announceQ->stop.store(true);
    reapAnnouncers(false);
    closeServer();
    for (Peer& p : peers) {
        if (p.fd >= 0) closeFd(p.fd);
    }
    peers.clear();
    for (PendingConnect& pc : connecting) {
        if (pc.fd >= 0) closeFd(pc.fd);
    }
    connecting.clear();
    for (HttpClientState& c : clients) {
        if (c.fd >= 0) closeFd(c.fd);
    }
    clients.clear();
    cache.clear();
    cacheBytes = 0;
    pieceHave.clear();
    active.clear();
    candidates.clear();
    metaBuf.clear();
    metaHave.clear();
    metaAsks.clear();
    {
        std::lock_guard<std::mutex> lock(mu);
        sharedUrl.clear();
    }
    applog::info("torrent", "stopped");
}

void TorrentStream::Impl::updatePhase(long long now) {
    if (now - speedWindowStartMs >= 1000) {
        speedKBps = static_cast<double>(bytesWindow) * 1000.0 /
                    static_cast<double>(now - speedWindowStartMs) / 1024.0;
        bytesWindow = 0;
        speedWindowStartMs = now;
    }

    bool anyClient = false;
    bool waiting = false;
    bool sentAny = false;
    for (const HttpClientState& c : clients) {
        if (c.fd < 0 || !c.parsed || !c.streaming || c.closeAfterHeaders) continue;
        if (!c.headersDone) continue;
        anyClient = true;
        if (c.bytesSent > 0) sentAny = true;
        if (c.next <= c.end) {
            const long long g = fileOffset + c.next;
            const long long piece = g / info.pieceLength;
            if (piece < 0 || piece >= static_cast<long long>(pieceHave.size()) ||
                !pieceHave[static_cast<size_t>(piece)]) {
                waiting = true;
            }
        }
    }

    int livePeers = 0;
    int seedCount = 0;
    for (const Peer& p : peers) {
        if (p.fd >= 0 && p.handshaked) {
            ++livePeers;
            if (p.isSeed) ++seedCount;
        }
    }

    std::string phase;
    if (!fatalError.empty()) {
        phase = "Error";
    } else if (!metaDone || fileIndex < 0) {
        phase = (now - lastProgressMs > 25000 && livePeers == 0) ? "Stalled" : "Fetching metadata";
    } else if (waiting && now - lastProgressMs > kStallMs) {
        phase = "Stalled";
    } else if (anyClient) {
        phase = sentAny ? "Streaming" : "Buffering";
    } else if (livePeers == 0) {
        phase = "Connecting peers";
    } else {
        phase = "Buffering";
    }

    curPhase = phase;
    curPeers = livePeers;
    curSeeds = seedCount;

    if (phase != lastPhase) {
        lastPhase = phase;
        if (phase != "Error" && phase != "Stopped") {
            applog::info("torrent", "phase: " + phase + " (peers " + std::to_string(livePeers) +
                                        ", speed " + std::to_string(static_cast<int>(speedKBps)) +
                                        " KB/s, " + std::to_string(havePieces) + "/" +
                                        std::to_string(totalPiecesInFile) + " pieces)");
        }
    }
}

void TorrentStream::Impl::pushStatus(long long now) {
    if (now - lastStatusPushMs < 250) return;
    lastStatusPushMs = now;
    int pct = 0;
    long long dl = 0;
    if (totalPiecesInFile > 0) {
        pct = static_cast<int>((havePieces * 100 + totalPiecesInFile / 2) / totalPiecesInFile);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        dl = havePieces * info.pieceLength;
        if (dl > fileSize) dl = fileSize;
    }
    std::lock_guard<std::mutex> lock(mu);
    if (!fatalError.empty()) {
        shared.phase = "Error";
    } else {
        shared.phase = curPhase;
    }
    shared.peers = curPeers;
    shared.seeds = curSeeds;
    shared.progressPct = pct;
    shared.speedKBps = speedKBps;
    shared.downloadedBytes = dl;
    shared.totalBytes = fileSize;
    shared.fileIndex = fileIndex;
    shared.fileCount = static_cast<int>(info.files.size());
}

void TorrentStream::Impl::run(const std::string& input) {
    resetSession();
    if (!setupServer()) {
        fail("Local server failed to start (port " + std::to_string(kDefaultPort) + ")");
        cleanup();
        activeFlag = false;
        return;
    }
    std::string err;
    if (!loadSource(input, err)) {
        fail(err);
        cleanup();
        activeFlag = false;
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mu);
        shared.name = info.name;
        shared.fileCount = static_cast<int>(info.files.size());
    }

    metaDone = (info.pieceLength > 0);
    if (metaDone) {
        const int pick = pickInitialFile();
        if (!setupSelectedFile(pick)) {
            fail("No playable file in torrent");
            cleanup();
            activeFlag = false;
            return;
        }
    }

    lastProgressMs = nowMs();
    speedWindowStartMs = lastProgressMs;
    applog::info("torrent", "worker loop starting (meta " + std::string(metaDone ? "ok" : "pending") + ")");

    while (!stopFlag && fatalError.empty()) {
        const long long now = nowMs();

        // A file switch asked for by the UI thread.
        int sel = -1;
        {
            std::lock_guard<std::mutex> lock(mu);
            if (selectRequested) {
                sel = pendingSelectFile;
                selectRequested = false;
            }
        }
        if (sel >= 0 && sel != fileIndex && metaDone) {
            if (sel < static_cast<int>(info.files.size()) && setupSelectedFile(sel)) {
                applog::info("torrent", "switched to file " + std::to_string(sel) + ": " +
                                            info.files[static_cast<size_t>(sel)].path);
            }
        }

        drainAnnouncedPeers();
        startConnects();

        // One poll() pass over everything this thread owns.
        struct Ref {
            int kind;  // 0 listen, 1 peer, 2 connect, 3 client
            int idx;
        };
        std::vector<struct pollfd> fds;
        std::vector<Ref> refs;
        fds.reserve(2 + peers.size() + connecting.size() + clients.size());
        refs.reserve(fds.capacity());
        if (listenFd >= 0) {
            struct pollfd pfd;
            pfd.fd = listenFd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            fds.push_back(pfd);
            refs.push_back({0, 0});
        }
        for (int i = 0; i < static_cast<int>(connecting.size()); ++i) {
            if (connecting[static_cast<size_t>(i)].fd < 0) continue;
            struct pollfd pfd;
            pfd.fd = connecting[static_cast<size_t>(i)].fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            fds.push_back(pfd);
            refs.push_back({2, i});
        }
        for (int i = 0; i < static_cast<int>(peers.size()); ++i) {
            if (peers[static_cast<size_t>(i)].fd < 0) continue;
            struct pollfd pfd;
            pfd.fd = peers[static_cast<size_t>(i)].fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            fds.push_back(pfd);
            refs.push_back({1, i});
        }
        for (int i = 0; i < static_cast<int>(clients.size()); ++i) {
            if (clients[static_cast<size_t>(i)].fd < 0) continue;
            struct pollfd pfd;
            pfd.fd = clients[static_cast<size_t>(i)].fd;
            pfd.events = POLLIN;  // also for parsed clients, to notice a closed socket
            pfd.revents = 0;
            fds.push_back(pfd);
            refs.push_back({3, i});
        }

        const int pr = poll(fds.data(), static_cast<nfds_t>(fds.size()), 20);
        if (pr > 0) {
            for (size_t k = 0; k < fds.size() && !stopFlag; ++k) {
                const short re = fds[k].revents;
                if (re == 0) continue;
                const Ref r = refs[k];
                if (r.kind == 0) {
                    if ((re & POLLIN) && listenFd >= 0) acceptClients(now);
                } else if (r.kind == 2) {
                    if (r.idx >= static_cast<int>(connecting.size())) continue;
                    PendingConnect& pc = connecting[static_cast<size_t>(r.idx)];
                    if (pc.fd < 0) continue;
                    int soErr = 0;
                    socklen_t len = sizeof(soErr);
                    if (getsockopt(pc.fd, SOL_SOCKET, SO_ERROR, &soErr, &len) < 0) soErr = errno;
                    if (soErr == 0) {
                        const int fd = pc.fd;
                        pc.fd = -1;
                        openPeer(fd, pc.addr, pc.port);
                    } else {
                        if (soErr == ECONNREFUSED) ++connectRefused;
                        else if (soErr == ETIMEDOUT) ++connectTimeout;
                        else if (soErr == EHOSTUNREACH || soErr == ENETUNREACH ||
                                 soErr == EADDRNOTAVAIL || soErr == EHOSTDOWN ||
                                 soErr == ENETDOWN) ++connectUnreachable;
                        else ++connectOther;
                        closeFd(pc.fd);
                    }
                } else if (r.kind == 1) {
                    if (r.idx >= static_cast<int>(peers.size())) continue;
                    Peer& p = peers[static_cast<size_t>(r.idx)];
                    if (p.fd < 0) continue;
                    if (re & (POLLERR | POLLHUP | POLLNVAL)) {
                        if (re & POLLIN) {
                            handlePeerReadable(p, now);
                        } else if (p.useMse && !p.mseDone) {
                            handleMseFailed(p, "connection closed");
                        } else {
                            dropPeer(p, "connection closed");
                        }
                    } else if (re & POLLIN) {
                        handlePeerReadable(p, now);
                    }
                } else {
                    if (r.idx >= static_cast<int>(clients.size())) continue;
                    HttpClientState& c = clients[static_cast<size_t>(r.idx)];
                    if (c.fd < 0) continue;
                    if (c.parsed) {
                        // After the request is parsed mpv sends nothing more: a readable parsed
                        // socket means the reader closed it (seek or abort). Free it now so it
                        // stops driving the piece priority and the client slot.
                        bool closed = (re & (POLLERR | POLLHUP | POLLNVAL)) != 0;
                        char tmp[64];
                        for (int k = 0; k < 8 && !closed; ++k) {
                            const ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
                            if (n > 0) continue;
                            if (n == 0) closed = true;
                            else if (errno == EINTR) continue;
                            else if (errno != EAGAIN && errno != EWOULDBLOCK) closed = true;
                            break;
                        }
                        if (closed) closeClient(c);
                    } else if (re & (POLLERR | POLLHUP | POLLNVAL)) {
                        if (re & POLLIN) handleClientReadable(c, now);
                        else closeClient(c);
                    } else if (re & POLLIN) {
                        handleClientReadable(c, now);
                    }
                }
            }
        }

        // Flush outgoing peer data (handshakes, requests).
        for (Peer& p : peers) {
            if (p.fd >= 0) sendPeerWrites(p);
        }
        // Serve HTTP clients from the piece cache.
        for (HttpClientState& c : clients) {
            if (c.fd >= 0 && c.parsed) sendClient(c, now);
        }

        // Timeouts.
        for (Peer& p : peers) {
            if (p.fd < 0) continue;
            const long long hsLimit = p.useMse ? kMseHandshakeTimeoutMs : kConnectTimeoutMs;
            if (!p.handshaked && now - p.connectStartMs > hsLimit) {
                if (p.useMse && !p.mseDone) {
                    handleMseFailed(p, "mse timeout");
                    continue;
                }
                dropPeer(p, "handshake timeout");
                continue;
            }
            if (p.handshaked && !p.pendingBlocks.empty() && now - p.lastBlockMs > kBlockStallMs) {
                dropPeer(p, "block timeout");
                continue;
            }
            if (p.handshaked && p.curPiece < 0 && p.pendingMeta < 0 && now - p.lastRecvMs > kPeerIdleMs) {
                dropPeer(p, "idle");
                continue;
            }
            if (p.handshaked && p.rateMs > 0 && now - p.rateMs >= 1000) {
                // Grow the in-flight window for fast peers so they can fill more of
                // the link, and shrink it for slow peers so their queued blocks do
                // not hold a piece back.
                if (!p.choking && p.curPiece >= 0) {
                    const double bps = p.blocksRecv * 1000.0 / static_cast<double>(now - p.rateMs);
                    if (bps >= 12.0 && p.pipelineLimit < kMaxPipelineBlocks) {
                        p.pipelineLimit = std::min(kMaxPipelineBlocks,
                                                   p.pipelineLimit + std::max(8, p.pipelineLimit / 2));
                    } else if (bps < 3.0 && p.pipelineLimit > 4) {
                        p.pipelineLimit = std::max(4, p.pipelineLimit / 2);
                    }
                }
                p.blocksRecv = 0;
                p.rateMs = now;
            }
        }
        for (HttpClientState& c : clients) {
            if (c.fd >= 0 && !c.parsed && now - c.openedMs > 10000) closeClient(c);
        }
        if (metaDone && now - lastReclaimMs >= 500) {
            lastReclaimMs = now;
            reclaimStaleBlocks(now);
        }

        if (!metaDone) {
            scheduleMetadataRequests(now);
            expireMetaRequests(now);
            if (checkMetadataReady()) {
                metaDone = true;
                // Bitfields that arrived before the metadata (magnet links) can be judged now.
                for (Peer& p : peers) {
                    if (p.bitfieldValid) p.isSeed = bitfieldHasAll(p.bitfield, info.pieceCount());
                }
                const int pick = pickInitialFile();
                if (!setupSelectedFile(pick)) {
                    fail("No playable file in torrent");
                    break;
                }
            }
        } else if (fileIndex >= 0 && fatalError.empty()) {
            wantList = computeWantedPieces();
            schedulePeers(now);
        }

        sweepPeers();
        sweepClients();
        sweepConnecting();
        logConnectStats(now);

        updatePhase(now);
        pushStatus(now);
    }

    cleanup();
    if (fatalError.empty()) {
        std::lock_guard<std::mutex> lock(mu);
        shared.phase = "Stopped";
        shared.peers = 0;
        shared.speedKBps = 0.0;
    }
    activeFlag = false;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

TorrentStream& TorrentStream::instance() {
    static TorrentStream instance;
    return instance;
}

TorrentStream::TorrentStream() : impl_(new Impl()) {}

TorrentStream::~TorrentStream() {
    stop();
}

bool TorrentStream::start(const std::string& magnetOrTorrentUrl, int preferredFileIndex, std::string& err) {
    stop();
    const std::string input = strutil::trim(magnetOrTorrentUrl);
    if (input.empty()) {
        err = "Empty torrent link";
        return false;
    }
    const std::string lower = strutil::toLower(input);
    const bool isMagnet = lower.compare(0, 7, "magnet:") == 0;
    const bool isUrl = lower.compare(0, 7, "http://") == 0 || lower.compare(0, 8, "https://") == 0;
    bool isHash = input.size() == 40;
    if (isHash) {
        std::string bytes;
        if (!hexToBytes(input, bytes) || bytes.size() != 20) isHash = false;
    }
    if (!isMagnet && !isUrl && !isHash) {
        err = "Unsupported torrent link";
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(impl_->mu);
        impl_->shared = Status();
        impl_->shared.phase = "Starting";
        impl_->sharedFiles.clear();
        impl_->sharedUrl.clear();
        impl_->pendingSelectFile = -1;
        impl_->selectRequested = false;
    }
    impl_->preferredFile = preferredFileIndex;
    impl_->stopFlag = false;
    impl_->activeFlag = true;
    impl_->worker = std::thread([this, input]() { impl_->run(input); });
    return true;
}

void TorrentStream::stop() {
    if (!impl_) return;
    impl_->stopFlag = true;
    if (impl_->worker.joinable()) impl_->worker.join();
    impl_->reapAnnouncers(false);
    impl_->activeFlag = false;
    std::lock_guard<std::mutex> lock(impl_->mu);
    impl_->sharedUrl.clear();
    if (impl_->shared.phase != "Error" && impl_->shared.phase != "Stopped") {
        impl_->shared.phase = "Stopped";
    }
    impl_->shared.peers = 0;
    impl_->shared.speedKBps = 0.0;
}

bool TorrentStream::active() const {
    return impl_ && impl_->activeFlag.load();
}

std::string TorrentStream::streamUrl() const {
    if (!impl_) return "";
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->sharedUrl;
}

TorrentStream::Status TorrentStream::status() const {
    if (!impl_) return Status();
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->shared;
}

std::vector<TorrentStream::FileEntry> TorrentStream::files() const {
    if (!impl_) return {};
    std::lock_guard<std::mutex> lock(impl_->mu);
    return impl_->sharedFiles;
}

bool TorrentStream::selectFile(int index) {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lock(impl_->mu);
    if (index < 0 || index >= static_cast<int>(impl_->sharedFiles.size())) return false;
    if (impl_->sharedFiles[static_cast<size_t>(index)].size <= 0) return false;
    if (!impl_->activeFlag.load()) return false;
    impl_->pendingSelectFile = index;
    impl_->selectRequested = true;
    return true;
}
