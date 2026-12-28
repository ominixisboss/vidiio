// Embedded BitTorrent helpers (bencode, .torrent / magnet, BEP 9/10, tracker responses,
// peer wire framing, HTTP Range helpers). Pure C++17: no sockets, no libcurl, no SDL.
#include "torrent.h"

#include "models.h"
#include "strutil.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <set>

namespace {

// ---------------------------------------------------------------------------
// Byte order helpers
// ---------------------------------------------------------------------------

uint32_t readBe32(const char* p) {
    const unsigned char* b = reinterpret_cast<const unsigned char*>(p);
    return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
           (static_cast<uint32_t>(b[2]) << 8) | static_cast<uint32_t>(b[3]);
}

void appendBe32(std::string& out, uint32_t v) {
    out.push_back(static_cast<char>((v >> 24) & 0xFF));
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>(v & 0xFF));
}

uint64_t readBe64(const char* p) {
    const unsigned char* b = reinterpret_cast<const unsigned char*>(p);
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v = (v << 8) | static_cast<uint64_t>(b[i]);
    return v;
}

void appendBe64(std::string& out, uint64_t v) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<char>((v >> shift) & 0xFF));
    }
}

// ---------------------------------------------------------------------------
// Bencode decoding
// ---------------------------------------------------------------------------

bool decodeAt(const std::string& d, size_t& pos, BValue& out, int depth) {
    if (depth > 32 || pos >= d.size()) return false;
    const long long start = static_cast<long long>(pos);
    const char c = d[pos];

    if (c == 'i') {
        const size_t end = d.find('e', pos + 1);
        if (end == std::string::npos) return false;
        const std::string num = d.substr(pos + 1, end - pos - 1);
        if (num.empty() || num.size() > 20) return false;
        size_t k = 0;
        bool neg = false;
        if (num[0] == '-') {
            neg = true;
            k = 1;
            if (num.size() == 1) return false;
        }
        for (size_t j = k; j < num.size(); ++j) {
            if (num[j] < '0' || num[j] > '9') return false;
        }
        // No leading zeros ("i03e") and no "-0", as the spec requires.
        if (num.size() > (neg ? 2u : 1u) && num[neg ? 1u : 0u] == '0') return false;
        if (neg && num == "-0") return false;
        long long value = 0;
        for (size_t j = k; j < num.size(); ++j) value = value * 10 + (num[j] - '0');
        out.type = BValue::Type::Int;
        out.i = neg ? -value : value;
        pos = end + 1;
    } else if (c >= '0' && c <= '9') {
        const size_t colon = d.find(':', pos);
        if (colon == std::string::npos || colon - pos > 10) return false;
        long long len = 0;
        for (size_t j = pos; j < colon; ++j) {
            if (d[j] < '0' || d[j] > '9') return false;
            len = len * 10 + (d[j] - '0');
            if (len > static_cast<long long>(d.size())) return false;
        }
        if (colon + 1 + static_cast<size_t>(len) > d.size()) return false;
        out.type = BValue::Type::String;
        out.s = d.substr(colon + 1, static_cast<size_t>(len));
        pos = colon + 1 + static_cast<size_t>(len);
    } else if (c == 'l') {
        out.type = BValue::Type::List;
        ++pos;
        while (pos < d.size() && d[pos] != 'e') {
            BValue v;
            if (!decodeAt(d, pos, v, depth + 1)) return false;
            out.list.push_back(std::move(v));
        }
        if (pos >= d.size()) return false;
        ++pos;
    } else if (c == 'd') {
        out.type = BValue::Type::Dict;
        ++pos;
        while (pos < d.size() && d[pos] != 'e') {
            BValue key;
            if (!decodeAt(d, pos, key, depth + 1)) return false;
            if (key.type != BValue::Type::String) return false;
            BValue v;
            if (!decodeAt(d, pos, v, depth + 1)) return false;
            out.dict[key.s] = std::move(v);
        }
        if (pos >= d.size()) return false;
        ++pos;
    } else {
        return false;
    }

    out.rawStart = start;
    out.rawEnd = static_cast<long long>(pos);
    return true;
}

std::string encodeValue(const BValue& v) {
    switch (v.type) {
        case BValue::Type::Int:
            return "i" + std::to_string(v.i) + "e";
        case BValue::Type::String:
            return std::to_string(v.s.size()) + ":" + v.s;
        case BValue::Type::List: {
            std::string out = "l";
            for (const BValue& item : v.list) out += encodeValue(item);
            out += "e";
            return out;
        }
        case BValue::Type::Dict: {
            std::string out = "d";
            // std::map keeps the keys sorted, which is what bencode expects.
            for (const auto& kv : v.dict) {
                out += encodeValue(BValue::makeString(kv.first));
                out += encodeValue(kv.second);
            }
            out += "e";
            return out;
        }
    }
    return "";
}

