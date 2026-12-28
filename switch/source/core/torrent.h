// Embedded BitTorrent helpers for the Vidiio Switch port (pure C++17, host-tested).
// Part 1 of the torrent stack: bencode, .torrent / magnet parsing, BEP 9 metadata,
// tracker responses, peer-wire messages and the HTTP Range helpers for the local server.
// The Switch-only engine that uses these lives in source/nx/torrentstream.{h,cpp}.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

// ---------------------------------------------------------------------------
// Bencode
// ---------------------------------------------------------------------------

struct BValue {
    enum class Type { Int, String, List, Dict };
    Type type = Type::Int;
    long long i = 0;
    std::string s;
    std::vector<BValue> list;
    std::map<std::string, BValue> dict;
    // Byte range of this value inside the buffer given to bdecode(), -1 when built by hand.
    long long rawStart = -1;
    long long rawEnd = -1;

    static BValue makeInt(long long v) {
        BValue b;
        b.type = Type::Int;
        b.i = v;
        return b;
    }
    static BValue makeString(const std::string& v) {
        BValue b;
        b.type = Type::String;
        b.s = v;
        return b;
    }
    static BValue makeList() {
        BValue b;
        b.type = Type::List;
        return b;
    }
    static BValue makeDict() {
        BValue b;
        b.type = Type::Dict;
        return b;
    }
    const BValue* get(const std::string& key) const {
        if (type != Type::Dict) return nullptr;
        auto it = dict.find(key);
        return it == dict.end() ? nullptr : &it->second;
    }
};

// Decode one value that must fill the whole buffer. Fails on trailing bytes.
bool bdecode(const std::string& data, BValue& out);

// Decode one value starting at pos (in/out; pos advances past the value). Fails if incomplete.
bool bdecodePrefix(const std::string& data, size_t& pos, BValue& out);

// Encode a value (dict keys are written in sorted order, as the spec requires).
std::string bencode(const BValue& v);

// SHA-1 (raw 20 bytes / 40 lowercase hex chars).
std::string sha1Bytes(const std::string& data);
std::string sha1Hex(const std::string& data);

// Byte helpers.
std::string bytesToHex(const std::string& raw);
bool hexToBytes(const std::string& hex, std::string& rawOut);  // accepts upper/lower case
std::string base32ToHex(const std::string& base32);            // "" when invalid

// ---------------------------------------------------------------------------
// Torrent information
// ---------------------------------------------------------------------------

struct TorrentInfo {
    struct File {
        std::string path;
        long long offset = 0;  // byte offset in the torrent's concatenated payload
        long long length = 0;
    };

    std::string infoHash;                 // 40 lowercase hex chars
    std::string name;
    long long pieceLength = 0;
    long long totalLength = 0;
    std::vector<std::string> pieceHashes; // each exactly 20 raw bytes
    std::vector<File> files;
    std::vector<std::string> trackers;
    bool singleFile = false;
    int videoFileIndex = -1;
    bool hashVerified = false;  // true when the computed SHA-1 of the info dict equals infoHash
    std::string error;
    bool ok = false;

    int pieceCount() const { return static_cast<int>(pieceHashes.size()); }
};

// Parse a complete .torrent file (announce, announce-list and the info dict).
TorrentInfo torrentFromTorrentBytes(const std::string& bytes);

// Parse a magnet URI. Fills infoHash, name (dn) and trackers (tr). ok=true when the
// infohash is valid; the piece layout stays empty until applyMetadata().
TorrentInfo torrentFromMagnet(const std::string& magnet,
                              std::string* nameOut = nullptr,
                              std::vector<std::string>* trackersOut = nullptr);

// Parse a raw bencoded info dict (from BEP 9 ut_metadata) into info. Computes the SHA-1
// and sets hashVerified when it matches info.infoHash (or fills infoHash when empty).
// On a mismatch the parsed data is kept and hashVerified stays false.
bool applyMetadata(TorrentInfo& info, const std::string& infoDictBytes);

// Choose the file to stream: largest non-junk video file, with a mild preference for
// mp4/m4v/webm when they are at least 60% of the largest video; falls back to the
// largest file. Returns -1 when files is empty.
int pickVideoFile(const std::vector<TorrentInfo::File>& files);

// First piece that overlaps the file (inclusive). -1 for a bad index / empty file.
long long filePieceStart(const TorrentInfo& info, int fileIndex);
// One past the last piece that overlaps the file (exclusive, clamped to pieceCount).
long long filePieceEnd(const TorrentInfo& info, int fileIndex);

// Byte length of a piece (the last piece of the torrent can be shorter). 0 when invalid.
int pieceLengthAt(const TorrentInfo& info, int pieceIndex);

// True when piece pieceIndex holds at least one byte of the file.
bool fileOverlapsPiece(const TorrentInfo& info, int fileIndex, int pieceIndex);

