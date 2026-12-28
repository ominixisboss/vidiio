// Host unit tests for the portable torrent core (core/torrent.{h,cpp}).
// Built with MSVC via run_torrent_test.cmd. No sockets, no libcurl, no SDL.
#include <cstdio>
#include <string>
#include <vector>

#include "core/mse.h"
#include "core/torrent.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);          \
        }                                                                        \
    } while (0)

#define CHECK_EQ_STR(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const std::string a_ = (actual);                                         \
        const std::string e_ = (expected);                                       \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got:      [%s]\n    expected: [%s]\n", \
                        __FILE__, __LINE__, #actual, a_.c_str(), e_.c_str());    \
        }                                                                        \
    } while (0)

#define CHECK_EQ_INT(actual, expected)                                           \
    do {                                                                         \
        ++g_checks;                                                              \
        const long long a_ = (long long)(actual);                                \
        const long long e_ = (long long)(expected);                              \
        if (a_ != e_) {                                                          \
            ++g_failures;                                                        \
            std::printf("FAIL %s:%d  %s\n    got:      %lld\n    expected: %lld\n", \
                        __FILE__, __LINE__, #actual, a_, e_);                    \
        }                                                                        \
    } while (0)

// ---------------------------------------------------------------------------
// Tiny bencode builders for test fixtures (keys must be written sorted by hand)
// ---------------------------------------------------------------------------

static std::string beInt(long long v) {
    return "i" + std::to_string(v) + "e";
}

static std::string beStr(const std::string& s) {
    return std::to_string(s.size()) + ":" + s;
}

static std::string beList(const std::vector<std::string>& items) {
    std::string out = "l";
    for (const std::string& item : items) out += item;
    return out + "e";
}

static std::string singleFileInfo(const std::string& name, long long length, long long pieceLen,
                                  const std::string& pieces) {
    // keys sorted: length, name, piece length, pieces
    return "d6:length" + beInt(length) + "4:name" + beStr(name) + "12:piece length" +
           beInt(pieceLen) + "6:pieces" + beStr(pieces) + "e";
}

static std::string multiFileInfo(const std::string& name, long long pieceLen,
                                 const std::string& pieces,
                                 const std::vector<std::pair<std::string, long long>>& files) {
    std::string list = "l";
    for (const auto& f : files) {
        // keys sorted: length, path
        std::vector<std::string> parts;
        size_t start = 0;
        while (start <= f.first.size()) {
            size_t slash = f.first.find('/', start);
            if (slash == std::string::npos) {
                parts.push_back(beStr(f.first.substr(start)));
                break;
            }
            parts.push_back(beStr(f.first.substr(start, slash - start)));
            start = slash + 1;
        }
        list += "d6:length" + beInt(f.second) + "4:path" + beList(parts) + "e";
    }
    list += "e";
    // keys sorted: files, name, piece length, pieces
    return "d5:files" + list + "4:name" + beStr(name) + "12:piece length" + beInt(pieceLen) +
           "6:pieces" + beStr(pieces) + "e";
}

static std::string fakePieces(int count, unsigned seed) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        for (int j = 0; j < 20; ++j) {
            out.push_back(static_cast<char>((seed + static_cast<unsigned>(i) * 31u +
                                             static_cast<unsigned>(j) * 7u) & 0xFF));
        }
    }
    return out;
}

static std::string makeData(size_t size, unsigned seed) {
    std::string out;
    out.resize(size);
    for (size_t i = 0; i < size; ++i) {
        out[i] = static_cast<char>((seed + i * 13u + (i >> 5)) & 0xFF);
    }
    return out;
}

static std::string hashesFor(const std::string& data, long long pieceLen) {
    std::string out;
    for (size_t off = 0; off < data.size(); off += static_cast<size_t>(pieceLen)) {
        out += sha1Bytes(data.substr(off, static_cast<size_t>(pieceLen)));
    }
    return out;
}

// ---------------------------------------------------------------------------
// Bencode + SHA-1
// ---------------------------------------------------------------------------