std::string percentEncodeBytes(const std::string& raw) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(raw.size() * 3);
    for (unsigned char c : raw) {
        out.push_back('%');
        out.push_back(hex[c >> 4]);
        out.push_back(hex[c & 0x0F]);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Info dict parsing
// ---------------------------------------------------------------------------

bool stringField(const BValue& dict, const char* key, std::string& out) {
    const BValue* v = dict.get(key);
    if (!v || v->type != BValue::Type::String) return false;
    out = v->s;
    return true;
}

bool intField(const BValue& dict, const char* key, long long& out) {
    const BValue* v = dict.get(key);
    if (!v || v->type != BValue::Type::Int) return false;
    out = v->i;
    return true;
}

const BValue* dictField(const BValue& dict, const char* key, BValue::Type type) {
    const BValue* v = dict.get(key);
    if (!v || v->type != type) return nullptr;
    return v;
}

// Fill name, piece layout and files from an already-decoded info dictionary.
bool parseInfoValue(const BValue& infoVal, TorrentInfo& out, std::string& err) {
    if (infoVal.type != BValue::Type::Dict) {
        err = "info is not a dict";
        return false;
    }

    std::string name;
    if (!stringField(infoVal, "name", name) || name.empty()) {
        if (!stringField(infoVal, "name.utf-8", name) || name.empty()) name = "torrent";
    }

    long long pieceLength = 0;
    if (!intField(infoVal, "piece length", pieceLength) || pieceLength <= 0 ||
        pieceLength > 64LL * 1024 * 1024) {
        err = "bad piece length";
        return false;
    }

    const BValue* piecesVal = dictField(infoVal, "pieces", BValue::Type::String);
    if (!piecesVal || piecesVal->s.empty() || piecesVal->s.size() % 20 != 0) {
        err = "bad pieces field";
        return false;
    }

    std::vector<std::string> hashes;
    hashes.reserve(piecesVal->s.size() / 20);
    for (size_t i = 0; i + 20 <= piecesVal->s.size(); i += 20) {
        hashes.push_back(piecesVal->s.substr(i, 20));
    }

    std::vector<TorrentInfo::File> files;
    bool singleFile = false;
    long long total = 0;

    const BValue* filesVal = dictField(infoVal, "files", BValue::Type::List);
    if (filesVal) {
        for (const BValue& fv : filesVal->list) {
            if (fv.type != BValue::Type::Dict) {
                err = "bad file entry";
                return false;
            }
            long long len = 0;
            if (!intField(fv, "length", len) || len < 0) {
                err = "bad file length";
                return false;
            }
            const BValue* pathVal = dictField(fv, "path", BValue::Type::List);
            if (!pathVal) pathVal = dictField(fv, "path.utf-8", BValue::Type::List);
            if (!pathVal || pathVal->list.empty()) {
                err = "bad file path";
                return false;
            }
            std::string path;
            for (const BValue& part : pathVal->list) {
                if (part.type != BValue::Type::String) {
                    err = "bad path component";
                    return false;
                }
                if (!path.empty()) path += "/";
                path += part.s;
            }
            TorrentInfo::File f;
            f.path = path;
            f.offset = total;
            f.length = len;
            files.push_back(f);
            total += len;
        }
        if (files.empty()) {
            err = "no files in torrent";
            return false;
        }
    } else {
        long long len = 0;
        if (!intField(infoVal, "length", len) || len <= 0) {
            err = "bad torrent length";
            return false;
        }
        TorrentInfo::File f;
        f.path = name;
        f.offset = 0;
        f.length = len;
        files.push_back(f);
        total = len;
        singleFile = true;
    }

    if (total <= 0) {
        err = "empty torrent";
        return false;
    }

    const long long expectedPieces = (total + pieceLength - 1) / pieceLength;
    if (expectedPieces != static_cast<long long>(hashes.size())) {
        err = "piece count mismatch";
        return false;
    }

    out.name = name;
    out.pieceLength = pieceLength;
    out.totalLength = total;
    out.pieceHashes = std::move(hashes);
    out.files = std::move(files);
    out.singleFile = singleFile;
    out.videoFileIndex = pickVideoFile(out.files);
    return true;
}

void addTrackerUnique(std::vector<std::string>& list, const std::string& raw) {
    const std::string t = strutil::trim(raw);
    if (t.empty()) return;
    if (std::find(list.begin(), list.end(), t) == list.end()) list.push_back(t);
}

// ---------------------------------------------------------------------------
// File picking helpers
// ---------------------------------------------------------------------------

// Lowercased path with separators turned into spaces and a space at both ends,
// so token searches like " sample " only match whole name parts.
std::string paddedLowerPath(const std::string& path) {
    std::string s = " " + strutil::toLower(path) + " ";
    for (char& c : s) {
        if (c == '.' || c == '_' || c == '-' || c == '/' || c == '\\') c = ' ';
    }
    return s;
}

bool isJunkPath(const std::string& path) {
    const std::string p = paddedLowerPath(path);
    static const char* const kJunk[] = {
        " sample ",       " trailer ",     " trailers ",      " extra ",       " extras ",
        " bonus ",        " featurette ",  " featurettes ",   " interview ",   " interviews ",
        " preview ",      " previews ",    " deleted scene ", " behind the scenes ",
    };
    for (const char* token : kJunk) {
        if (p.find(token) != std::string::npos) return true;
    }
    return false;
}

bool hasVideoExtension(const std::string& path) {
    static const char* const kExt[] = {
        ".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".ts", ".m2ts", ".mts", ".mpg",
        ".mpeg", ".vob", ".flv", ".wmv", ".asf", ".ogv", ".3gp", ".rmvb", ".divx", ".f4v",
    };
    const std::string lower = strutil::toLower(path);
    for (const char* ext : kExt) {
        if (strutil::endsWith(lower, ext)) return true;
    }
    return false;
}

bool hasPreferredContainer(const std::string& path) {
    const std::string lower = strutil::toLower(path);
    return strutil::endsWith(lower, ".mp4") || strutil::endsWith(lower, ".m4v") ||
           strutil::endsWith(lower, ".webm");
}

constexpr long long kMinVideoFileBytes = 2LL * 1024 * 1024;

bool validFileIndex(const TorrentInfo& info, int fileIndex) {
    return fileIndex >= 0 && fileIndex < static_cast<int>(info.files.size());
}

bool parseStrictUInt(const std::string& s, long long& out) {
    if (s.empty() || s.size() > 18) return false;
    long long v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + (c - '0');
    }
    out = v;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Bencode public API
// ---------------------------------------------------------------------------

bool bdecode(const std::string& data, BValue& out) {
    size_t pos = 0;
    BValue v;
    if (!decodeAt(data, pos, v, 0)) return false;
    if (pos != data.size()) return false;
    out = std::move(v);
    return true;
}

bool bdecodePrefix(const std::string& data, size_t& pos, BValue& out) {
    if (pos > data.size()) return false;
    BValue v;
    if (!decodeAt(data, pos, v, 0)) return false;
    out = std::move(v);
    return true;
}

std::string bencode(const BValue& v) {
    return encodeValue(v);
}

// ---------------------------------------------------------------------------
// SHA-1
// ---------------------------------------------------------------------------

std::string sha1Bytes(const std::string& data) {
    uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu, h3 = 0x10325476u,
             h4 = 0xC3D2E1F0u;
    std::string msg = data;
    const uint64_t bitLen = static_cast<uint64_t>(data.size()) * 8u;
    msg.push_back(static_cast<char>(0x80));
    while (msg.size() % 64 != 56) msg.push_back('\0');
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<char>((bitLen >> (i * 8)) & 0xFF));
    }
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) w[i] = readBe32(msg.data() + off + i * 4);
        for (int i = 16; i < 80; ++i) {
            const uint32_t v = w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16];
            w[i] = (v << 1) | (v >> 31);
        }
        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const uint32_t temp = ((a << 5) | (a >> 27)) + f + e + k + w[i];
            e = d;
            d = c;
            c = (b << 30) | (b >> 2);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }
    std::string raw;
    raw.reserve(20);
    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (uint32_t h : hs) appendBe32(raw, h);
    return raw;
}