// File-relative offset of the piece's first byte that lies inside the file
// (0 when the piece begins before the file), or -1 when the piece does not overlap it.
long long pieceFileOffset(const TorrentInfo& info, int pieceIndex, int fileIndex);

struct PieceSpan {
    int piece = 0;       // global piece index
    int pieceOffset = 0; // byte offset inside that piece
    int length = 0;      // bytes of the range in this piece
};

// Map the byte range [fileOffset, fileOffset + length) of a file onto pieces.
// The range is clamped to the end of the file. Returns false on bad input or empty range.
bool mapFileRangeToPieces(const TorrentInfo& info,
                          int fileIndex,
                          long long fileOffset,
                          long long length,
                          std::vector<PieceSpan>& out);

// SHA-1 check of a downloaded piece against pieceHashes[pieceIndex].
bool verifyPiece(const TorrentInfo& info, int pieceIndex, const std::string& data);

// Ordered plan of pieces to fetch for streaming a file (first piece first).
// cursors are byte offsets inside the file where readers are waiting. The piece
// under each cursor comes first, then the first piece of the file (container
// header, when prefetchHead is set), then the last pieces (the Matroska cues /
// MP4 index at the end of the file, tailBytes worth, when prefetchTail is set),
// then read-ahead pieces behind each cursor (none when readAheadBytes is 0, so
// only reader and prefetch pieces are planned). Returns no duplicate pieces and no
// pieces outside the file.
std::vector<int> planStreamPieces(const TorrentInfo& info,
                                  int fileIndex,
                                  const std::vector<long long>& cursors,
                                  long long readAheadBytes,
                                  long long tailBytes,
                                  bool prefetchHead = true,
                                  bool prefetchTail = true);

// ---------------------------------------------------------------------------
// Trackers
// ---------------------------------------------------------------------------

// Compact peers: 6 bytes each (4-byte IPv4 + 2-byte big-endian port).
std::vector<std::pair<std::string, int>> parseCompactPeers(const std::string& bytes6);

// Peer bitfield helpers (BEP 3): piece i is bit (0x80 >> (i % 8)) of byte i / 8.
// bitfieldHasPiece is false for a bad index or a missing byte. bitfieldHasAll is true only
// when every piece 0..pieceCount-1 is set; the spare bits after the last piece are ignored.
bool bitfieldHasPiece(const std::string& bitfield, int piece);
bool bitfieldHasAll(const std::string& bitfield, int pieceCount);

struct AnnounceResult {
    std::vector<std::pair<std::string, int>> peers;  // (ip, port)
    int intervalSec = 1800;
    long long seeders = 0;
    long long leechers = 0;
    std::string error;
    bool ok = false;
};

// Parse a bencoded HTTP tracker announce response (compact peers, dict peers, failure).
AnnounceResult parseTrackerResponse(const std::string& body);

// Build an HTTP announce URL (compact=1, numwant, event). info_hash is the
// percent-encoded 20 raw bytes decoded from infoHashHex; an existing query is kept.
// event is empty for regular re-announces (no event key in the URL).
std::string buildAnnounceUrl(const std::string& trackerUrl,
                             const std::string& infoHashHex,
                             const std::string& peerId,
                             int port,
                             long long left,
                             const std::string& event = "started",
                             int numwant = 50);

// ---------------------------------------------------------------------------
// UDP trackers (BEP 15)
// ---------------------------------------------------------------------------

// Announce event values of a UDP tracker request.
constexpr int kUdpEventNone = 0;
constexpr int kUdpEventCompleted = 1;
constexpr int kUdpEventStarted = 2;
constexpr int kUdpEventStopped = 3;

struct UdpTrackerAddress {
    std::string host;  // lower-case host name or IPv4 literal
    int port = 0;
    bool ok = false;
};

// Parse "udp://host:port/announce". Port 80 when the URL gives none; IPv6 is not supported.
UdpTrackerAddress parseUdpTrackerUrl(const std::string& url);

// 16-byte connect request: protocol id 0x41727101980, action 0, transaction id.
std::string buildUdpConnectRequest(unsigned int transactionId);

// Parse a connect response (16 bytes: action 0, transaction id, 64-bit connection id).
// Returns false on a short reply, another action or a transaction id mismatch.
bool parseUdpConnectResponse(const std::string& data,
                             unsigned int transactionId,
                             unsigned long long& connectionIdOut);

// 98-byte announce request: connection id, action 1, transaction id, info hash (20),
// peer id (20), downloaded, left, uploaded, event, IP (0), key, numwant (-1..200), port.
std::string buildUdpAnnounceRequest(unsigned long long connectionId,
                                    unsigned int transactionId,
                                    const std::string& infoHashHex,
                                    const std::string& peerId,
                                    long long left,
                                    int event,
                                    int port,
                                    int numwant,
                                    unsigned int key);