static void testBencode() {
    BValue v;
    CHECK(bdecode("i42e", v));
    CHECK(v.type == BValue::Type::Int);
    CHECK_EQ_INT(v.i, 42);

    CHECK(bdecode("i-7e", v));
    CHECK_EQ_INT(v.i, -7);
    CHECK(bdecode("i0e", v));
    CHECK_EQ_INT(v.i, 0);

    CHECK(!bdecode("i-0e", v));
    CHECK(!bdecode("i03e", v));
    CHECK(!bdecode("ie", v));
    CHECK(!bdecode("i12x", v));
    CHECK(!bdecode("i123", v));
    CHECK(!bdecode("", v));
    CHECK(!bdecode("3:ab", v));
    CHECK(!bdecode("5:abc", v));
    CHECK(!bdecode("3:abcd", v));
    CHECK(!bdecode("i1ei2e", v));
    CHECK(!bdecode("x", v));

    CHECK(bdecode("3:abc", v));
    CHECK(v.type == BValue::Type::String);
    CHECK_EQ_STR(v.s, "abc");
    CHECK_EQ_INT(v.rawStart, 0);
    CHECK_EQ_INT(v.rawEnd, 5);

    CHECK(bdecode(std::string("4:a\0b\xff", 6), v));
    CHECK(v.type == BValue::Type::String);
    CHECK_EQ_INT(v.s.size(), 4);

    CHECK(bdecode("le", v));
    CHECK(v.type == BValue::Type::List);
    CHECK(v.list.empty());

    CHECK(bdecode("de", v));
    CHECK(v.type == BValue::Type::Dict);
    CHECK(v.dict.empty());

    CHECK(bdecode("d1:ai1e1:bl1:xee", v));
    CHECK(v.type == BValue::Type::Dict);
    CHECK(v.dict.size() == 2);
    CHECK(v.get("a") != nullptr && v.get("a")->i == 1);
    const BValue* b = v.get("b");
    CHECK(b != nullptr && b->type == BValue::Type::List && b->list.size() == 1);
    CHECK(b != nullptr && b->list[0].s == "x");

    // Prefix decoding stops after the first value and reports where it ended.
    size_t pos = 0;
    CHECK(bdecodePrefix("i7e3:xyz", pos, v));
    CHECK_EQ_INT(pos, 3);
    CHECK_EQ_INT(v.i, 7);
    CHECK(bdecodePrefix("i7e3:xyz", pos, v));
    CHECK_EQ_INT(pos, 8);
    CHECK_EQ_STR(v.s, "xyz");
    CHECK(!bdecodePrefix("i7e3:xyz", pos, v));

    // Depth guard: 40 nested lists must not blow the stack.
    std::string deep(40, 'l');
    CHECK(!bdecode(deep, v));

    // Encoding sorts dictionary keys and round-trips.
    BValue d = BValue::makeDict();
    d.dict["zeta"] = BValue::makeInt(5);
    d.dict["alpha"] = BValue::makeString("hi");
    BValue inner = BValue::makeDict();
    inner.dict["b"] = BValue::makeList();
    inner.dict["b"].list.push_back(BValue::makeInt(1));
    inner.dict["b"].list.push_back(BValue::makeString("two"));
    inner.dict["a"] = BValue::makeInt(-3);
    d.dict["mid"] = inner;
    const std::string enc = bencode(d);
    CHECK_EQ_STR(enc, "d5:alpha2:hi3:midd1:ai-3e1:bli1e3:twoee4:zetai5ee");
    BValue back;
    CHECK(bdecode(enc, back));
    CHECK_EQ_STR(bencode(back), enc);

    // SHA-1 known vectors.
    CHECK_EQ_STR(sha1Hex(""), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK_EQ_STR(sha1Hex("abc"), "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK_EQ_STR(sha1Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
                 "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    CHECK_EQ_INT(sha1Bytes("abc").size(), 20);

    // Hex helpers.
    std::string raw;
    CHECK(hexToBytes("00ffABcd", raw));
    CHECK_EQ_STR(bytesToHex(raw), "00ffabcd");
    CHECK(!hexToBytes("abc", raw));
    CHECK(!hexToBytes("zz", raw));
    CHECK_EQ_STR(base32ToHex("MFRGGZDFMZTWQ2LKNNWG23TPOBYXE43U"), "6162636465666768696a6b6c6d6e6f7071727374");
    CHECK_EQ_STR(base32ToHex("mfrggzdfmztwq2lknnwg23tpobyxe43u"), "6162636465666768696a6b6c6d6e6f7071727374");
    CHECK_EQ_STR(base32ToHex("MFRGGZDFMZTWQ2LKNNWG23TPOBYXE43"), "");  // 31 chars
    CHECK_EQ_STR(base32ToHex("MFRGGZDFMZTWQ2LKNNWG23TPOBYXE43!"), "");  // bad char
    CHECK_EQ_STR(base32ToHex(""), "");
}

// ---------------------------------------------------------------------------
// .torrent parsing
// ---------------------------------------------------------------------------

static void testTorrentFile() {
    // Single-file torrent: 40,000 bytes in 16,384-byte pieces (3 pieces).
    const std::string data = makeData(40000, 3);
    const long long pieceLen = 16384;
    const std::string pieces = hashesFor(data, pieceLen);
    const std::string info = singleFileInfo("Big Movie (2024).mp4", 40000, pieceLen, pieces);
    const std::string top = "d8:announce" + beStr("http://tracker.example/announce") +
                            "13:announce-list" +
                            beList({beList({beStr("http://t1.example/announce")}),
                                    beList({beStr("udp://t2.example:80/announce"),
                                            beStr("http://tracker.example/announce")})}) +
                            "4:info" + info + "e";

    TorrentInfo t = torrentFromTorrentBytes(top);
    CHECK(t.ok);
    CHECK_EQ_STR(t.error, "");
    CHECK(t.singleFile);
    CHECK_EQ_STR(t.name, "Big Movie (2024).mp4");
    CHECK_EQ_INT(t.pieceLength, pieceLen);
    CHECK_EQ_INT(t.totalLength, 40000);
    CHECK_EQ_INT(t.pieceCount(), 3);
    CHECK_EQ_STR(t.infoHash, sha1Hex(info));
    CHECK(t.hashVerified);
    CHECK_EQ_INT(t.files.size(), 1);
    CHECK_EQ_STR(t.files[0].path, "Big Movie (2024).mp4");
    CHECK_EQ_INT(t.files[0].offset, 0);
    CHECK_EQ_INT(t.files[0].length, 40000);
    CHECK_EQ_INT(t.videoFileIndex, 0);
    CHECK_EQ_INT(t.trackers.size(), 3);
    CHECK_EQ_STR(t.trackers[0], "http://tracker.example/announce");
    CHECK_EQ_STR(t.trackers[1], "http://t1.example/announce");
    CHECK_EQ_STR(t.trackers[2], "udp://t2.example:80/announce");

    // Re-built info dict is byte-identical to the original slice.
    CHECK_EQ_STR(sha1Hex(info), t.infoHash);

    // Broken inputs.
    CHECK(!torrentFromTorrentBytes("").ok);
    CHECK(!torrentFromTorrentBytes("garbage").ok);
    CHECK(!torrentFromTorrentBytes(top.substr(0, top.size() - 1)).ok);
    CHECK(!torrentFromTorrentBytes(top + "x").ok);

    const std::string noInfo = "d8:announce" + beStr("http://t.example/a") + "e";
    CHECK(!torrentFromTorrentBytes(noInfo).ok);

    // Wrong piece count (2 hashes for 3 pieces of data).
    const std::string badPieces = singleFileInfo("x.mp4", 40000, pieceLen,
                                                 hashesFor(data.substr(0, 32768), pieceLen));
    const std::string badTop = "d4:info" + badPieces + "e";
    TorrentInfo bad = torrentFromTorrentBytes(badTop);
    CHECK(!bad.ok);
    CHECK(!bad.error.empty());

    // Zero piece length is rejected.
    const std::string zeroLen = "d4:info" + singleFileInfo("x.mp4", 10, 0, "") + "e";
    CHECK(!torrentFromTorrentBytes(zeroLen).ok);

    // Single-file torrent with no announce still parses.
    const std::string bare = "d4:info" + info + "e";
    TorrentInfo bareInfo = torrentFromTorrentBytes(bare);
    CHECK(bareInfo.ok);
    CHECK(bareInfo.trackers.empty());
    CHECK_EQ_STR(bareInfo.infoHash, sha1Hex(info));
}

static void testMultiFileAndPicker() {
    // 32 KiB pieces: sample 30 MB, movie mkv 60 MB, movie mp4 40 MB, readme 100 bytes.
    const long long pieceLen = 32768;
    const std::vector<std::pair<std::string, long long>> files = {
        {"Sample/Movie.2024.sample.mkv", 30000000LL},
        {"Movie.2024.1080p.mkv", 60000000LL},
        {"Movie.2024.1080p.mp4", 40000000LL},
        {"readme.txt", 100},
    };
    long long total = 0;
    for (const auto& f : files) total += f.second;
    const int pieceCount = static_cast<int>((total + pieceLen - 1) / pieceLen);
    const std::string pieces = fakePieces(pieceCount, 11);
    const std::string info = multiFileInfo("Movie.2024.Pack", pieceLen, pieces, files);
    const std::string top = "d8:announce" + beStr("http://tracker.example/announce") + "4:info" + info + "e";

    TorrentInfo t = torrentFromTorrentBytes(top);
    CHECK(t.ok);
    CHECK(!t.singleFile);
    CHECK_EQ_STR(t.name, "Movie.2024.Pack");
    CHECK_EQ_INT(t.totalLength, total);
    CHECK_EQ_INT(t.files.size(), 4);
    CHECK_EQ_INT(t.pieceCount(), pieceCount);
    CHECK_EQ_STR(t.files[0].path, "Sample/Movie.2024.sample.mkv");
    CHECK_EQ_INT(t.files[0].offset, 0);
    CHECK_EQ_STR(t.files[1].path, "Movie.2024.1080p.mkv");
    CHECK_EQ_INT(t.files[1].offset, 30000000);
    CHECK_EQ_STR(t.files[2].path, "Movie.2024.1080p.mp4");
    CHECK_EQ_INT(t.files[2].offset, 90000000);
    CHECK_EQ_STR(t.files[3].path, "readme.txt");
    CHECK_EQ_INT(t.files[3].offset, 130000000);
    CHECK_EQ_INT(t.videoFileIndex, 2);  // mp4 at 40 MB >= 60% of the 60 MB mkv

    // Picker rules.
    auto mk = [](const std::string& p, long long len) {
        TorrentInfo::File f;
        f.path = p;
        f.length = len;
        return f;
    };
    CHECK_EQ_INT(pickVideoFile({}), -1);
    // Only an mkv barely larger than an mp4: the mp4 wins at >= 60%.
    std::vector<TorrentInfo::File> a = {mk("film.mkv", 10000000), mk("film.mp4", 6000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    a = {mk("film.mkv", 10000000), mk("film.mp4", 5999999)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    // Junk files lose even when bigger.
    a = {mk("Film.2024.Trailer.mp4", 50000000), mk("Film.2024.mkv", 40000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    a = {mk("Movie.sample.mkv", 90000000), mk("Movie.webm", 3000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    // Extras / featurettes / bonus / interview names count as junk.
    a = {mk("Movie featurette.mp4", 8000000), mk("Movie.mkv", 3000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    a = {mk("Movie.bonus.mp4", 8000000), mk("Movie.mkv", 3000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    a = {mk("Movie.interview.mp4", 8000000), mk("Movie.mkv", 3000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    a = {mk("behind the scenes.mp4", 8000000), mk("Movie.mkv", 3000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    // Tiny video files are skipped while a big one exists.
    a = {mk("intros/intro.mp4", 500000), mk("main movie.mkv", 10000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    // Only junk video: the largest junk video is still better than nothing.
    a = {mk("Movie.sample.mkv", 9000000), mk("Movie.trailer.mkv", 3000000)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    // No video files at all: largest file.
    a = {mk("disc1.bin", 80000000), mk("disc2.bin", 90000000)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    // AV1/HEVC mkv beats a smaller webm below 60%.
    a = {mk("Show.S01E01.mkv", 2000000000LL), mk("Show.S01E01.webm", 1000000000LL)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    // Case-insensitive extension.
    a = {mk("MOVIE.MKV", 5000000), mk("other.txt", 9)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    // Files over 4 GB are skipped in favour of a file that fits the Switch stream limit.
    a = {mk("Movie.2160p.mkv", 5LL * 1024 * 1024 * 1024), mk("Movie.1080p.mkv", 3LL * 1024 * 1024 * 1024)};
    CHECK_EQ_INT(pickVideoFile(a), 1);
    a = {mk("Movie.remux.mkv", 8LL * 1024 * 1024 * 1024)};
    CHECK_EQ_INT(pickVideoFile(a), -1);
    // More container types count as video (MPEG-TS/M2TS, FLV, MPG, RMVB...).
    a = {mk("Show.S01E01.m2ts", 4000000000LL), mk("Show.S01E01.nfo", 5000)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    a = {mk("clip.flv", 90000000), mk("clip.mpg", 30000000)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    a = {mk("Movie.rmvb", 80000000), mk("Movie.srt", 900)};
    CHECK_EQ_INT(pickVideoFile(a), 0);
    a = {mk("Disc.vob", 80000000), mk("Disc.asf", 70000000)};
    CHECK_EQ_INT(pickVideoFile(a), 0);

    // Mapping: selected file is #2 (mp4, offset 90,000,000, length 40,000,000).
    long long start = filePieceStart(t, 2);
    long long end = filePieceEnd(t, 2);
    CHECK_EQ_INT(start, 90000000LL / 32768);  // 2746
    CHECK_EQ_INT(start, 2746);
    CHECK_EQ_INT(end, (90000000LL + 40000000LL - 1) / 32768 + 1);
    CHECK_EQ_INT(end, 3968);
    // Piece 2745 ends before the file; piece 2746 contains the first 15,488 bytes only.
    CHECK(!fileOverlapsPiece(t, 2, 2745));
    CHECK(fileOverlapsPiece(t, 2, 2746));
    CHECK_EQ_INT(pieceFileOffset(t, 2746, 2), 0);
    // 2746 * 32768 = 89,980,928, so the file starts 19,072 bytes into piece 2746.
    const long long piece2746Start = 2746LL * 32768;
    CHECK_EQ_INT(piece2746Start, 89980928);
    CHECK_EQ_INT(piece2746Start + 32768 - 90000000LL, 13696);
    CHECK_EQ_INT(pieceFileOffset(t, 2747, 2), 32768LL - (90000000LL - piece2746Start));
    CHECK_EQ_INT(pieceFileOffset(t, 2747, 2), 32768 - 19072);
    CHECK_EQ_INT(pieceFileOffset(t, 2747, 2), 13696);
    CHECK(!fileOverlapsPiece(t, 2, static_cast<int>(end)));
    CHECK_EQ_INT(pieceFileOffset(t, 2, static_cast<int>(end)), -1);
    CHECK_EQ_INT(pieceFileOffset(t, 2, -1), -1);
    CHECK_EQ_INT(filePieceStart(t, 9), -1);
    CHECK_EQ_INT(filePieceEnd(t, -1), -1);

    // Piece lengths.
    CHECK_EQ_INT(pieceLengthAt(t, 0), 32768);
    CHECK_EQ_INT(pieceLengthAt(t, pieceCount - 1), total - (pieceCount - 1LL) * 32768);
    CHECK_EQ_INT(pieceLengthAt(t, -1), 0);
    CHECK_EQ_INT(pieceLengthAt(t, pieceCount), 0);

    // Range mapping across a piece boundary: 40,000 bytes from the file start.
    std::vector<PieceSpan> spans;
    CHECK(mapFileRangeToPieces(t, 2, 0, 40000, spans));
    CHECK_EQ_INT(spans.size(), 2);
    CHECK_EQ_INT(spans[0].piece, 2746);
    CHECK_EQ_INT(spans[0].pieceOffset, 19072);
    CHECK_EQ_INT(spans[0].length, 13696);
    CHECK_EQ_INT(spans[1].piece, 2747);
    CHECK_EQ_INT(spans[1].pieceOffset, 0);
    CHECK_EQ_INT(spans[1].length, 40000 - 13696);
    CHECK_EQ_INT(spans[0].length + spans[1].length, 40000);

    // Range is clamped to the end of the file.
    CHECK(mapFileRangeToPieces(t, 2, 39999000, 5000, spans));
    CHECK_EQ_INT(spans.back().piece, end - 1);
    CHECK_EQ_INT(spans.back().length, 1000);
    // Bad inputs.
    CHECK(!mapFileRangeToPieces(t, 2, 40000000, 10, spans));
    CHECK(!mapFileRangeToPieces(t, 2, -1, 10, spans));
    CHECK(!mapFileRangeToPieces(t, 2, 0, 0, spans));
    CHECK(!mapFileRangeToPieces(t, 7, 0, 10, spans));
    CHECK(spans.empty());

    // Single-piece spanning multiple files: 2 files x 5 bytes with 8-byte pieces.
    const std::string twoData = "abcdefghij";
    const std::string twoInfo = multiFileInfo("pair", 8, hashesFor(twoData, 8),
                                              {{"a.bin", 5}, {"b.mp4", 5}});
    TorrentInfo two = torrentFromTorrentBytes("d4:info" + twoInfo + "e");
    CHECK(two.ok);
    CHECK_EQ_INT(two.pieceCount(), 2);
    CHECK_EQ_INT(two.videoFileIndex, 1);
    CHECK_EQ_INT(filePieceStart(two, 1), 0);
    CHECK_EQ_INT(filePieceEnd(two, 1), 2);
    CHECK(fileOverlapsPiece(two, 1, 0));
    CHECK_EQ_INT(pieceFileOffset(two, 0, 1), 0);
    CHECK_EQ_INT(pieceFileOffset(two, 1, 1), 3);
    CHECK(mapFileRangeToPieces(two, 1, 0, 5, spans));
    CHECK_EQ_INT(spans.size(), 2);
    CHECK_EQ_INT(spans[0].piece, 0);
    CHECK_EQ_INT(spans[0].pieceOffset, 5);
    CHECK_EQ_INT(spans[0].length, 3);
    CHECK_EQ_INT(spans[1].piece, 1);
    CHECK_EQ_INT(spans[1].pieceOffset, 0);
    CHECK_EQ_INT(spans[1].length, 2);

    // verifyPiece checks SHA-1 and length.
    CHECK(verifyPiece(two, 0, "abcdefgh"));
    CHECK(verifyPiece(two, 1, "ij"));
    CHECK(!verifyPiece(two, 1, "ik"));
    CHECK(!verifyPiece(two, 1, "ij "));
    CHECK(!verifyPiece(two, 2, "ij"));
    CHECK(!verifyPiece(two, -1, ""));
}

// ---------------------------------------------------------------------------
// Magnet + metadata
// ---------------------------------------------------------------------------

static void testMagnetAndMetadata() {
    TorrentInfo m = torrentFromMagnet(
        "magnet:?xt=urn:btih:0123456789ABCDEF0123456789ABCDEF01234567"
        "&dn=My%20Movie%2B1%20Part+2&tr=http%3A%2F%2Fa.example%2Fannounce"
        "&tr=udp%3A%2F%2Fb.example%3A80&tr=http%3A%2F%2Fa.example%2Fannounce#frag");
    CHECK(m.ok);
    CHECK_EQ_STR(m.infoHash, "0123456789abcdef0123456789abcdef01234567");
    CHECK_EQ_STR(m.name, "My Movie+1 Part 2");
    CHECK_EQ_INT(m.trackers.size(), 2);
    CHECK_EQ_STR(m.trackers[0], "http://a.example/announce");
    CHECK_EQ_STR(m.trackers[1], "udp://b.example:80");
    CHECK_EQ_INT(m.pieceCount(), 0);
    CHECK_EQ_INT(m.pieceLength, 0);

    std::string nameOut = "x";
    std::vector<std::string> trOut;
    TorrentInfo m2 = torrentFromMagnet(
        "magnet:?tr=http%3A%2F%2Ft.example%2Fannounce&xt=urn%3Abtih%3A"
        "0123456789abcdef0123456789abcdef01234567&dn=Lower",
        &nameOut, &trOut);
    CHECK(m2.ok);
    CHECK_EQ_STR(m2.infoHash, "0123456789abcdef0123456789abcdef01234567");
    CHECK_EQ_STR(nameOut, "Lower");
    CHECK_EQ_INT(trOut.size(), 1);
    CHECK_EQ_STR(trOut[0], "http://t.example/announce");

    // Base32 infohash magnets.
    const std::string b32 = "MFRGGZDFMZTWQ2LKNNWG23TPOBYXE43U";
    TorrentInfo m3 = torrentFromMagnet("magnet:?xt=urn:btih:" + b32);
    CHECK(m3.ok);
    CHECK_EQ_STR(m3.infoHash, "6162636465666768696a6b6c6d6e6f7071727374");
    CHECK_EQ_STR(m3.name, "");

    // Invalid magnets.
    TorrentInfo bad = torrentFromMagnet("http://example.com/a.torrent");
    CHECK(!bad.ok);
    CHECK(!bad.error.empty());
    CHECK(!torrentFromMagnet("magnet:?").ok);
    CHECK(!torrentFromMagnet("magnet:?dn=NoHash").ok);
    CHECK(!torrentFromMagnet("magnet:?xt=urn:btih:1234").ok);
    CHECK(!torrentFromMagnet("magnet:?xt=urn:btih:zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz").ok);
    CHECK(!torrentFromMagnet("magnet:?xt=urn:btih:0123456789abcdef0123456789abcdef0123456").ok);

    // applyMetadata: matching hash.
    const std::string data = makeData(40000, 9);
    const std::string info = singleFileInfo("Anime Episode 01.mp4", 40000, 16384,
                                            hashesFor(data, 16384));
    const std::string hash = sha1Hex(info);
    TorrentInfo target = torrentFromMagnet("magnet:?xt=urn:btih:" + hash +
                                           "&dn=Magnet%20Name&tr=http%3A%2F%2Fm.example%2Fa");
    CHECK(target.ok);
    CHECK(applyMetadata(target, info));
    CHECK(target.ok);
    CHECK(target.hashVerified);
    CHECK_EQ_STR(target.infoHash, hash);
    CHECK_EQ_STR(target.name, "Anime Episode 01.mp4");
    CHECK_EQ_INT(target.pieceCount(), 3);
    CHECK_EQ_INT(target.totalLength, 40000);
    CHECK_EQ_INT(target.files.size(), 1);
    CHECK(target.singleFile);
    CHECK_EQ_INT(target.videoFileIndex, 0);
    CHECK_EQ_INT(target.trackers.size(), 1);
    CHECK_EQ_STR(target.trackers[0], "http://m.example/a");

    // applyMetadata: mismatching hash keeps the original hash and flags it.
    TorrentInfo wrong = torrentFromMagnet(
        "magnet:?xt=urn:btih:0000000000000000000000000000000000000000");
    CHECK(applyMetadata(wrong, info));
    CHECK(!wrong.hashVerified);
    CHECK_EQ_STR(wrong.infoHash, "0000000000000000000000000000000000000000");
    CHECK_EQ_INT(wrong.pieceCount(), 3);
    CHECK_EQ_INT(wrong.totalLength, 40000);
    CHECK(wrong.ok);

    // applyMetadata on an info with no hash fills it in.
    TorrentInfo empty;
    CHECK(applyMetadata(empty, info));
    CHECK(empty.hashVerified);
    CHECK_EQ_STR(empty.infoHash, hash);

    // Long display name is kept when the metadata name is present.
    // Bad metadata.
    TorrentInfo keep;
    CHECK(!applyMetadata(keep, "not bencoded"));
    CHECK(!keep.ok);
    CHECK(!keep.error.empty());
    CHECK(!applyMetadata(keep, "li1ee"));
    CHECK(!applyMetadata(keep, singleFileInfo("x.mp4", 40000, 16384, fakePieces(2, 1))));
}

// ---------------------------------------------------------------------------
// Tracker helpers
// ---------------------------------------------------------------------------

static void testTrackers() {
    std::string compact;
    compact.push_back(1); compact.push_back(2); compact.push_back(3); compact.push_back(4);
    compact.push_back(static_cast<char>(0x1A)); compact.push_back(static_cast<char>(0xE1));  // 6881
    compact.push_back(static_cast<char>(192)); compact.push_back(static_cast<char>(168));
    compact.push_back(1); compact.push_back(9);
    compact.push_back(0); compact.push_back(80);  // 80
    compact.push_back(5); compact.push_back(6); compact.push_back(7); compact.push_back(8);
    compact.push_back(0); compact.push_back(0);  // port 0 -> skipped
    compact += "xyz";  // trailing partial entry ignored

    auto peers = parseCompactPeers(compact);
    CHECK_EQ_INT(peers.size(), 2);
    CHECK_EQ_STR(peers[0].first, "1.2.3.4");
    CHECK_EQ_INT(peers[0].second, 6881);
    CHECK_EQ_STR(peers[1].first, "192.168.1.9");
    CHECK_EQ_INT(peers[1].second, 80);
    CHECK(parseCompactPeers("").empty());
    CHECK(parseCompactPeers("12345").empty());

    // Compact response: keys sorted (complete, incomplete, interval, peers).
    const std::string body = "d8:completei5e10:incompletei3e8:intervali900e5:peers" +
                             beStr(compact.substr(0, 6)) + "e";
    AnnounceResult ar = parseTrackerResponse(body);
    CHECK(ar.ok);
    CHECK_EQ_INT(ar.seeders, 5);
    CHECK_EQ_INT(ar.leechers, 3);
    CHECK_EQ_INT(ar.intervalSec, 900);
    CHECK_EQ_INT(ar.peers.size(), 1);
    CHECK_EQ_STR(ar.peers[0].first, "1.2.3.4");
    CHECK_EQ_INT(ar.peers[0].second, 6881);

    // Interval is clamped.
    CHECK_EQ_INT(parseTrackerResponse("d8:intervali5ee").intervalSec, 60);
    CHECK_EQ_INT(parseTrackerResponse("d8:intervali9999999ee").intervalSec, 86400);
    CHECK_EQ_INT(parseTrackerResponse("de").intervalSec, 1800);
    CHECK(parseTrackerResponse("de").ok);

    // Dictionary peers: keys sorted (ip, port).
    const std::string dictBody = "d5:peersl" +
                                 std::string("d2:ip9:127.0.0.14:porti6881ee") +
                                 std::string("d2:ip8:10.0.0.54:porti99ee") +
                                 std::string("d2:ip0:4:porti1234ee") + "ee";
    AnnounceResult dr = parseTrackerResponse(dictBody);
    CHECK(dr.ok);
    CHECK_EQ_INT(dr.peers.size(), 2);
    if (dr.peers.size() == 2) {
        CHECK_EQ_STR(dr.peers[0].first, "127.0.0.1");
        CHECK_EQ_INT(dr.peers[0].second, 6881);
        CHECK_EQ_STR(dr.peers[1].first, "10.0.0.5");
        CHECK_EQ_INT(dr.peers[1].second, 99);
    }

    // Failure reason.
    const std::string failBody = "d14:failure reason12:unregistered" + std::string("e");
    AnnounceResult fr = parseTrackerResponse(failBody);
    CHECK(!fr.ok);
    CHECK_EQ_STR(fr.error, "unregistered");
    CHECK(fr.peers.empty());

    // Garbage.
    AnnounceResult gr = parseTrackerResponse("not bencode");
    CHECK(!gr.ok);
    CHECK(!gr.error.empty());
    CHECK(!parseTrackerResponse("").ok);

    // Announce URL.
    const std::string hashHex = "0123456789abcdef0123456789abcdef01234567";
    const std::string peerId = "-VD0001-abcdefghijkl";
    const std::string url = buildAnnounceUrl("http://t.example/announce", hashHex, peerId, 18765, 5000);
    CHECK(url.find("http://t.example/announce?info_hash=") == 0);
    CHECK(url.find("info_hash=%01%23%45%67%89%AB%CD%EF") != std::string::npos);
    CHECK(url.find("&peer_id=-VD0001-abcdefghijkl") != std::string::npos);
    CHECK(url.find("&port=18765") != std::string::npos);
    CHECK(url.find("&uploaded=0&downloaded=0&left=5000") != std::string::npos);
    CHECK(url.find("&compact=1&numwant=50&supportcrypto=1&event=started") != std::string::npos);
    CHECK(url.find(' ') == std::string::npos);

    // Regular announces have no event key and can ask for more peers.
    const std::string urlAgain = buildAnnounceUrl("http://t.example/announce", hashHex, peerId,
                                                  18765, 5000, "", 100);
    CHECK(urlAgain.find("&compact=1&numwant=100") != std::string::npos);
    CHECK(urlAgain.find("&supportcrypto=1") != std::string::npos);
    CHECK(urlAgain.find("event=") == std::string::npos);

    // Existing query string is kept, negative left becomes 0, bad port falls back to 6881.
    const std::string url2 = buildAnnounceUrl(" https://t.example/announce?passkey=abc ",
                                              hashHex, peerId, 0, -5);
    CHECK(url2.find("https://t.example/announce?passkey=abc&info_hash=%01%23") == 0);
    CHECK(url2.find("&port=6881&") != std::string::npos);
    CHECK(url2.find("&left=0&") != std::string::npos);
    CHECK_EQ_STR(buildAnnounceUrl("", hashHex, peerId, 1, 1), "");
}

static std::string hexBytes(const std::string& hex) {
    auto val = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    std::string out;
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<char>((val(hex[i]) << 4) | val(hex[i + 1])));
    }
    return out;
}

static void testUdpTracker() {
    std::printf("[test] udp tracker (BEP 15)\n");
    // Tracker URL parsing: udp://host:port/path, default port 80.
    UdpTrackerAddress a = parseUdpTrackerUrl("udp://tracker.opentrackr.org:1337/announce");
    CHECK(a.ok);
    CHECK_EQ_STR(a.host, "tracker.opentrackr.org");
    CHECK_EQ_INT(a.port, 1337);
    a = parseUdpTrackerUrl(" UDP://Open.Stealth.si/announce ");
    CHECK(a.ok);
    CHECK_EQ_STR(a.host, "open.stealth.si");
    CHECK_EQ_INT(a.port, 80);
    a = parseUdpTrackerUrl("udp://1.2.3.4:6969");
    CHECK(a.ok);
    CHECK_EQ_STR(a.host, "1.2.3.4");
    CHECK_EQ_INT(a.port, 6969);
    CHECK(!parseUdpTrackerUrl("http://tracker.example/announce").ok);
    CHECK(!parseUdpTrackerUrl("udp://tracker.example:0/announce").ok);
    CHECK(!parseUdpTrackerUrl("udp://tracker.example:70000/announce").ok);
    CHECK(!parseUdpTrackerUrl("udp://tracker.example:abc/announce").ok);
    CHECK(!parseUdpTrackerUrl("udp:///announce").ok);
    CHECK(!parseUdpTrackerUrl("udp://[::1]:80/announce").ok);
    CHECK(!parseUdpTrackerUrl("").ok);

    // Connect request bytes: protocol magic 0x41727101980, action 0, transaction id.
    CHECK_EQ_STR(bytesToHex(buildUdpConnectRequest(0x11223344u)),
                 "00000417271019800000000011223344");

    // Connect response: action 0, transaction id, 64-bit connection id.
    const std::string connResp = hexBytes("00000000112233440102030405060708");
    unsigned long long connId = 0;
    CHECK(parseUdpConnectResponse(connResp, 0x11223344u, connId));
    CHECK(connId == 0x0102030405060708ULL);
    CHECK(!parseUdpConnectResponse(connResp, 0x11223345u, connId));
    CHECK(!parseUdpConnectResponse(connResp.substr(0, 15), 0x11223344u, connId));
    CHECK(!parseUdpConnectResponse(hexBytes("00000003112233440102030405060708"), 0x11223344u, connId));
    CHECK(!parseUdpConnectResponse(hexBytes("00000001112233440102030405060708"), 0x11223344u, connId));

    // Announce request bytes: 98 bytes with the fields in BEP 15 order.
    const std::string hashHex = "0123456789abcdef0123456789abcdef01234567";
    const std::string peerId = "-VD0001-abcdefghijkl";
    const std::string ann = buildUdpAnnounceRequest(0x0102030405060708ULL, 0x55667788u, hashHex,
                                                    peerId, 16384, kUdpEventStarted, 18765, 100,
                                                    0xaabbccddU);
    CHECK_EQ_INT(ann.size(), 98);
    const std::string expectedAnn =
        "0102030405060708" "00000001" "55667788" "0123456789abcdef0123456789abcdef01234567"
        "2d5644303030312d6162636465666768696a6b6c"
        "0000000000000000" "0000000000004000" "0000000000000000"
        "00000002" "00000000" "aabbccdd" "00000064" "494d";
    CHECK_EQ_STR(bytesToHex(ann), expectedAnn);
    // Bad input is made safe instead of producing a short packet.
    const std::string odd = buildUdpAnnounceRequest(1, 2, "xyz", "short", -5, 99, 0, 5000, 7);
    CHECK_EQ_INT(odd.size(), 98);
    CHECK_EQ_STR(bytesToHex(odd.substr(16, 20)), std::string(40, '0'));  // empty hash
    CHECK_EQ_INT(static_cast<unsigned char>(odd[80]), 0);               // bad event -> none
    CHECK_EQ_STR(bytesToHex(odd.substr(92, 4)), "000000c8");           // numwant 5000 -> 200
    CHECK_EQ_INT(static_cast<unsigned char>(odd[96]), 0x1A);            // bad port -> 6881
    CHECK_EQ_INT(static_cast<unsigned char>(odd[97]), 0xE1);

    // Announce response: action 1, tx, interval, leechers, seeders, compact peers.
    const std::string resp =
        hexBytes("0000000155667788000007080000000300000005" "010203041ae1c0a801090050");
    AnnounceResult ar = parseUdpTrackerResponse(resp, 0x55667788u);
    CHECK(ar.ok);
    CHECK_EQ_INT(ar.intervalSec, 1800);
    CHECK_EQ_INT(ar.leechers, 3);
    CHECK_EQ_INT(ar.seeders, 5);
    CHECK_EQ_INT(ar.peers.size(), 2);
    if (ar.peers.size() == 2) {
        CHECK_EQ_STR(ar.peers[0].first, "1.2.3.4");
        CHECK_EQ_INT(ar.peers[0].second, 6881);
        CHECK_EQ_STR(ar.peers[1].first, "192.168.1.9");
        CHECK_EQ_INT(ar.peers[1].second, 80);
    }
    // Interval is clamped, and bad replies are rejected.
    const std::string shortInterval = hexBytes("0000000155667788000000010000000000000000");
    CHECK_EQ_INT(parseUdpTrackerResponse(shortInterval, 0x55667788u).intervalSec, 60);
    CHECK(!parseUdpTrackerResponse(resp, 0x55667789u).ok);
    const AnnounceResult err =
        parseUdpTrackerResponse(hexBytes("0000000355667788") + std::string("unregistered"),
                                0x55667788u);
    CHECK(!err.ok);
    CHECK_EQ_STR(err.error, "unregistered");
    CHECK(!parseUdpTrackerResponse("", 0x55667788u).ok);
    CHECK(!parseUdpTrackerResponse(resp.substr(0, 19), 0x55667788u).ok);
    CHECK(!parseUdpTrackerResponse(hexBytes("0000000255667788000007080000000300000005"),
                                   0x55667788u).ok);
}

// ---------------------------------------------------------------------------
// HTTP Range helpers
// ---------------------------------------------------------------------------

static void testHttpHelpers() {
    ByteRange r = parseHttpRange("bytes=0-", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 0);
    CHECK_EQ_INT(r.end, 999);

    r = parseHttpRange("bytes=100-199", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 100);
    CHECK_EQ_INT(r.end, 199);

    r = parseHttpRange("bytes=-500", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 500);
    CHECK_EQ_INT(r.end, 999);

    r = parseHttpRange("bytes=-5000", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 0);
    CHECK_EQ_INT(r.end, 999);

    r = parseHttpRange("bytes=900-5000", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 900);
    CHECK_EQ_INT(r.end, 999);

    r = parseHttpRange("bytes=0-0", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 0);
    CHECK_EQ_INT(r.end, 0);

    r = parseHttpRange("Bytes= 10 - 20 ", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 10);
    CHECK_EQ_INT(r.end, 20);

    r = parseHttpRange("bytes=0-10, 20-30", 1000);
    CHECK(r.valid);
    CHECK_EQ_INT(r.start, 0);
    CHECK_EQ_INT(r.end, 10);

    CHECK(!parseHttpRange("bytes=1000-", 1000).valid);
    CHECK(!parseHttpRange("bytes=200-100", 1000).valid);
    CHECK(!parseHttpRange("bytes=abc-", 1000).valid);
    CHECK(!parseHttpRange("bytes=-0", 1000).valid);
    CHECK(!parseHttpRange("bytes=-", 1000).valid);
    CHECK(!parseHttpRange("items=0-5", 1000).valid);
    CHECK(!parseHttpRange("bytes=0-5", 0).valid);
    CHECK(!parseHttpRange("", 1000).valid);
    CHECK(!parseHttpRange("bytes=99999999999999999999-", 1000).valid);

    const std::string h = buildHttpRangeResponseHeaders(0, 99, 1000, "video/mp4");
    CHECK(h.find("HTTP/1.1 206 Partial Content\r\n") == 0);
    CHECK(h.find("Content-Type: video/mp4\r\n") != std::string::npos);
    CHECK(h.find("Accept-Ranges: bytes\r\n") != std::string::npos);
    CHECK(h.find("Content-Range: bytes 0-99/1000\r\n") != std::string::npos);
    CHECK(h.find("Content-Length: 100\r\n") != std::string::npos);
    CHECK(h.find("Connection: close\r\n\r\n") != std::string::npos);
    CHECK(h.size() >= 4 && h.substr(h.size() - 4) == "\r\n\r\n");

    const std::string hk = buildHttpRangeResponseHeaders(10, 10, 11, "video/webm", true);
    CHECK(hk.find("Content-Range: bytes 10-10/11\r\n") != std::string::npos);
    CHECK(hk.find("Content-Length: 1\r\n") != std::string::npos);
    CHECK(hk.find("Connection: keep-alive\r\n") != std::string::npos);

    const std::string full = buildHttpFullResponseHeaders(1000, "video/mp4");
    CHECK(full.find("HTTP/1.1 200 OK\r\n") == 0);
    CHECK(full.find("Content-Length: 1000\r\n") != std::string::npos);
    CHECK(full.find("Accept-Ranges: bytes\r\n") != std::string::npos);
    CHECK(full.find("Connection: close\r\n") != std::string::npos);

    const std::string err = buildHttpErrorResponse(416, "Range Not Satisfiable", "nope");
    CHECK(err.find("HTTP/1.1 416 Range Not Satisfiable\r\n") == 0);
    CHECK(err.find("Content-Length: 4\r\n") != std::string::npos);
    CHECK(err.size() >= 4 && err.substr(err.size() - 4) == "nope");

    CHECK_EQ_STR(guessVideoContentType("a/b/Movie.MP4?token=1"), "video/mp4");
    CHECK_EQ_STR(guessVideoContentType("episode.m4v"), "video/mp4");
    CHECK_EQ_STR(guessVideoContentType("episode.webm"), "video/webm");
    CHECK_EQ_STR(guessVideoContentType("episode.MKV"), "video/x-matroska");
    CHECK_EQ_STR(guessVideoContentType("episode.mov"), "video/quicktime");
    CHECK_EQ_STR(guessVideoContentType("episode.avi"), "video/x-msvideo");
    CHECK_EQ_STR(guessVideoContentType("episode.ts"), "video/mp2t");
    CHECK_EQ_STR(guessVideoContentType("episode.m2ts"), "video/mp2t");
    CHECK_EQ_STR(guessVideoContentType("episode.mts"), "video/mp2t");
    CHECK_EQ_STR(guessVideoContentType("episode.flv"), "video/x-flv");
    CHECK_EQ_STR(guessVideoContentType("episode.wmv"), "video/x-ms-wmv");
    CHECK_EQ_STR(guessVideoContentType("episode.asf"), "video/x-ms-wmv");
    CHECK_EQ_STR(guessVideoContentType("episode.3gp"), "video/3gpp");
    CHECK_EQ_STR(guessVideoContentType("episode.ogv"), "video/ogg");
    CHECK_EQ_STR(guessVideoContentType("episode.rmvb"), "application/vnd.rn-realmedia-vbr");
    CHECK_EQ_STR(guessVideoContentType("notes.txt"), "application/octet-stream");
    CHECK_EQ_STR(guessVideoContentType(""), "application/octet-stream");
}

// ---------------------------------------------------------------------------
// BEP 9 / BEP 10
// ---------------------------------------------------------------------------

static void testBep9() {
    int utId = 0, metaSize = 0;
    bool has = false;

    BValue hs;
    CHECK(bdecode(buildExtHandshake(1), hs));
    CHECK(parseExtHandshake(hs, utId, metaSize, has));
    CHECK(has);
    CHECK_EQ_INT(utId, 1);
    CHECK_EQ_INT(metaSize, 0);
    CHECK_EQ_STR(bencode(hs), buildExtHandshake(1));
    // The extended handshake advertises ut_pex with our id 2.
    {
        const BValue* m = hs.get("m");
        long long pexId = 0;
        CHECK(m != nullptr && m->type == BValue::Type::Dict);
        if (m) {
            const BValue* pex = m->get("ut_pex");
            CHECK(pex != nullptr && pex->type == BValue::Type::Int);
            if (pex) pexId = pex->i;
        }
        CHECK_EQ_INT(pexId, 2);
    }
    // The extended handshake advertises MSE/PE support with e = 1.
    {
        const BValue* e = hs.get("e");
        CHECK(e != nullptr && e->type == BValue::Type::Int);
        if (e) CHECK_EQ_INT(e->i, 1);
    }

    // ut_pex: "added" is a compact IPv4 peer list; missing/garbage gives no peers.
    {
        BValue pex = BValue::makeDict();
        BValue added = BValue::makeString(std::string("\x01\x02\x03\x04\x1a\xe1", 6) +
                                           std::string("\xc0\xa8\x01\x09\x00\x50", 6));
        pex.dict["added"] = std::move(added);
        auto got = parsePexAdded(bencode(pex));
        CHECK_EQ_INT(got.size(), 2);
        if (got.size() == 2) {
            CHECK_EQ_STR(got[0].first, "1.2.3.4");
            CHECK_EQ_INT(got[0].second, 6881);
            CHECK_EQ_STR(got[1].first, "192.168.1.9");
            CHECK_EQ_INT(got[1].second, 80);
        }
        CHECK(parsePexAdded("de").empty());
        CHECK(parsePexAdded("garbage").empty());
        CHECK(parsePexAdded("").empty());
    }

    CHECK(parseExtHandshakeBytes(buildExtHandshake(7, 123456), utId, metaSize, has));
    CHECK(has);
    CHECK_EQ_INT(utId, 7);
    CHECK_EQ_INT(metaSize, 123456);

    // A handshake without m / ut_metadata / metadata_size.
    BValue plain;
    CHECK(bdecode("d1:pi6881e1:v4:teste", plain));
    CHECK(parseExtHandshake(plain, utId, metaSize, has));
    CHECK(!has);
    CHECK_EQ_INT(utId, 0);
    CHECK_EQ_INT(metaSize, 0);

    BValue badId;
    CHECK(bdecode("d1:md11:ut_metadatai0eee", badId));
    CHECK(parseExtHandshake(badId, utId, metaSize, has));
    CHECK(!has);
    CHECK(bdecode("d1:md11:ut_metadatai300eee", badId));
    CHECK(parseExtHandshake(badId, utId, metaSize, has));
    CHECK(!has);
    CHECK(!parseExtHandshakeBytes("garbage", utId, metaSize, has));
    CHECK(!parseExtHandshakeBytes("", utId, metaSize, has));
    BValue list;
    CHECK(bdecode("le", list));
    CHECK(!parseExtHandshake(list, utId, metaSize, has));

    // Metadata requests / replies.
    BValue req;
    CHECK(bdecode(buildMetadataRequest(1, 3), req));
    CHECK_EQ_INT(req.get("msg_type")->i, 0);
    CHECK_EQ_INT(req.get("piece")->i, 3);
    MetadataPiece mp = parseMetadataMessage(buildMetadataRequest(1, 3));
    CHECK(mp.ok);
    CHECK_EQ_INT(mp.msgType, 0);
    CHECK_EQ_INT(mp.piece, 3);
    CHECK(mp.data.empty());

    BValue dataMsg = BValue::makeDict();
    dataMsg.dict["msg_type"] = BValue::makeInt(1);
    dataMsg.dict["piece"] = BValue::makeInt(2);
    dataMsg.dict["total_size"] = BValue::makeInt(50000);
    const std::string raw = std::string("\x00\x01\x02\xff", 4);
    const std::string payload = bencode(dataMsg) + raw;
    MetadataPiece got = parseMetadataMessage(payload);
    CHECK(got.ok);
    CHECK_EQ_INT(got.msgType, 1);
    CHECK_EQ_INT(got.piece, 2);
    CHECK_EQ_INT(got.totalSize, 50000);
    CHECK_EQ_STR(got.data, raw);

    BValue reject = BValue::makeDict();
    reject.dict["msg_type"] = BValue::makeInt(2);
    reject.dict["piece"] = BValue::makeInt(0);
    MetadataPiece rej = parseMetadataMessage(bencode(reject));
    CHECK(rej.ok);
    CHECK_EQ_INT(rej.msgType, 2);
    CHECK_EQ_INT(rej.piece, 0);
    CHECK(rej.data.empty());

    CHECK(!parseMetadataMessage("").ok);
    CHECK(!parseMetadataMessage("garbage").ok);
    CHECK(!parseMetadataMessage(bencode(BValue::makeList())).ok);
    BValue noPiece = BValue::makeDict();
    noPiece.dict["msg_type"] = BValue::makeInt(0);
    CHECK(!parseMetadataMessage(bencode(noPiece)).ok);
}

// ---------------------------------------------------------------------------
// Peer wire framing
// ---------------------------------------------------------------------------

static void testPeerWire() {
    TorrentInfo info;
    info.infoHash = "0123456789abcdef0123456789abcdef01234567";
    const std::string peerId = "-VD0001-abcdefghijkl";

    const std::string hs = buildHandshake(info, peerId);
    CHECK_EQ_INT(hs.size(), 68);
    CHECK(hs[0] == 19);
    CHECK(hs.compare(1, 19, "BitTorrent protocol") == 0);
    CHECK(static_cast<unsigned char>(hs[25]) == 0x10);  // BEP 10 reserved bit
    CHECK(static_cast<unsigned char>(hs[20]) == 0);
    std::string rawHash;
    CHECK(hexToBytes(info.infoHash, rawHash));
    CHECK(hs.compare(28, 20, rawHash) == 0);
    CHECK(hs.compare(48, 20, peerId) == 0);

    CHECK(parseHandshake(hs, info.infoHash));
    CHECK(parseHandshake(hs, "0123456789abcdef0123456789abcdef01234567"));
    CHECK(!parseHandshake(hs, "1123456789abcdef0123456789abcdef01234567"));
    CHECK(!parseHandshake(hs.substr(0, 67), info.infoHash));
    CHECK(!parseHandshake(std::string(68, '\0'), info.infoHash));
    CHECK(parseHandshake(hs, ""));
    CHECK(handshakeSupportsExtended(hs));
    CHECK(handshakeSupportsExtended(hs.substr(0, 26)));
    CHECK(!handshakeSupportsExtended(std::string(68, '\0')));
    CHECK(!handshakeSupportsExtended(hs.substr(0, 25)));
    // A short peer id is padded to 20 bytes.
    TorrentInfo info2 = info;
    const std::string hs2 = buildHandshake(info2, "abc");
    CHECK_EQ_INT(hs2.size(), 68);
    CHECK(hs2.compare(48, 20, std::string("abc") + std::string(17, '0')) == 0);

    // Simple messages.
    CHECK_EQ_STR(buildMessage(2), std::string("\x00\x00\x00\x01\x02", 5));
    CHECK_EQ_STR(buildInterestedMsg(), buildMessage(2));
    CHECK_EQ_STR(buildUnchokeMsg(), buildMessage(1));
    CHECK_EQ_STR(buildMessage(7, std::string(4, 'x')),
                 std::string("\x00\x00\x00\x05\x07", 5) + std::string(4, 'x'));

    // Request: len 13, id 6, index 3, begin 16384, length 16384.
    const std::string req = buildRequestMsg(3, 16384, 16384);
    CHECK_EQ_INT(req.size(), 17);
    CHECK_EQ_STR(req, std::string("\x00\x00\x00\x0d\x06\x00\x00\x00\x03\x00\x00\x40\x00\x00\x00\x40\x00", 17));

    // Have: len 5, id 4, index 258.
    const std::string have = buildHaveMsg(258);
    CHECK_EQ_STR(have, std::string("\x00\x00\x00\x05\x04\x00\x00\x01\x02", 9));

    // Extended: len 5, id 20, ext id 0, "abc".
    CHECK_EQ_STR(buildExtendedMsg(0, "abc"), std::string("\x00\x00\x00\x05\x14" "\x00" "abc", 9));
    CHECK_EQ_STR(buildExtendedMsg(1, ""), std::string("\x00\x00\x00\x02\x14\x01", 6));

    // Parsing.
    PeerMessage m;
    CHECK_EQ_INT(tryParsePeerMessage("", m), 0);
    CHECK_EQ_INT(tryParsePeerMessage(std::string("\x00\x00\x00", 3), m), 0);
    CHECK_EQ_INT(tryParsePeerMessage(std::string("\x00\x00\x00\x01", 4), m), 0);
    CHECK_EQ_INT(tryParsePeerMessage(buildUnchokeMsg(), m), 5);
    CHECK_EQ_INT(m.id, 1);
    CHECK_EQ_INT(m.length, 1);
    CHECK(m.payload.empty());

    CHECK_EQ_INT(tryParsePeerMessage(std::string("\x00\x00\x00\x00", 4), m), 4);
    CHECK_EQ_INT(m.id, -1);
    CHECK_EQ_INT(m.length, 0);

    const std::string pieceMsg = buildMessage(7, std::string("\x00\x00\x00\x02\x00\x00\x00\x00", 8) + "DATA");
    CHECK_EQ_INT(tryParsePeerMessage(pieceMsg, m), pieceMsg.size());
    CHECK_EQ_INT(m.id, 7);
    CHECK_EQ_INT(m.length, 1 + 12);
    CHECK_EQ_INT(m.payload.size(), 12);
    CHECK(m.payload.substr(8) == "DATA");

    // Partial then complete.
    CHECK_EQ_INT(tryParsePeerMessage(pieceMsg.substr(0, pieceMsg.size() - 1), m), 0);
    const std::string two = buildUnchokeMsg() + buildHaveMsg(7);
    CHECK_EQ_INT(tryParsePeerMessage(two, m), 5);
    CHECK_EQ_INT(m.id, 1);
    CHECK_EQ_INT(tryParsePeerMessage(two.substr(5), m), 9);
    CHECK_EQ_INT(m.id, 4);
    CHECK_EQ_INT(m.payload.size(), 4);
    CHECK(static_cast<unsigned char>(m.payload[3]) == 7);

    // Oversized message: caller must drop the peer.
    const std::string huge("\x00\x20\x00\x01\x07", 5);
    CHECK_EQ_INT(tryParsePeerMessage(huge, m), 1);
    CHECK_EQ_INT(m.id, -2);

    // Exactly at the limit: 1 MiB body is accepted as "incomplete" when no body is present.
    const std::string maxLen("\x00\x10\x00\x00", 4);
    CHECK_EQ_INT(tryParsePeerMessage(maxLen, m), 0);
}

// ---------------------------------------------------------------------------
// Streaming piece plan
// ---------------------------------------------------------------------------

static void testPlanStreamPieces() {
    // Single file, 32 KiB pieces, 100 pieces.
    const long long pieceLen = 32768;
    const long long length = pieceLen * 100;
    const std::string pieces = fakePieces(100, 21);
    const std::string info = singleFileInfo("Movie.2025.mkv", length, pieceLen, pieces);
    const std::string top = "d4:info" + info + "e";
    TorrentInfo t = torrentFromTorrentBytes(top);
    CHECK(t.ok);
    CHECK_EQ_INT(t.pieceCount(), 100);
    if (!t.ok) return;

    // No reader yet: header piece first, then the tail pieces, then read-ahead.
    auto plan = planStreamPieces(t, 0, {}, pieceLen * 3, pieceLen * 2);
    CHECK_EQ_INT(plan.size(), 6);
    if (plan.size() == 6) {
        CHECK_EQ_INT(plan[0], 0);
        CHECK_EQ_INT(plan[1], 99);
        CHECK_EQ_INT(plan[2], 98);
        CHECK_EQ_INT(plan[3], 1);
        CHECK_EQ_INT(plan[4], 2);
        CHECK_EQ_INT(plan[5], 3);
    }

    // Reader in the middle: its piece first, then the header, the tail, then read-ahead.
    plan = planStreamPieces(t, 0, {50LL * pieceLen + 100}, pieceLen * 3, pieceLen);
    CHECK_EQ_INT(plan.size(), 6);
    if (plan.size() == 6) {
        CHECK_EQ_INT(plan[0], 50);
        CHECK_EQ_INT(plan[1], 0);
        CHECK_EQ_INT(plan[2], 99);
        CHECK_EQ_INT(plan[3], 51);
        CHECK_EQ_INT(plan[4], 52);
        CHECK_EQ_INT(plan[5], 53);
    }

    // Two readers (mpv reading the start and the end): no duplicates.
    plan = planStreamPieces(t, 0, {0, length - 200}, pieceLen * 3, pieceLen * 2);
    CHECK_EQ_INT(plan.size(), 6);
    if (plan.size() == 6) {
        CHECK_EQ_INT(plan[0], 0);
        CHECK_EQ_INT(plan[1], 100 - 1);
        CHECK_EQ_INT(plan[2], 98);
        CHECK_EQ_INT(plan[3], 1);
        CHECK_EQ_INT(plan[4], 2);
        CHECK_EQ_INT(plan[5], 3);
    }

    // A cursor past the end is clamped to the last piece; bad input gives nothing.
    plan = planStreamPieces(t, 0, {length + 500}, pieceLen, 0);
    CHECK(!plan.empty());
    if (!plan.empty()) CHECK_EQ_INT(plan[0], 99);
    CHECK(planStreamPieces(t, -1, {}, 0, 0).empty());
    CHECK(planStreamPieces(t, 1, {}, 0, 0).empty());

    // Multi-file torrent: the selected file starts inside piece 3 and ends in piece 33.
    const std::vector<std::pair<std::string, long long>> files = {
        {"sample.mkv", 100000LL},
        {"movie.mkv", 1000000LL},
    };
    const long long total = 1100000LL;
    const int pieceCount = static_cast<int>((total + pieceLen - 1) / pieceLen);
    const std::string multiInfo = multiFileInfo("Pack", pieceLen, fakePieces(pieceCount, 23), files);
    TorrentInfo m = torrentFromTorrentBytes("d4:info" + multiInfo + "e");
    CHECK(m.ok);
    CHECK_EQ_INT(m.pieceCount(), pieceCount);
    CHECK_EQ_INT(filePieceStart(m, 1), 3);
    CHECK_EQ_INT(filePieceEnd(m, 1), pieceCount);
    if (!m.ok) return;

    plan = planStreamPieces(m, 1, {0}, pieceLen * 3, pieceLen * 2);
    CHECK_EQ_INT(plan.size(), 6);
    if (plan.size() == 6) {
        CHECK_EQ_INT(plan[0], 3);
        CHECK_EQ_INT(plan[1], pieceCount - 1);
        CHECK_EQ_INT(plan[2], pieceCount - 2);
        CHECK_EQ_INT(plan[3], 4);
        CHECK_EQ_INT(plan[4], 5);
        CHECK_EQ_INT(plan[5], 6);
    }
    // Cursor at the last byte of the file maps to the last piece, not past it.
    plan = planStreamPieces(m, 1, {999999}, pieceLen, 0);
    CHECK(!plan.empty());
    if (!plan.empty()) CHECK_EQ_INT(plan[0], pieceCount - 1);

    // A huge tail request cannot repeat pieces or leave the file.
    plan = planStreamPieces(m, 1, {}, pieceLen * 3, pieceLen * 1000);
    CHECK_EQ_INT(plan.size(), pieceCount - 3);
    CHECK_EQ_INT(plan[0], 3);
    CHECK_EQ_INT(plan[1], pieceCount - 1);
    CHECK_EQ_INT(plan[2], pieceCount - 2);

    // After the header and tail were fetched once, only reader pieces and read-ahead
    // stay in the plan (no re-downloads after eviction).
    plan = planStreamPieces(m, 1, {0}, pieceLen * 3, pieceLen * 2, false, false);
    CHECK_EQ_INT(plan.size(), 4);
    if (plan.size() == 4) {
        CHECK_EQ_INT(plan[0], 3);
        CHECK_EQ_INT(plan[1], 4);
        CHECK_EQ_INT(plan[2], 5);
        CHECK_EQ_INT(plan[3], 6);
    }
    // A reader at the tail still gets the tail piece even without tail prefetch.
    plan = planStreamPieces(t, 0, {0, length - 200}, pieceLen * 3, pieceLen * 2, false, false);
    CHECK_EQ_INT(plan.size(), 5);
    if (plan.size() == 5) {
        CHECK_EQ_INT(plan[0], 0);
        CHECK_EQ_INT(plan[1], 99);
        CHECK_EQ_INT(plan[2], 1);
        CHECK_EQ_INT(plan[3], 2);
        CHECK_EQ_INT(plan[4], 3);
    }
    // readAheadBytes 0 plans only the reader piece, header and tail (no read-ahead).
    plan = planStreamPieces(t, 0, {50LL * pieceLen}, 0, pieceLen * 2);
    CHECK_EQ_INT(plan.size(), 4);
    if (plan.size() == 4) {
        CHECK_EQ_INT(plan[0], 50);
        CHECK_EQ_INT(plan[1], 0);
        CHECK_EQ_INT(plan[2], 99);
        CHECK_EQ_INT(plan[3], 98);
    }
}

// ---------------------------------------------------------------------------
// MSE/PE (protocol encryption)
// ---------------------------------------------------------------------------

static std::string fromHexStr(const std::string& hex) {
    std::string raw;
    hexToBytes(hex, raw);
    return raw;
}

static void appendBe16(std::string& s, unsigned int v) {
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

static void appendBe32(std::string& s, unsigned int v) {
    s.push_back(static_cast<char>((v >> 24) & 0xFF));
    s.push_back(static_cast<char>((v >> 16) & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

static std::string plusOneBe96(std::string b) {
    for (int i = static_cast<int>(b.size()) - 1; i >= 0; --i) {
        const size_t pos = static_cast<size_t>(i);
        if (static_cast<unsigned char>(b[pos]) == 0xFF) {
            b[pos] = '\0';
            continue;
        }
        b[pos] = static_cast<char>(static_cast<unsigned char>(b[pos]) + 1);
        break;
    }
    return b;
}

static const char* const kMsePubAHex =
    "39d9ec44281d2e5ee3e81f11bc600293e32e6fe21bf4a8d82a918cd92429f339"
    "cfc86a83d144360f60944f1081c632e73f1b4e1916fa98ad18ddf39d1279b70b"
    "bdded9d119c93710877253c1ff2a61970eca4db07216d6d140b8c3182f76e172";
static const char* const kMsePubBHex =
    "fe9aac142f64ad4d5bca7e30bea17d62c709de9e4c5694e2b27e8c6ed82510bb"
    "57952fcce38f6a5084b9699ec34b033ed1a0dbd51d70274bff40ae493f0ce2cd"
    "bd3cbd6055c9677a7eb70d29f4d8ecfbc2625316a7ae1a0d3d6605f0406bad79";
static const char* const kMseSecretHex =
    "f6f8f7077d4cc04727fc1f7f5aa37d3bd379193a8136da6d76398b3e82bae83d"
    "cb362891da12000a3259c203157b9c4e516f46933426a93c9f450a22e1e470de"
    "c334b857d34a399b5badb474093055704a8768c99f825d33f2be3261cd89c3f5";
static const char* const kMsePMinus2Hex =
    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74"
    "020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
    "4fe1356d6d51c245e485b576625e7ec6f44c42e9a63a36210000000000090561";

static void testMsePrimitives() {
    // RC4 classic test vector (no discard).
    {
        mse::Rc4 rc4;
        rc4.init("Key");
        std::string data = "Plaintext";
        rc4.process(data);
        CHECK_EQ_STR(bytesToHex(data), "bbf316e8d940af0ad3");
    }
    // MSE RC4 drops the first 1024 keystream bytes (reference: Python RC4).
    {
        mse::Rc4 rc4;
        rc4.init("0123456789abcdefghij", 1024);
        std::string data(16, '\0');
        rc4.process(data);
        CHECK_EQ_STR(bytesToHex(data), "42861493da94a7b8d7d48356c41e26be");
        mse::Rc4 enc;
        enc.init("0123456789abcdefghij", 1024);
        std::string msg = "hello mse";
        enc.process(msg);
        CHECK_EQ_STR(bytesToHex(msg), "2ae378ffb5b4cacbb2");
    }
    // Empty key leaves data untouched.
    {
        mse::Rc4 rc4;
        rc4.init("");
        std::string s = "abc";
        rc4.process(s);
        CHECK_EQ_STR(s, "abc");
    }

    // DH-768 known-answer vectors (generated independently with Python pow()).
    const std::string privA = fromHexStr("8000000000000000000000000000000000000001");
    const std::string privB(20, static_cast<char>(0xFF));
    std::string pubA, pubB, sA, sB;
    CHECK(mse::dhPublicKey(privA, pubA));
    CHECK(mse::dhPublicKey(privB, pubB));
    CHECK_EQ_STR(bytesToHex(pubA), kMsePubAHex);
    CHECK_EQ_STR(bytesToHex(pubB), kMsePubBHex);
    CHECK_EQ_INT(pubA.size(), 96);
    CHECK(mse::dhSharedSecret(privA, pubB, sA));
    CHECK(mse::dhSharedSecret(privB, pubA, sB));
    CHECK_EQ_STR(bytesToHex(sA), kMseSecretHex);
    CHECK_EQ_STR(bytesToHex(sB), kMseSecretHex);

    // Private key rules: 20 bytes with the high bit set.
    CHECK(mse::validPrivateKey(privA));
    CHECK(!mse::validPrivateKey(std::string(20, '\x01')));
    CHECK(!mse::validPrivateKey("short"));
    CHECK(!mse::dhPublicKey("short", pubA));
    std::string privLow = privA;
    privLow[0] = static_cast<char>(0x7F);
    CHECK(!mse::dhPublicKey(privLow, pubA));

    // Remote public key must be in [2, P-2].
    const std::string pMinus2 = fromHexStr(kMsePMinus2Hex);
    const std::string pMinus1 = plusOneBe96(pMinus2);
    const std::string pBytes = plusOneBe96(pMinus1);
    const std::string pPlus1 = plusOneBe96(pBytes);
    std::string two(96, '\0');
    two[95] = 2;
    std::string one(96, '\0');
    one[95] = 1;
    CHECK(mse::validPublicKey(pubA));
    CHECK(mse::validPublicKey(two));
    CHECK(mse::validPublicKey(pMinus2));
    CHECK(!mse::validPublicKey(one));
    CHECK(!mse::validPublicKey(std::string(96, '\0')));
    CHECK(!mse::validPublicKey(pMinus1));
    CHECK(!mse::validPublicKey(pBytes));
    CHECK(!mse::validPublicKey(pPlus1));
    CHECK(!mse::validPublicKey(std::string(96, static_cast<char>(0xFF))));
    CHECK(!mse::validPublicKey("short"));
    CHECK(!mse::dhSharedSecret(privA, one, sA));
    CHECK(!mse::dhSharedSecret(privA, pMinus1, sA));
    CHECK(!mse::dhSharedSecret(privA, pBytes, sA));

    // Handshake hash derivation vectors (keyA/keyB/req1/req2/req3).
    std::string skey;
    for (int i = 0; i < 20; ++i) skey.push_back(static_cast<char>(i));
    const std::string secret = fromHexStr(kMseSecretHex);
    CHECK_EQ_STR(bytesToHex(mse::hashReq1(secret)), "75a243490222cd0c99a0d224424d2e8e77d79f48");
    CHECK_EQ_STR(bytesToHex(mse::hashReq2(skey)), "4321b2c3fbde0a4fa12ca762484f5b8dc9cf4b5f");
    CHECK_EQ_STR(bytesToHex(mse::hashReq3(secret)), "1280e8672d336edd2e4da41c16cc539c9684c70e");
    CHECK_EQ_STR(bytesToHex(mse::hashKeyA(secret, skey)), "28c1b992cb187abb63e023682dda675b4a4fa7e5");
    CHECK_EQ_STR(bytesToHex(mse::hashKeyB(secret, skey)), "efc4ecb90c7edad0395795f9d3b91e3fb40cf1ca");
}

// Runs the initiator against a scripted responder that follows the MSE wire
// contract. select is the method the responder picks (0x01 or 0x02); padB and
// padD are the responder's pad lengths; bytewise feeds every byte separately.
static void testMseHandshakeCase(unsigned int select, int padB, int padD, bool bytewise) {
    TorrentInfo info;
    info.infoHash = "0123456789abcdef0123456789abcdef01234567";
    const std::string peerId = "-VD0001-abcdefghijkl";
    const std::string btHs = buildHandshake(info, peerId);
    std::string skey;
    CHECK(hexToBytes(info.infoHash, skey));
    const std::string privA = fromHexStr("8000000000000000000000000000000000000001");
    const std::string privB(20, static_cast<char>(0xFF));
    const std::string padA = makeData(static_cast<size_t>(17 + (padB % 7)), 5);
    const std::string padC = makeData(31, 9);

    mse::Initiator init;
    CHECK(init.start(skey, btHs, privA, padA, padC));
    const std::string pkt1 = init.takeWire();
    CHECK_EQ_INT(pkt1.size(), 96 + padA.size());
    CHECK_EQ_STR(bytesToHex(pkt1.substr(0, 96)), kMsePubAHex);
    CHECK_EQ_STR(pkt1.substr(96), padA);

    // Responder: packet 2 = Yb + PadB.
    std::string pubB;
    CHECK(mse::dhPublicKey(privB, pubB));
    std::string secret;
    CHECK(mse::dhSharedSecret(privB, pkt1.substr(0, 96), secret));
    CHECK_EQ_STR(bytesToHex(secret), kMseSecretHex);
    const std::string pkt2 = pubB + makeData(static_cast<size_t>(padB), 13);
    if (bytewise) {
        for (size_t i = 0; i < pkt2.size(); ++i) {
            const mse::Initiator::Status st = init.feed(pkt2.substr(i, 1));
            CHECK(st == mse::Initiator::Status::NeedMore);
            if (i + 1 < 96) CHECK(init.takeWire().empty());
        }
    } else {
        CHECK(init.feed(pkt2) == mse::Initiator::Status::NeedMore);
    }

    // Responder: packet 3 = req1 hash, obfuscated SKEY hash, RC4(keyA) block.
    const std::string pkt3 = init.takeWire();
    CHECK(!pkt3.empty());
    CHECK(pkt3.size() > 40);
    if (pkt3.size() > 40) {
        CHECK_EQ_STR(pkt3.substr(0, 20), mse::hashReq1(secret));
        std::string obf = mse::hashReq2(skey);
        const std::string req3 = mse::hashReq3(secret);
        CHECK_EQ_INT(obf.size(), 20);
        for (size_t i = 0; i < 20; ++i) obf[i] = static_cast<char>(obf[i] ^ req3[i]);
        CHECK_EQ_STR(pkt3.substr(20, 20), obf);

        mse::Rc4 rx;
        rx.init(mse::hashKeyA(secret, skey), 1024);
        std::string enc = pkt3.substr(40);
        rx.process(enc);
        CHECK(enc.size() >= 8 + 4 + 2 + 2);
        if (enc.size() >= 8 + 4 + 2 + 2) {
            CHECK_EQ_STR(enc.substr(0, 8), std::string(8, '\0'));
            const unsigned int provide = (static_cast<unsigned char>(enc[8]) << 24) |
                                         (static_cast<unsigned char>(enc[9]) << 16) |
                                         (static_cast<unsigned char>(enc[10]) << 8) |
                                         static_cast<unsigned char>(enc[11]);
            CHECK_EQ_INT(provide, mse::kCryptoBoth);
            const int lenC = (static_cast<unsigned char>(enc[12]) << 8) |
                             static_cast<unsigned char>(enc[13]);
            CHECK_EQ_INT(lenC, static_cast<int>(padC.size()));
            CHECK_EQ_STR(enc.substr(14, padC.size()), padC);
            const size_t iaOff = 14 + padC.size();
            CHECK(enc.size() >= iaOff + 2);
            if (enc.size() >= iaOff + 2) {
                const int lenIA = (static_cast<unsigned char>(enc[iaOff]) << 8) |
                                  static_cast<unsigned char>(enc[iaOff + 1]);
                CHECK_EQ_INT(lenIA, 68);
                CHECK_EQ_INT(enc.size(), iaOff + 2 + 68);
                CHECK_EQ_STR(enc.substr(iaOff + 2, 68), btHs);
            }
        }

        // Responder: packet 4 = RC4(keyB)(VC + crypto_select + len(PadD) + PadD).
        mse::Rc4 tx;
        tx.init(mse::hashKeyB(secret, skey), 1024);
        std::string p4;
        p4.append(8, '\0');
        appendBe32(p4, select);
        appendBe16(p4, static_cast<unsigned int>(padD));
        p4 += makeData(static_cast<size_t>(padD), 17);
        tx.process(p4);

        const std::string respPlain =
            buildHandshake(info, peerId) + buildUnchokeMsg() + buildHaveMsg(7);
        std::string respTail = respPlain;
        if (select == mse::kCryptoRc4) tx.process(respTail);

        const std::string wire = p4 + respTail;
        if (bytewise) {
            for (size_t i = 0; i < wire.size(); ++i) {
                CHECK(init.feed(wire.substr(i, 1)) != mse::Initiator::Status::Failed);
            }
        } else {
            CHECK(init.feed(wire) == mse::Initiator::Status::Done);
        }
        CHECK(init.done());
        CHECK_EQ_INT(init.selected(), select);
        CHECK(init.rc4() == (select == mse::kCryptoRc4));
        CHECK(init.takeWire().empty());
        CHECK_EQ_STR(init.takePayload(), respPlain);

        // Initiator -> responder data continues the keyA keystream.
        const std::string req = buildRequestMsg(3, 16384, 16384);
        std::string frame = req;
        init.encryptOutgoing(frame);
        if (select == mse::kCryptoRc4) {
            CHECK(frame != req);
            rx.process(frame);
            CHECK_EQ_STR(frame, req);
        } else {
            CHECK_EQ_STR(frame, req);
        }

        // Later responder bytes: RC4 when selected, plaintext otherwise.
        std::string more = buildHaveMsg(9);
        if (select == mse::kCryptoRc4) tx.process(more);
        CHECK(init.feed(more) == mse::Initiator::Status::Done);
        CHECK_EQ_STR(init.takePayload(), buildHaveMsg(9));
    }
}

static void testMseHandshake() {
    testMseHandshakeCase(mse::kCryptoRc4, 0, 0, false);
    testMseHandshakeCase(mse::kCryptoPlaintext, 0, 0, false);
    testMseHandshakeCase(mse::kCryptoRc4, 512, 512, false);
    testMseHandshakeCase(mse::kCryptoPlaintext, 512, 512, true);
    testMseHandshakeCase(mse::kCryptoRc4, 77, 200, true);
}

static void testMseFailures() {
    TorrentInfo info;
    info.infoHash = "0123456789abcdef0123456789abcdef01234567";
    const std::string peerId = "-VD0001-abcdefghijkl";
    const std::string btHs = buildHandshake(info, peerId);
    std::string skey;
    CHECK(hexToBytes(info.infoHash, skey));
    const std::string privA = fromHexStr("8000000000000000000000000000000000000001");
    const std::string privB(20, static_cast<char>(0xFF));
    std::string pubA, pubB, secret;
    CHECK(mse::dhPublicKey(privA, pubA));
    CHECK(mse::dhPublicKey(privB, pubB));
    CHECK(mse::dhSharedSecret(privB, pubA, secret));

    // Bad start inputs.
    {
        mse::Initiator init;
        CHECK(!init.start(std::string(19, 's'), btHs, privA, "", ""));
        CHECK(!init.start(skey, "", privA, "", ""));
        CHECK(!init.start(skey, btHs, std::string(20, '\x01'), "", ""));
        CHECK(!init.start(skey, btHs, privA, std::string(513, 'p'), ""));
        CHECK(!init.start(skey, btHs, privA, "", std::string(513, 'p')));
        CHECK(!init.done());
    }
    auto startedInit = [&](mse::Initiator& init) {
        CHECK(init.start(skey, btHs, privA, "", ""));
        CHECK_EQ_INT(init.takeWire().size(), 96);
    };
    // Remote DH key 0 is rejected.
    {
        mse::Initiator init;
        startedInit(init);
        CHECK(init.feed(std::string(96, '\0')) == mse::Initiator::Status::Failed);
        CHECK_EQ_STR(init.failReason(), "bad dh key");
        CHECK(init.feed(pubB) == mse::Initiator::Status::Failed);
        CHECK(init.takeWire().empty());
    }
    // No sync marker within the 512-byte padding bound.
    {
        mse::Initiator init;
        startedInit(init);
        CHECK(init.feed(pubB) == mse::Initiator::Status::NeedMore);
        CHECK(!init.takeWire().empty());
        CHECK(init.feed(std::string(600, '\0')) == mse::Initiator::Status::Failed);
        CHECK_EQ_STR(init.failReason(), "no sync marker");
    }
    auto packet4 = [&](unsigned int select, int padDDeclared, const std::string& body) {
        mse::Rc4 rc;
        rc.init(mse::hashKeyB(secret, skey), 1024);
        std::string p;
        p.append(8, '\0');
        appendBe32(p, select);
        appendBe16(p, static_cast<unsigned int>(padDDeclared));
        p += body;
        rc.process(p);
        return p;
    };
    // crypto_select must be exactly one method we offered.
    const unsigned int badSelects[] = {0x00u, 0x03u, 0x04u, 0x06u};
    for (unsigned int bad : badSelects) {
        mse::Initiator init;
        startedInit(init);
        CHECK(init.feed(pubB) == mse::Initiator::Status::NeedMore);
        CHECK(!init.takeWire().empty());
        CHECK(init.feed(packet4(bad, 0, "")) == mse::Initiator::Status::Failed);
        CHECK_EQ_STR(init.failReason(), "bad crypto select");
    }
    // Declared PadD over the 512-byte limit.
    {
        mse::Initiator init;
        startedInit(init);
        CHECK(init.feed(pubB) == mse::Initiator::Status::NeedMore);
        CHECK(!init.takeWire().empty());
        CHECK(init.feed(packet4(mse::kCryptoRc4, 513, std::string(513, 'x'))) ==
              mse::Initiator::Status::Failed);
        CHECK_EQ_STR(init.failReason(), "pad too long");
    }
    // Truncated packet 4 waits for more data.
    {
        mse::Initiator init;
        startedInit(init);
        CHECK(init.feed(pubB) == mse::Initiator::Status::NeedMore);
        CHECK(!init.takeWire().empty());
        const std::string full = packet4(mse::kCryptoRc4, 5, "abcde");
        CHECK(init.feed(full.substr(0, full.size() - 1)) == mse::Initiator::Status::NeedMore);
        CHECK(init.feed(full.substr(full.size() - 1)) == mse::Initiator::Status::Done);
        CHECK_EQ_INT(init.selected(), mse::kCryptoRc4);
    }
}

static std::string bytes2(unsigned char a, unsigned char b) {
    std::string s;
    s.push_back(static_cast<char>(a));
    s.push_back(static_cast<char>(b));
    return s;
}

static void testBitfield() {
    const std::string empty;
    const std::string b80(1, static_cast<char>(0x80));
    const std::string b01(1, static_cast<char>(0x01));
    const std::string b00(1, static_cast<char>(0x00));
    const std::string bff(1, static_cast<char>(0xFF));

    // Peer bitfield: piece i is bit (0x80 >> (i % 8)) of byte i / 8.
    CHECK(!bitfieldHasPiece(empty, 0));
    CHECK(!bitfieldHasPiece(b00, 0));
    CHECK(bitfieldHasPiece(b80, 0));
    CHECK(!bitfieldHasPiece(b80, 1));
    CHECK(bitfieldHasPiece(b01, 7));
    CHECK(!bitfieldHasPiece(b01, 6));
    CHECK(!bitfieldHasPiece(b80, 8));  // second byte missing
    CHECK(!bitfieldHasPiece(b80, -1));
    CHECK(bitfieldHasPiece(bytes2(0xFF, 0x40), 9));
    CHECK(!bitfieldHasPiece(bytes2(0xFF, 0x40), 8));
    CHECK(!bitfieldHasPiece(bytes2(0xFF, 0x40), 10));

    // A seed has every piece; the spare bits after the last piece do not matter.
    CHECK(!bitfieldHasAll(empty, 0));
    CHECK(!bitfieldHasAll(empty, 1));
    CHECK(!bitfieldHasAll(b80, 2));  // too short for 2 pieces
    CHECK(!bitfieldHasAll(bff, 9));  // too short for 9 pieces
    CHECK(bitfieldHasAll(bff, 8));
    CHECK(bitfieldHasAll(bytes2(0xFF, 0x80), 9));
    CHECK(bitfieldHasAll(bytes2(0xFF, 0xFF), 9));
    CHECK(!bitfieldHasAll(bytes2(0xFF, 0x7F), 9));
    CHECK(!bitfieldHasAll(bytes2(0xFE, 0x80), 9));
    CHECK(!bitfieldHasAll(bytes2(0xFF, 0x80), 10));
}

int main() {
    testBencode();
    testTorrentFile();
    testMultiFileAndPicker();
    testMagnetAndMetadata();
    testTrackers();
    testUdpTracker();
    testHttpHelpers();
    testBep9();
    testPeerWire();
    testBitfield();
    testPlanStreamPieces();
    testMsePrimitives();
    testMseHandshake();
    testMseFailures();
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