std::string sha1Hex(const std::string& data) {
    return bytesToHex(sha1Bytes(data));
}

std::string bytesToHex(const std::string& raw) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(raw.size() * 2);
    for (unsigned char c : raw) {
        out.push_back(hex[c >> 4]);
        out.push_back(hex[c & 0x0F]);
    }
    return out;
}

bool hexToBytes(const std::string& hex, std::string& rawOut) {
    rawOut.clear();
    if (hex.size() % 2 != 0) return false;
    auto hv = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    rawOut.reserve(hex.size() / 2);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = hv(hex[i]);
        const int lo = hv(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            rawOut.clear();
            return false;
        }
        rawOut.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

std::string base32ToHex(const std::string& base32) {
    if (base32.empty()) return "";
    uint64_t buf = 0;
    int bits = 0;
    std::string raw;
    for (char ch : base32) {
        int v = -1;
        if (ch >= 'A' && ch <= 'Z') {
            v = ch - 'A';
        } else if (ch >= 'a' && ch <= 'z') {
            v = ch - 'a';
        } else if (ch >= '2' && ch <= '7') {
            v = ch - '2' + 26;
        } else {
            return "";
        }
        buf = (buf << 5) | static_cast<uint64_t>(v);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            raw.push_back(static_cast<char>((buf >> bits) & 0xFF));
            buf &= (bits == 0) ? 0 : ((1ULL << bits) - 1ULL);
        }
    }
    if (raw.size() != 20) return "";
    return bytesToHex(raw);
}

// ---------------------------------------------------------------------------
// Torrent parsing
// ---------------------------------------------------------------------------

TorrentInfo torrentFromTorrentBytes(const std::string& bytes) {
    TorrentInfo info;
    BValue root;
    if (!bdecode(bytes, root) || root.type != BValue::Type::Dict) {
        info.error = "not a bencoded dict";
        return info;
    }
    const BValue* infoVal = dictField(root, "info", BValue::Type::Dict);
    if (!infoVal) {
        info.error = "missing info dict";
        return info;
    }
    TorrentInfo parsed;
    std::string err;
    if (!parseInfoValue(*infoVal, parsed, err)) {
        info.error = err;
        return info;
    }
    std::string rawInfo;
    if (infoVal->rawStart >= 0 && infoVal->rawEnd > infoVal->rawStart &&
        infoVal->rawEnd <= static_cast<long long>(bytes.size())) {
        rawInfo = bytes.substr(static_cast<size_t>(infoVal->rawStart),
                               static_cast<size_t>(infoVal->rawEnd - infoVal->rawStart));
    } else {
        rawInfo = bencode(*infoVal);
    }

    info.infoHash = sha1Hex(rawInfo);
    info.hashVerified = true;

    std::string announce;
    if (stringField(root, "announce", announce)) addTrackerUnique(info.trackers, announce);
    if (const BValue* tiers = dictField(root, "announce-list", BValue::Type::List)) {
        for (const BValue& tier : tiers->list) {
            if (tier.type == BValue::Type::List) {
                for (const BValue& t : tier.list) {
                    if (t.type == BValue::Type::String) addTrackerUnique(info.trackers, t.s);
                }
            } else if (tier.type == BValue::Type::String) {
                addTrackerUnique(info.trackers, tier.s);
            }
        }
    }

    info.name = parsed.name;
    info.pieceLength = parsed.pieceLength;
    info.totalLength = parsed.totalLength;
    info.pieceHashes = std::move(parsed.pieceHashes);
    info.files = std::move(parsed.files);
    info.singleFile = parsed.singleFile;
    info.videoFileIndex = parsed.videoFileIndex;
    info.ok = true;
    return info;
}

TorrentInfo torrentFromMagnet(const std::string& magnet,
                              std::string* nameOut,
                              std::vector<std::string>* trackersOut) {
    TorrentInfo info;
    const std::string m = strutil::trim(magnet);
    if (m.size() < 8 || strutil::toLower(m.substr(0, 7)) != "magnet:") {
        info.error = "not a magnet URI";
        return info;
    }
    const size_t q = m.find('?');
    if (q == std::string::npos) {
        info.error = "magnet has no infohash";
        return info;
    }
    std::string query = m.substr(q + 1);
    const size_t hashPos = query.find('#');
    if (hashPos != std::string::npos) query = query.substr(0, hashPos);

    std::string infoHash;
    std::string displayName;
    std::vector<std::string> trackers;

    for (const std::string& part : strutil::split(query, '&')) {
        if (part.empty()) continue;
        const size_t eq = part.find('=');
        const std::string key = strutil::toLower(eq == std::string::npos ? part : part.substr(0, eq));
        const std::string value = strutil::urlDecode(eq == std::string::npos ? std::string() : part.substr(eq + 1));

        if (key == "xt") {
            const std::string lv = strutil::toLower(value);
            if (strutil::startsWith(lv, "urn:btih:") && infoHash.empty()) {
                const std::string raw = strutil::trim(value.substr(9));
                if (raw.size() == 40) {
                    std::string bytes;
                    if (hexToBytes(raw, bytes) && bytes.size() == 20) infoHash = bytesToHex(bytes);
                } else if (raw.size() == 32) {
                    infoHash = base32ToHex(raw);
                }
            }
        } else if (key == "dn") {
            if (displayName.empty()) displayName = value;
        } else if (key == "tr") {
            addTrackerUnique(trackers, value);
        }
    }

    if (infoHash.empty()) {
        info.error = "magnet has no valid infohash";
        return info;
    }

    info.infoHash = infoHash;
    info.name = displayName;
    info.trackers = trackers;
    info.ok = true;
    if (nameOut) *nameOut = displayName;
    if (trackersOut) *trackersOut = trackers;
    return info;
}