// Parse an announce response: action 1, transaction id, interval, leechers, seeders, then
// compact IPv4 peers (6 bytes each). Action 3 (error) fills error with the tracker message.
AnnounceResult parseUdpTrackerResponse(const std::string& data, unsigned int transactionId);

// ---------------------------------------------------------------------------
// HTTP Range helpers (local streaming server)
// ---------------------------------------------------------------------------

struct ByteRange {
    long long start = 0;
    long long end = -1;  // inclusive
    bool valid = false;
};

// Parse a Range header value against a file of totalSize bytes. Supports
// "bytes=start-", "bytes=start-end" and "bytes=-suffix"; invalid or unsatisfiable
// ranges give valid=false.
ByteRange parseHttpRange(const std::string& headerValue, long long totalSize);

// "HTTP/1.1 206 Partial Content" + Content-Type/Accept-Ranges/Content-Range/Content-Length.
std::string buildHttpRangeResponseHeaders(long long start,
                                          long long end,
                                          long long totalSize,
                                          const std::string& contentType,
                                          bool keepAlive = false);

// "HTTP/1.1 200 OK" for a full response of totalSize bytes.
std::string buildHttpFullResponseHeaders(long long totalSize,
                                         const std::string& contentType,
                                         bool keepAlive = false);

// Short error response ("HTTP/1.1 416 Range Not Satisfiable", Connection: close).
std::string buildHttpErrorResponse(int code, const std::string& reason, const std::string& body);

// "video/mp4", "video/webm", "video/x-matroska", ... based on the path extension.
// Any other extension gives "application/octet-stream".
std::string guessVideoContentType(const std::string& path);

// ---------------------------------------------------------------------------
// BEP 9 (ut_metadata) and BEP 10 extended messages
// ---------------------------------------------------------------------------

// Bencoded extended handshake: d{ e: 1, m: { ut_metadata: id, ut_pex: 2 }, metadata_size, p, v }.
// e = 1 advertises MSE/PE protocol encryption support.
// metadataSize < 0 leaves metadata_size out (we do not have the metadata yet).
std::string buildExtHandshake(int utMetadataId, int metadataSize = -1);

// Peers from a ut_pex (BEP 11) message payload: d{ added: <compact IPv4 peers>, ... }.
std::vector<std::pair<std::string, int>> parsePexAdded(const std::string& payload);

// Inspect a decoded extended handshake dict.
bool parseExtHandshake(const BValue& msg,
                       int& utMetadataIdOut,
                       int& metadataSizeOut,
                       bool& hasUtMetadata);

// Decode and inspect a raw extended handshake payload.
bool parseExtHandshakeBytes(const std::string& payload,
                            int& utMetadataIdOut,
                            int& metadataSizeOut,
                            bool& hasUtMetadata);

// ut_metadata request: d{ msg_type: 0, piece: piece }.
std::string buildMetadataRequest(int utMetadataId, int piece);

struct MetadataPiece {
    int msgType = -1;    // 0 request, 1 data, 2 reject
    int piece = -1;
    int totalSize = 0;   // only present in replies
    std::string data;    // raw bytes that followed the bencoded dict (msgType == 1)
    bool ok = false;
};

// Parse the payload of an extended message sent with our ut_metadata id:
// a bencoded dict, optionally followed by raw piece bytes.
MetadataPiece parseMetadataMessage(const std::string& payload);

// ---------------------------------------------------------------------------
// Peer wire protocol
// ---------------------------------------------------------------------------

constexpr int kTorrentBlockSize = 16384;
constexpr int kMaxPeerMessageLength = 1 << 20;

// 68-byte BitTorrent handshake with the extended-protocol reserved bit set.
std::string buildHandshake(const TorrentInfo& info, const std::string& peerId);

// Validate the first 68 bytes of a handshake against the torrent's info hash.
bool parseHandshake(const std::string& buf, const std::string& expectedInfoHashHex);

// Handshake reserved byte 5 (0-based) tells whether the peer supports BEP 10.
bool handshakeSupportsExtended(const std::string& buf);

// length-prefixed message: 4-byte big-endian length (1 + payload) + id + payload.
std::string buildMessage(unsigned char id, const std::string& payload = "");
std::string buildRequestMsg(int index, int begin, int length);  // id 6
std::string buildInterestedMsg();                               // id 2
std::string buildUnchokeMsg();                                  // id 1
std::string buildHaveMsg(int index);                            // id 4
std::string buildExtendedMsg(int extId, const std::string& payload);  // id 20

struct PeerMessage {
    int length = 0;      // body length as announced (0 = keep-alive)
    int id = -1;         // -1 keep-alive, -2 = invalid/oversized (drop the peer)
    std::string payload; // bytes after the id
};

// Try to read one message from buf. Returns the number of bytes consumed, or 0 when
// more data is needed. An unreasonable length yields 1 with out.id == -2: the caller
// must drop the connection (the stream is out of sync).
size_t tryParsePeerMessage(const std::string& buf, PeerMessage& out);