bool applyMetadata(TorrentInfo& info, const std::string& infoDictBytes) {
    BValue root;
    if (!bdecode(infoDictBytes, root) || root.type != BValue::Type::Dict) {
        info.error = "bad metadata (not a bencoded dict)";
        return false;
    }
    TorrentInfo parsed;
    std::string err;
    if (!parseInfoValue(root, parsed, err)) {
        info.error = err;
        return false;
    }

    const std::string computed = sha1Hex(infoDictBytes);
    if (info.infoHash.empty()) {
        info.infoHash = computed;
        info.hashVerified = true;
    } else {
        info.hashVerified = (strutil::toLower(info.infoHash) == computed);
        if (info.hashVerified) info.infoHash = computed;
    }

    if (parsed.name.empty()) parsed.name = info.name;
    for (const std::string& t : info.trackers) addTrackerUnique(parsed.trackers, t);

    info.name = parsed.name;
    info.pieceLength = parsed.pieceLength;
    info.totalLength = parsed.totalLength;
    info.pieceHashes = std::move(parsed.pieceHashes);
    info.files = std::move(parsed.files);
    info.singleFile = parsed.singleFile;
    info.videoFileIndex = parsed.videoFileIndex;
    info.trackers = std::move(parsed.trackers);
    info.error.clear();
    info.ok = true;
    return true;
}

int pickVideoFile(const std::vector<TorrentInfo::File>& files) {
    if (files.empty()) return -1;

    auto collect = [&](bool needVideoExt, bool needMinSize, bool skipJunk, std::vector<int>& out) {
        out.clear();
        for (int i = 0; i < static_cast<int>(files.size()); ++i) {
            const TorrentInfo::File& f = files[i];
            if (f.length <= 0) continue;
            // Files over 4 GB cannot play in the Switch player.
            if (f.length > kMaxPlayableStreamBytes) continue;
            if (needVideoExt && !hasVideoExtension(f.path)) continue;
            if (needMinSize && f.length < kMinVideoFileBytes) continue;
            if (skipJunk && isJunkPath(f.path)) continue;
            out.push_back(i);
        }
    };

    std::vector<int> pool;
    collect(true, true, true, pool);
    if (pool.empty()) collect(true, false, true, pool);
    if (pool.empty()) collect(true, false, false, pool);
    if (pool.empty()) collect(false, false, true, pool);
    if (pool.empty()) collect(false, false, false, pool);
    if (pool.empty()) return -1;

    long long largest = 0;
    int bestAny = -1;
    for (int i : pool) {
        if (files[i].length > largest) {
            largest = files[i].length;
            bestAny = i;
        }
    }
    if (bestAny < 0) return -1;

    // A lighter mp4/webm that is at least 60% of the largest video is easier to stream.
    int bestPreferred = -1;
    long long preferredSize = 0;
    for (int i : pool) {
        if (!hasPreferredContainer(files[i].path)) continue;
        if (files[i].length * 10 < largest * 6) continue;
        if (files[i].length > preferredSize) {
            preferredSize = files[i].length;
            bestPreferred = i;
        }
    }
    return bestPreferred >= 0 ? bestPreferred : bestAny;
}

// ---------------------------------------------------------------------------
// Piece / file mapping
// ---------------------------------------------------------------------------

long long filePieceStart(const TorrentInfo& info, int fileIndex) {
    if (!validFileIndex(info, fileIndex) || info.pieceLength <= 0) return -1;
    const TorrentInfo::File& f = info.files[static_cast<size_t>(fileIndex)];
    if (f.length <= 0 || f.offset < 0) return -1;
    return f.offset / info.pieceLength;
}

long long filePieceEnd(const TorrentInfo& info, int fileIndex) {
    if (!validFileIndex(info, fileIndex) || info.pieceLength <= 0) return -1;
    const TorrentInfo::File& f = info.files[static_cast<size_t>(fileIndex)];
    if (f.length <= 0 || f.offset < 0) return -1;
    long long end = (f.offset + f.length - 1) / info.pieceLength + 1;
    const long long count = info.pieceCount();
    if (end > count) end = count;
    return end;
}

int pieceLengthAt(const TorrentInfo& info, int pieceIndex) {
    if (info.pieceLength <= 0 || pieceIndex < 0 || pieceIndex >= info.pieceCount()) return 0;
    const long long start = static_cast<long long>(pieceIndex) * info.pieceLength;
    if (start >= info.totalLength) return 0;
    const long long remaining = info.totalLength - start;
    return static_cast<int>(std::min(info.pieceLength, remaining));
}

bool fileOverlapsPiece(const TorrentInfo& info, int fileIndex, int pieceIndex) {
    if (!validFileIndex(info, fileIndex) || info.pieceLength <= 0) return false;
    const int plen = pieceLengthAt(info, pieceIndex);
    if (plen <= 0) return false;
    const TorrentInfo::File& f = info.files[static_cast<size_t>(fileIndex)];
    if (f.length <= 0) return false;
    const long long pieceStart = static_cast<long long>(pieceIndex) * info.pieceLength;
    const long long pieceEnd = pieceStart + plen;
    const long long fileStart = f.offset;
    const long long fileEnd = f.offset + f.length;
    return pieceStart < fileEnd && pieceEnd > fileStart;
}

long long pieceFileOffset(const TorrentInfo& info, int pieceIndex, int fileIndex) {
    if (!fileOverlapsPiece(info, fileIndex, pieceIndex)) return -1;
    const long long pieceStart = static_cast<long long>(pieceIndex) * info.pieceLength;
    const long long fileStart = info.files[static_cast<size_t>(fileIndex)].offset;
    return pieceStart > fileStart ? pieceStart - fileStart : 0;
}

bool mapFileRangeToPieces(const TorrentInfo& info,
                          int fileIndex,
                          long long fileOffset,
                          long long length,
                          std::vector<PieceSpan>& out) {
    out.clear();
    if (!validFileIndex(info, fileIndex) || info.pieceLength <= 0) return false;
    const TorrentInfo::File& f = info.files[static_cast<size_t>(fileIndex)];
    if (fileOffset < 0 || length <= 0 || fileOffset >= f.length) return false;

    const long long fileEnd = f.offset + f.length;
    long long g = f.offset + fileOffset;
    const long long end = std::min(fileEnd, g + length);
    const long long count = info.pieceCount();

    while (g < end) {
        const long long piece = g / info.pieceLength;
        if (piece < 0 || piece >= count) return false;
        const int pieceOffset = static_cast<int>(g % info.pieceLength);
        const long long pieceEnd = (piece + 1) * info.pieceLength;
        const long long take = std::min(end, pieceEnd) - g;
        PieceSpan span;
        span.piece = static_cast<int>(piece);
        span.pieceOffset = pieceOffset;
        span.length = static_cast<int>(take);
        out.push_back(span);
        g += take;
    }
    return !out.empty();
}

bool verifyPiece(const TorrentInfo& info, int pieceIndex, const std::string& data) {
    if (pieceIndex < 0 || pieceIndex >= info.pieceCount()) return false;
    if (static_cast<long long>(data.size()) !=
        static_cast<long long>(pieceLengthAt(info, pieceIndex))) {
        return false;
    }
    return sha1Bytes(data) == info.pieceHashes[static_cast<size_t>(pieceIndex)];
}

std::vector<int> planStreamPieces(const TorrentInfo& info,
                                  int fileIndex,
                                  const std::vector<long long>& cursors,
                                  long long readAheadBytes,
                                  long long tailBytes,
                                  bool prefetchHead,
                                  bool prefetchTail) {
    std::vector<int> out;
    if (!validFileIndex(info, fileIndex) || info.pieceLength <= 0) return out;
    const TorrentInfo::File& f = info.files[static_cast<size_t>(fileIndex)];
    if (f.length <= 0 || f.offset < 0) return out;
    const long long fp = filePieceStart(info, fileIndex);
    const long long lp = filePieceEnd(info, fileIndex);
    if (fp < 0 || lp <= fp) return out;
    const int firstPiece = static_cast<int>(fp);
    const int lastPiece = static_cast<int>(lp);
    const long long pieceLen = info.pieceLength;

    auto pieceAt = [&](long long cursor) {
        if (cursor < 0) cursor = 0;
        if (cursor >= f.length) cursor = f.length - 1;
        long long p = (f.offset + cursor) / pieceLen;
        if (p < firstPiece) p = firstPiece;
        if (p >= lastPiece) p = lastPiece - 1;
        return static_cast<int>(p);
    };

    std::vector<long long> cur = cursors;
    if (cur.empty()) cur.push_back(0);
    for (long long& c : cur) {
        if (c < 0) c = 0;
        if (c >= f.length) c = f.length - 1;
    }
    std::sort(cur.begin(), cur.end());
    cur.erase(std::unique(cur.begin(), cur.end()), cur.end());

    std::set<int> seen;
    auto add = [&](int p) {
        if (p < firstPiece || p >= lastPiece) return;
        if (seen.insert(p).second) out.push_back(p);
    };

    // 1. The piece each reader waits on right now.
    for (long long c : cur) add(pieceAt(c));
    // 2. The first piece holds the container header (EBML/Matroska, MP4 moov).
    if (prefetchHead) add(firstPiece);
    // 3. The last pieces hold the seek index (Matroska cues / MP4 moov at the
    //    end), which mpv/FFmpeg reads as soon as it opens the file.
    if (prefetchTail) {
        int tailCount = 1;
        if (tailBytes > 0) {
            const long long n = (tailBytes + pieceLen - 1) / pieceLen;
            tailCount = n > 1 ? static_cast<int>(std::min<long long>(n, 64)) : 1;
        }
        if (tailCount > lastPiece - firstPiece) tailCount = lastPiece - firstPiece;
        for (int i = 0; i < tailCount; ++i) add(lastPiece - 1 - i);
    }
    // 4. Read-ahead behind each reader (none when readAheadBytes is 0).
    int ahead = 1;
    if (readAheadBytes > 0) {
        const long long n = (readAheadBytes + pieceLen - 1) / pieceLen + 1;
        ahead = n > 64 ? 64 : (n < 3 ? 3 : static_cast<int>(n));
    }
    for (long long c : cur) {
        const int p0 = pieceAt(c);
        for (int j = 1; j < ahead; ++j) add(p0 + j);
    }
    return out;
}

// ---------------------------------------------------------------------------
// Trackers
// ---------------------------------------------------------------------------

std::vector<std::pair<std::string, int>> parseCompactPeers(const std::string& bytes6) {
    std::vector<std::pair<std::string, int>> out;
    for (size_t i = 0; i + 6 <= bytes6.size(); i += 6) {
        const unsigned char* b = reinterpret_cast<const unsigned char*>(bytes6.data() + i);
        const int port = (static_cast<int>(b[4]) << 8) | static_cast<int>(b[5]);
        if (port <= 0) continue;
        if (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0) continue;
        const std::string ip = std::to_string(b[0]) + "." + std::to_string(b[1]) + "." +
                               std::to_string(b[2]) + "." + std::to_string(b[3]);
        out.emplace_back(ip, port);
    }
    return out;
}

bool bitfieldHasPiece(const std::string& bitfield, int piece) {
    if (piece < 0) return false;
    const size_t byte = static_cast<size_t>(piece) / 8;
    if (byte >= bitfield.size()) return false;
    return (static_cast<unsigned char>(bitfield[byte]) & (0x80u >> (piece % 8))) != 0;
}

bool bitfieldHasAll(const std::string& bitfield, int pieceCount) {
    if (pieceCount <= 0) return false;
    if (bitfield.size() < static_cast<size_t>(pieceCount + 7) / 8) return false;
    for (int i = 0; i < pieceCount; ++i) {
        if (!bitfieldHasPiece(bitfield, i)) return false;
    }
    return true;
}

AnnounceResult parseTrackerResponse(const std::string& body) {
    AnnounceResult res;
    BValue root;
    if (!bdecode(body, root) || root.type != BValue::Type::Dict) {
        res.error = "bad tracker response";
        return res;
    }
    std::string failure;
    if (stringField(root, "failure reason", failure)) {
        res.error = failure.empty() ? "tracker refused" : failure;
        return res;
    }

    long long interval = 1800;
    if (intField(root, "interval", interval)) {
        if (interval < 60) interval = 60;
        if (interval > 86400) interval = 86400;
        res.intervalSec = static_cast<int>(interval);
    }
    long long complete = 0, incomplete = 0;
    if (intField(root, "complete", complete) && complete >= 0) res.seeders = complete;
    if (intField(root, "incomplete", incomplete) && incomplete >= 0) res.leechers = incomplete;

    const BValue* peers = root.get("peers");
    if (peers) {
        if (peers->type == BValue::Type::String) {
            res.peers = parseCompactPeers(peers->s);
        } else if (peers->type == BValue::Type::List) {
            for (const BValue& pv : peers->list) {
                if (pv.type != BValue::Type::Dict) continue;
                std::string ip;
                long long port = 0;
                if (!stringField(pv, "ip", ip) || ip.empty()) continue;
                if (!intField(pv, "port", port) || port <= 0 || port > 65535) continue;
                res.peers.emplace_back(ip, static_cast<int>(port));
            }
        }
    }
    res.ok = true;
    return res;
}

std::string buildAnnounceUrl(const std::string& trackerUrl,
                             const std::string& infoHashHex,
                             const std::string& peerId,
                             int port,
                             long long left,
                             const std::string& event,
                             int numwant) {
    const std::string base = strutil::trim(trackerUrl);
    if (base.empty()) return "";

    std::string rawHash;
    if (!hexToBytes(infoHashHex, rawHash) || rawHash.size() != 20) {
        rawHash = strutil::toLower(infoHashHex);
    }
    if (left < 0) left = 0;
    if (port <= 0 || port > 65535) port = 6881;

    std::string url = base;
    const char sep = base.find('?') == std::string::npos ? '?' : '&';
    url += sep;
    url += "info_hash=" + percentEncodeBytes(rawHash);
    url += "&peer_id=" + strutil::urlEncode(peerId);
    url += "&port=" + std::to_string(port);
    if (numwant < 1) numwant = 1;
    if (numwant > 200) numwant = 200;
    url += "&uploaded=0&downloaded=0&left=" + std::to_string(left);
    url += "&compact=1&numwant=" + std::to_string(numwant);
    url += "&supportcrypto=1";  // tell the tracker we can do MSE/PE
    if (!event.empty()) url += "&event=" + event;
    return url;
}

UdpTrackerAddress parseUdpTrackerUrl(const std::string& url) {
    UdpTrackerAddress out;
    const std::string t = strutil::trim(url);
    if (t.size() < 7 || strutil::toLower(t.substr(0, 6)) != "udp://") return out;
    std::string rest = t.substr(6);
    const size_t slash = rest.find_first_of("/?#");
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    if (authority.empty() || authority.find('[') != std::string::npos) return out;
    int port = 80;
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        const std::string p = authority.substr(colon + 1);
        if (p.empty() || p.size() > 5) return out;
        long long v = 0;
        for (char c : p) {
            if (c < '0' || c > '9') return out;
            v = v * 10 + (c - '0');
        }
        if (v <= 0 || v > 65535) return out;
        port = static_cast<int>(v);
        authority = authority.substr(0, colon);
    }
    if (authority.empty()) return out;
    out.host = strutil::toLower(authority);
    out.port = port;
    out.ok = true;
    return out;
}

std::string buildUdpConnectRequest(unsigned int transactionId) {
    std::string out;
    out.reserve(16);
    appendBe64(out, 0x41727101980ULL);  // BEP 15 protocol magic
    appendBe32(out, 0);                 // action 0 = connect
    appendBe32(out, transactionId);
    return out;
}

bool parseUdpConnectResponse(const std::string& data,
                             unsigned int transactionId,
                             unsigned long long& connectionIdOut) {
    if (data.size() < 16) return false;
    const uint32_t action = readBe32(data.data());
    const uint32_t tx = readBe32(data.data() + 4);
    if (action != 0 || tx != transactionId) return false;
    connectionIdOut = static_cast<unsigned long long>(readBe64(data.data() + 8));
    return true;
}

std::string buildUdpAnnounceRequest(unsigned long long connectionId,
                                    unsigned int transactionId,
                                    const std::string& infoHashHex,
                                    const std::string& peerId,
                                    long long left,
                                    int event,
                                    int port,
                                    int numwant,
                                    unsigned int key) {
    std::string rawHash;
    if (!hexToBytes(infoHashHex, rawHash) || rawHash.size() != 20) rawHash.assign(20, '\0');
    std::string pid = peerId.substr(0, 20);
    pid.resize(20, '\0');
    if (left < 0) left = 0;
    if (event < kUdpEventNone || event > kUdpEventStopped) event = kUdpEventNone;
    if (port <= 0 || port > 65535) port = 6881;
    if (numwant < -1) numwant = -1;
    if (numwant > 200) numwant = 200;

    std::string out;
    out.reserve(98);
    appendBe64(out, static_cast<uint64_t>(connectionId));
    appendBe32(out, 1);  // action 1 = announce
    appendBe32(out, transactionId);
    out += rawHash;
    out += pid;
    appendBe64(out, 0);                            // downloaded bytes
    appendBe64(out, static_cast<uint64_t>(left));  // bytes left
    appendBe64(out, 0);                            // uploaded bytes
    appendBe32(out, static_cast<uint32_t>(event));
    appendBe32(out, 0);  // IP address 0: the tracker uses the source address
    appendBe32(out, key);
    appendBe32(out, static_cast<uint32_t>(numwant));
    out.push_back(static_cast<char>((port >> 8) & 0xFF));
    out.push_back(static_cast<char>(port & 0xFF));
    return out;
}

AnnounceResult parseUdpTrackerResponse(const std::string& data, unsigned int transactionId) {
    AnnounceResult res;
    if (data.size() < 8) {
        res.error = "short udp tracker response";
        return res;
    }
    const uint32_t action = readBe32(data.data());
    const uint32_t tx = readBe32(data.data() + 4);
    if (tx != transactionId) {
        res.error = "udp tracker transaction mismatch";
        return res;
    }
    if (action == 3) {
        res.error = data.size() > 8 ? data.substr(8) : std::string("tracker error");
        return res;
    }
    if (action != 1 || data.size() < 20) {
        res.error = "bad udp tracker response";
        return res;
    }
    long long interval = readBe32(data.data() + 8);
    if (interval < 60) interval = 60;
    if (interval > 86400) interval = 86400;
    res.intervalSec = static_cast<int>(interval);
    res.leechers = static_cast<long long>(readBe32(data.data() + 12));
    res.seeders = static_cast<long long>(readBe32(data.data() + 16));
    res.peers = parseCompactPeers(data.substr(20));
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------------------
// HTTP Range helpers
// ---------------------------------------------------------------------------

ByteRange parseHttpRange(const std::string& headerValue, long long totalSize) {
    ByteRange r;
    if (totalSize <= 0) return r;
    const std::string v = strutil::trim(headerValue);
    if (v.size() < 6 || strutil::toLower(v.substr(0, 6)) != "bytes=") return r;
    std::string spec = v.substr(6);
    const size_t comma = spec.find(',');
    if (comma != std::string::npos) spec = spec.substr(0, comma);  // first range only
    spec = strutil::trim(spec);
    const size_t dash = spec.find('-');
    if (dash == std::string::npos) return r;

    const std::string a = strutil::trim(spec.substr(0, dash));
    const std::string b = strutil::trim(spec.substr(dash + 1));

    if (a.empty()) {
        long long suffix = 0;
        if (!parseStrictUInt(b, suffix) || suffix <= 0) return r;
        r.start = suffix >= totalSize ? 0 : totalSize - suffix;
        r.end = totalSize - 1;
        r.valid = true;
        return r;
    }

    long long start = 0;
    if (!parseStrictUInt(a, start) || start >= totalSize) return r;
    long long end = totalSize - 1;
    if (!b.empty()) {
        if (!parseStrictUInt(b, end) || end < start) return r;
        if (end >= totalSize) end = totalSize - 1;
    }
    r.start = start;
    r.end = end;
    r.valid = true;
    return r;
}

std::string buildHttpRangeResponseHeaders(long long start,
                                          long long end,
                                          long long totalSize,
                                          const std::string& contentType,
                                          bool keepAlive) {
    const long long len = end >= start ? (end - start + 1) : 0;
    std::string h = "HTTP/1.1 206 Partial Content\r\n";
    h += "Content-Type: " + contentType + "\r\n";
    h += "Accept-Ranges: bytes\r\n";
    h += "Content-Range: bytes " + std::to_string(start) + "-" + std::to_string(end) + "/" +
         std::to_string(totalSize) + "\r\n";
    h += "Content-Length: " + std::to_string(len) + "\r\n";
    h += std::string("Connection: ") + (keepAlive ? "keep-alive" : "close") + "\r\n\r\n";
    return h;
}

std::string buildHttpFullResponseHeaders(long long totalSize,
                                         const std::string& contentType,
                                         bool keepAlive) {
    std::string h = "HTTP/1.1 200 OK\r\n";
    h += "Content-Type: " + contentType + "\r\n";
    h += "Accept-Ranges: bytes\r\n";
    h += "Content-Length: " + std::to_string(totalSize > 0 ? totalSize : 0) + "\r\n";
    h += std::string("Connection: ") + (keepAlive ? "keep-alive" : "close") + "\r\n\r\n";
    return h;
}

std::string buildHttpErrorResponse(int code, const std::string& reason, const std::string& body) {
    std::string h = "HTTP/1.1 " + std::to_string(code) + " " + reason + "\r\n";
    h += "Content-Type: text/plain\r\n";
    h += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    h += "Connection: close\r\n\r\n";
    h += body;
    return h;
}

std::string guessVideoContentType(const std::string& path) {
    std::string p = strutil::toLower(path);
    const size_t cut = p.find_first_of("?#");
    if (cut != std::string::npos) p = p.substr(0, cut);
    if (strutil::endsWith(p, ".mp4") || strutil::endsWith(p, ".m4v")) return "video/mp4";
    if (strutil::endsWith(p, ".webm")) return "video/webm";
    if (strutil::endsWith(p, ".mkv")) return "video/x-matroska";
    if (strutil::endsWith(p, ".mov")) return "video/quicktime";
    if (strutil::endsWith(p, ".avi")) return "video/x-msvideo";
    if (strutil::endsWith(p, ".ts") || strutil::endsWith(p, ".m2ts") || strutil::endsWith(p, ".mts")) {
        return "video/mp2t";
    }
    if (strutil::endsWith(p, ".mpg") || strutil::endsWith(p, ".mpeg")) return "video/mpeg";
    if (strutil::endsWith(p, ".vob")) return "video/dvd";
    if (strutil::endsWith(p, ".flv")) return "video/x-flv";
    if (strutil::endsWith(p, ".wmv") || strutil::endsWith(p, ".asf")) return "video/x-ms-wmv";
    if (strutil::endsWith(p, ".ogv")) return "video/ogg";
    if (strutil::endsWith(p, ".3gp")) return "video/3gpp";
    if (strutil::endsWith(p, ".rmvb")) return "application/vnd.rn-realmedia-vbr";
    if (strutil::endsWith(p, ".divx")) return "video/divx";
    if (strutil::endsWith(p, ".f4v")) return "video/mp4";
    return "application/octet-stream";
}

// ---------------------------------------------------------------------------
// BEP 9 / BEP 10
// ---------------------------------------------------------------------------

std::string buildExtHandshake(int utMetadataId, int metadataSize) {
    BValue d = BValue::makeDict();
    BValue m = BValue::makeDict();
    m.dict["ut_metadata"] = BValue::makeInt(utMetadataId);
    m.dict["ut_pex"] = BValue::makeInt(2);  // BEP 11 peer exchange, our extension id
    d.dict["m"] = std::move(m);
    d.dict["e"] = BValue::makeInt(1);  // we support MSE/PE protocol encryption
    if (metadataSize >= 0) d.dict["metadata_size"] = BValue::makeInt(metadataSize);
    d.dict["p"] = BValue::makeInt(6881);
    d.dict["v"] = BValue::makeString("Vidiio");
    return bencode(d);
}

bool parseExtHandshake(const BValue& msg,
                       int& utMetadataIdOut,
                       int& metadataSizeOut,
                       bool& hasUtMetadata) {
    utMetadataIdOut = 0;
    metadataSizeOut = 0;
    hasUtMetadata = false;
    if (msg.type != BValue::Type::Dict) return false;
    if (const BValue* m = dictField(msg, "m", BValue::Type::Dict)) {
        long long id = 0;
        if (intField(*m, "ut_metadata", id) && id >= 1 && id <= 255) {
            utMetadataIdOut = static_cast<int>(id);
            hasUtMetadata = true;
        }
    }
    long long size = 0;
    if (intField(msg, "metadata_size", size) && size > 0) {
        metadataSizeOut = static_cast<int>(size > 64LL * 1024 * 1024 ? 64LL * 1024 * 1024 : size);
    }
    return true;
}

bool parseExtHandshakeBytes(const std::string& payload,
                            int& utMetadataIdOut,
                            int& metadataSizeOut,
                            bool& hasUtMetadata) {
    BValue msg;
    if (!bdecode(payload, msg)) {
        utMetadataIdOut = 0;
        metadataSizeOut = 0;
        hasUtMetadata = false;
        return false;
    }
    return parseExtHandshake(msg, utMetadataIdOut, metadataSizeOut, hasUtMetadata);
}

std::vector<std::pair<std::string, int>> parsePexAdded(const std::string& payload) {
    std::vector<std::pair<std::string, int>> out;
    BValue root;
    if (!bdecode(payload, root) || root.type != BValue::Type::Dict) return out;
    if (const BValue* added = root.get("added")) {
        if (added->type == BValue::Type::String) out = parseCompactPeers(added->s);
    }
    return out;
}

std::string buildMetadataRequest(int utMetadataId, int piece) {
    (void)utMetadataId;  // the extension id travels in the extended message header
    BValue d = BValue::makeDict();
    d.dict["msg_type"] = BValue::makeInt(0);
    d.dict["piece"] = BValue::makeInt(piece);
    return bencode(d);
}

MetadataPiece parseMetadataMessage(const std::string& payload) {
    MetadataPiece out;
    size_t pos = 0;
    BValue msg;
    if (!bdecodePrefix(payload, pos, msg) || msg.type != BValue::Type::Dict) return out;
    long long msgType = -1, piece = -1, total = 0;
    if (!intField(msg, "msg_type", msgType)) return out;
    if (!intField(msg, "piece", piece) || piece < 0) return out;
    if (intField(msg, "total_size", total) && total > 0) out.totalSize = static_cast<int>(total);
    out.msgType = static_cast<int>(msgType);
    out.piece = static_cast<int>(piece);
    if (msgType == 1 && pos <= payload.size()) out.data = payload.substr(pos);
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// Peer wire protocol
// ---------------------------------------------------------------------------

std::string buildHandshake(const TorrentInfo& info, const std::string& peerId) {
    std::string out;
    out.push_back(static_cast<char>(19));
    out += "BitTorrent protocol";
    // Reserved bytes: byte 5 bit 0x10 announces BEP 10 (extension protocol) support.
    char reserved[8] = {0, 0, 0, 0, 0, 0x10, 0, 0};
    out.append(reserved, 8);
    std::string rawHash;
    if (!hexToBytes(info.infoHash, rawHash) || rawHash.size() != 20) rawHash.assign(20, '\0');
    out += rawHash;
    std::string pid = peerId;
    pid.resize(20, '0');
    out += pid.substr(0, 20);
    return out;
}

bool parseHandshake(const std::string& buf, const std::string& expectedInfoHashHex) {
    if (buf.size() < 68) return false;
    if (buf[0] != 19) return false;
    if (buf.compare(1, 19, "BitTorrent protocol") != 0) return false;
    if (expectedInfoHashHex.empty()) return true;
    std::string raw;
    if (!hexToBytes(expectedInfoHashHex, raw) || raw.size() != 20) return false;
    return buf.compare(28, 20, raw) == 0;
}

bool handshakeSupportsExtended(const std::string& buf) {
    if (buf.size() < 26) return false;
    return (static_cast<unsigned char>(buf[25]) & 0x10) != 0;
}

std::string buildMessage(unsigned char id, const std::string& payload) {
    std::string out;
    out.reserve(5 + payload.size());
    appendBe32(out, static_cast<uint32_t>(1 + payload.size()));
    out.push_back(static_cast<char>(id));
    out += payload;
    return out;
}

std::string buildRequestMsg(int index, int begin, int length) {
    std::string payload;
    payload.reserve(12);
    appendBe32(payload, static_cast<uint32_t>(index));
    appendBe32(payload, static_cast<uint32_t>(begin));
    appendBe32(payload, static_cast<uint32_t>(length));
    return buildMessage(6, payload);
}

std::string buildInterestedMsg() {
    return buildMessage(2);
}

std::string buildUnchokeMsg() {
    return buildMessage(1);
}

std::string buildHaveMsg(int index) {
    std::string payload;
    appendBe32(payload, static_cast<uint32_t>(index));
    return buildMessage(4, payload);
}

std::string buildExtendedMsg(int extId, const std::string& payload) {
    std::string body;
    body.reserve(1 + payload.size());
    body.push_back(static_cast<char>(extId & 0xFF));
    body += payload;
    return buildMessage(20, body);
}

size_t tryParsePeerMessage(const std::string& buf, PeerMessage& out) {
    out = PeerMessage{};
    if (buf.size() < 4) return 0;
    const uint32_t len = readBe32(buf.data());
    if (len > static_cast<uint32_t>(kMaxPeerMessageLength)) {
        out.length = -1;
        out.id = -2;
        return 1;
    }
    if (len == 0) {
        out.length = 0;
        out.id = -1;
        return 4;
    }
    if (buf.size() < 4 + static_cast<size_t>(len)) return 0;
    out.length = static_cast<int>(len);
    out.id = static_cast<int>(static_cast<unsigned char>(buf[4]));
    out.payload = buf.substr(5, len - 1);
    return 4 + static_cast<size_t>(len);
}
