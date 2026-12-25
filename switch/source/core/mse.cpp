// MSE/PE (BitTorrent Message Stream Encryption / Protocol Encryption).
// Pure C++17: RC4, 768-bit Diffie-Hellman (Montgomery multiplication), SHA-1 key
// derivation and the initiator handshake state machine.
#include "mse.h"

#include "torrent.h"

#include <cstdint>
#include <utility>

namespace mse {

namespace {

// ---------------------------------------------------------------------------
// SHA-1 wrappers for the handshake hashes
// ---------------------------------------------------------------------------

std::string hashWith(const char* literal, const std::string& data) {
    return sha1Bytes(std::string(literal, 4) + data);
}

// ---------------------------------------------------------------------------
// 768-bit unsigned integers (24 little-endian 32-bit limbs)
// ---------------------------------------------------------------------------

constexpr int kLimbs = kKeyLength / 4;

struct U768 {
    uint32_t w[kLimbs] = {0};
};

// The 768-bit prime from the MSE specification, big-endian hex.
const char* const kPrimeHex =
    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd1"
    "29024e088a67cc74020bbea63b139b22514a08798e3404dd"
    "ef9519b3cd3a431b302b0a6df25f14374fe1356d6d51c245"
    "e485b576625e7ec6f44c42e9a63a36210000000000090563";

bool fromBytes96(const std::string& bytes, U768& out) {
    if (bytes.size() != static_cast<size_t>(kKeyLength)) return false;
    for (int i = 0; i < kLimbs; ++i) {
        const size_t off = static_cast<size_t>(kKeyLength - 4 * (i + 1));
        out.w[i] = (static_cast<uint32_t>(static_cast<unsigned char>(bytes[off])) << 24) |
                   (static_cast<uint32_t>(static_cast<unsigned char>(bytes[off + 1])) << 16) |
                   (static_cast<uint32_t>(static_cast<unsigned char>(bytes[off + 2])) << 8) |
                   static_cast<uint32_t>(static_cast<unsigned char>(bytes[off + 3]));
    }
    return true;
}

std::string toBytes96(const U768& v) {
    std::string out(static_cast<size_t>(kKeyLength), '\0');
    for (int i = 0; i < kLimbs; ++i) {
        const size_t off = static_cast<size_t>(kKeyLength - 4 * (i + 1));
        out[off] = static_cast<char>((v.w[i] >> 24) & 0xFF);
        out[off + 1] = static_cast<char>((v.w[i] >> 16) & 0xFF);
        out[off + 2] = static_cast<char>((v.w[i] >> 8) & 0xFF);
        out[off + 3] = static_cast<char>(v.w[i] & 0xFF);
    }
    return out;
}

int compare(const U768& a, const U768& b) {
    for (int i = kLimbs - 1; i >= 0; --i) {
        if (a.w[i] != b.w[i]) return a.w[i] > b.w[i] ? 1 : -1;
    }
    return 0;
}

uint32_t invMod2_32(uint32_t p0) {
    // Newton iteration for the inverse modulo 2^32 (p0 is odd).
    uint32_t inv = 1;
    for (int i = 0; i < 5; ++i) inv *= 2u - p0 * inv;
    return inv;
}

struct Modulus {
    U768 p;
    uint32_t n0p = 0;  // -P^-1 mod 2^32 (Montgomery constant)
    bool ok = false;
};

const Modulus& modulus() {
    static const Modulus m = [] {
        Modulus r;
        std::string raw;
        if (!hexToBytes(kPrimeHex, raw) || !fromBytes96(raw, r.p)) return r;
        r.n0p = 0u - invMod2_32(r.p.w[0]);
        r.ok = true;
        return r;
    }();
    return m;
}

// Montgomery multiplication: out = a * b * R^-1 mod P, R = 2^768.
void montMul(const U768& a, const U768& b, const Modulus& mod, U768& out) {
    uint32_t t[kLimbs + 2] = {0};
    for (int i = 0; i < kLimbs; ++i) {
        uint64_t carry = 0;
        for (int j = 0; j < kLimbs; ++j) {
            const uint64_t cur = static_cast<uint64_t>(a.w[j]) * b.w[i] + t[j] + carry;
            t[j] = static_cast<uint32_t>(cur);
            carry = cur >> 32;
        }
        const uint64_t hi = static_cast<uint64_t>(t[kLimbs]) + carry;
        t[kLimbs] = static_cast<uint32_t>(hi);
        t[kLimbs + 1] = static_cast<uint32_t>(hi >> 32);

        const uint32_t m = t[0] * mod.n0p;
        uint64_t c2 = (static_cast<uint64_t>(m) * mod.p.w[0] + t[0]) >> 32;
        for (int j = 1; j < kLimbs; ++j) {
            const uint64_t cur = static_cast<uint64_t>(m) * mod.p.w[j] + t[j] + c2;
            t[j - 1] = static_cast<uint32_t>(cur);
            c2 = cur >> 32;
        }
        const uint64_t hi2 = static_cast<uint64_t>(t[kLimbs]) + c2;
        t[kLimbs - 1] = static_cast<uint32_t>(hi2);
        t[kLimbs] = t[kLimbs + 1] + static_cast<uint32_t>(hi2 >> 32);
    }
    // t < 2*P: subtract P once when needed.
    bool ge = t[kLimbs] != 0;
    if (!ge) {
        ge = true;
        for (int j = kLimbs - 1; j >= 0; --j) {
            if (t[j] != mod.p.w[j]) {
                ge = t[j] > mod.p.w[j];
                break;
            }
        }
    }
    if (ge) {
        uint64_t borrow = 0;
        for (int j = 0; j < kLimbs; ++j) {
            const uint64_t sub = static_cast<uint64_t>(mod.p.w[j]) + borrow;
            const uint64_t tj = t[j];
            t[j] = static_cast<uint32_t>(tj - sub);
            borrow = tj < sub ? 1 : 0;
        }
        t[kLimbs] -= static_cast<uint32_t>(borrow);
    }
    for (int j = 0; j < kLimbs; ++j) out.w[j] = t[j];
}

// R^2 mod P = 2^1536 mod P by repeated doubling.
void computeR2(const Modulus& mod, U768& out) {
    U768 v;
    v.w[0] = 1;
    for (int i = 0; i < 2 * kKeyLength * 8; ++i) {
        uint32_t carry = 0;
        for (int j = 0; j < kLimbs; ++j) {
            const uint32_t next = v.w[j] >> 31;
            v.w[j] = (v.w[j] << 1) | carry;
            carry = next;
        }
        if (carry != 0 || compare(v, mod.p) >= 0) {
            uint64_t borrow = 0;
            for (int j = 0; j < kLimbs; ++j) {
                const uint64_t sub = static_cast<uint64_t>(mod.p.w[j]) + borrow;
                const uint64_t vj = v.w[j];
                v.w[j] = static_cast<uint32_t>(vj - sub);
                borrow = vj < sub ? 1 : 0;
            }
        }
    }
    out = v;
}

void powMod(const U768& base, const std::string& exponent, const Modulus& mod, U768& out) {
    U768 r2;
    computeR2(mod, r2);
    U768 one;
    one.w[0] = 1;
    U768 acc;
    montMul(one, r2, mod, acc);  // R mod P (Montgomery form of 1)
    U768 b;
    montMul(base, r2, mod, b);   // base * R mod P
    for (size_t i = 0; i < exponent.size(); ++i) {
        const unsigned char byte = static_cast<unsigned char>(exponent[i]);
        for (int bit = 7; bit >= 0; --bit) {
            U768 sq;
            montMul(acc, acc, mod, sq);
            acc = sq;
            if ((byte >> bit) & 1) {
                U768 prod;
                montMul(acc, b, mod, prod);
                acc = prod;
            }
        }
    }
    montMul(acc, one, mod, out);
}

// ---------------------------------------------------------------------------
// Big-endian integer helpers for the wire format
// ---------------------------------------------------------------------------

void appendBe16(std::string& s, unsigned int v) {
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

void appendBe32(std::string& s, uint32_t v) {
    s.push_back(static_cast<char>((v >> 24) & 0xFF));
    s.push_back(static_cast<char>((v >> 16) & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
    s.push_back(static_cast<char>(v & 0xFF));
}

uint32_t readBe32(const char* p) {
    const unsigned char* b = reinterpret_cast<const unsigned char*>(p);
    return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
           (static_cast<uint32_t>(b[2]) << 8) | static_cast<uint32_t>(b[3]);
}

int readBe16(const char* p) {
    const unsigned char* b = reinterpret_cast<const unsigned char*>(p);
    return (static_cast<int>(b[0]) << 8) | static_cast<int>(b[1]);
}

}  // namespace

// ---------------------------------------------------------------------------
// RC4
// ---------------------------------------------------------------------------

void Rc4::init(const std::string& key, int discard) {
    ready_ = false;
    i_ = 0;
    j_ = 0;
    if (key.empty()) return;
    for (int i = 0; i < 256; ++i) s_[i] = static_cast<unsigned char>(i);
    unsigned int j = 0;
    for (int i = 0; i < 256; ++i) {
        j = (j + s_[i] + static_cast<unsigned char>(key[static_cast<size_t>(i) % key.size()])) & 0xFF;
        std::swap(s_[i], s_[j]);
    }
    ready_ = true;
    for (int i = 0; i < discard; ++i) nextByte();
}

unsigned char Rc4::nextByte() {
    i_ = (i_ + 1) & 0xFF;
    j_ = (j_ + s_[i_]) & 0xFF;
    std::swap(s_[i_], s_[j_]);
    return s_[(s_[i_] + s_[j_]) & 0xFF];
}

void Rc4::process(std::string& data) {
    if (!ready_) return;
    for (char& c : data) {
        c = static_cast<char>(static_cast<unsigned char>(c) ^ nextByte());
    }
}

// ---------------------------------------------------------------------------
// Diffie-Hellman
// ---------------------------------------------------------------------------

bool validPrivateKey(const std::string& priv20) {
    if (priv20.size() != 20) return false;
    return (static_cast<unsigned char>(priv20[0]) & 0x80) != 0;
}

bool validPublicKey(const std::string& pub96) {
    const Modulus& mod = modulus();
    if (!mod.ok) return false;
    U768 key;
    if (!fromBytes96(pub96, key)) return false;
    U768 two;
    two.w[0] = 2;
    if (compare(key, two) < 0) return false;
    U768 pMinus2 = mod.p;
    pMinus2.w[0] -= 2;  // P ends in 0x00090563, so there is no borrow
    return compare(key, pMinus2) <= 0;
}

bool dhPublicKey(const std::string& priv20, std::string& pub96) {
    const Modulus& mod = modulus();
    if (!mod.ok || !validPrivateKey(priv20)) return false;
    U768 base;
    base.w[0] = 2;  // generator g = 2
    U768 out;
    powMod(base, priv20, mod, out);
    pub96 = toBytes96(out);
    return true;
}

bool dhSharedSecret(const std::string& priv20, const std::string& remotePub96,
                    std::string& secret96) {
    const Modulus& mod = modulus();
    if (!mod.ok || !validPrivateKey(priv20)) return false;
    if (!validPublicKey(remotePub96)) return false;
    U768 remote;
    if (!fromBytes96(remotePub96, remote)) return false;
    U768 out;
    powMod(remote, priv20, mod, out);
    secret96 = toBytes96(out);
    return true;
}

// ---------------------------------------------------------------------------
// Handshake hashes
// ---------------------------------------------------------------------------

std::string hashReq1(const std::string& secret96) { return hashWith("req1", secret96); }
std::string hashReq2(const std::string& skey20) { return hashWith("req2", skey20); }
std::string hashReq3(const std::string& secret96) { return hashWith("req3", secret96); }

std::string hashKeyA(const std::string& secret96, const std::string& skey20) {
    return hashWith("keyA", secret96 + skey20);
}

std::string hashKeyB(const std::string& secret96, const std::string& skey20) {
    return hashWith("keyB", secret96 + skey20);
}

// ---------------------------------------------------------------------------
// Initiator handshake
// ---------------------------------------------------------------------------

bool Initiator::start(const std::string& skey20, const std::string& btHandshake,
                      const std::string& priv20, const std::string& padA,
                      const std::string& padC) {
    state_ = State::Idle;
    status_ = Status::NeedMore;
    selected_ = 0;
    vcScanPos_ = 0;
    vcMarker_.clear();
    padDNeed_ = 0;
    failReason_.clear();
    in_.clear();
    wire_.clear();
    payload_.clear();
    selectBuf_.clear();
    if (skey20.size() != 20) return false;
    if (btHandshake.empty() || btHandshake.size() > 65535) return false;
    if (padA.size() > static_cast<size_t>(kMaxPad) || padC.size() > static_cast<size_t>(kMaxPad)) {
        return false;
    }
    if (!validPrivateKey(priv20)) return false;
    const Modulus& mod = modulus();
    if (!mod.ok) return false;

    std::string ya;
    if (!dhPublicKey(priv20, ya)) return false;
    skey_ = skey20;
    priv_ = priv20;
    btHs_ = btHandshake;
    padC_ = padC;
    wire_ = ya + padA;  // packet 1
    state_ = State::WaitKey;
    return true;
}

Initiator::Status Initiator::fail(const std::string& why) {
    failReason_ = why;
    status_ = Status::Failed;
    state_ = State::Idle;
    in_.clear();
    selectBuf_.clear();
    wire_.clear();
    return status_;
}

Initiator::Status Initiator::feed(const std::string& raw) {
    if (status_ == Status::Failed) return status_;
    if (status_ == Status::Done) {
        if (!raw.empty()) {
            if (selected_ == kCryptoRc4) {
                std::string tmp = raw;
                recv_.process(tmp);
                payload_ += tmp;
            } else {
                payload_ += raw;
            }
        }
        return status_;
    }
    in_ += raw;

    // A plaintext-only peer may answer packet 1 with an ordinary BitTorrent
    // handshake. Fail at once so the caller can redial it without MSE.
    if (state_ == State::WaitKey && in_.size() >= 20 &&
        in_.compare(0, 20, std::string("\x13" "BitTorrent protocol", 20)) == 0) {
        return fail("plain handshake");
    }

    if (state_ == State::WaitKey) {
        if (in_.size() < static_cast<size_t>(kKeyLength)) return status_;
        const std::string yb = in_.substr(0, static_cast<size_t>(kKeyLength));
        in_.erase(0, static_cast<size_t>(kKeyLength));
        std::string secret;
        if (!dhSharedSecret(priv_, yb, secret)) return fail("bad dh key");
        send_.init(hashKeyA(secret, skey_), 1024);
        recv_.init(hashKeyB(secret, skey_), 1024);
        // PadB is plaintext, so the responder's RC4(keyB) stream starts at VC.
        // Find it by scanning the raw bytes for RC4(keyB)(VC).
        {
            Rc4 markerRc;
            markerRc.init(hashKeyB(secret, skey_), 1024);
            vcMarker_.assign(8, '\0');
            markerRc.process(vcMarker_);
        }

        // Packet 3: 40 plaintext bytes, then the RC4(keyA) block with VC and IA.
        std::string req2 = hashReq2(skey_);
        const std::string req3 = hashReq3(secret);
        for (size_t i = 0; i < req2.size() && i < req3.size(); ++i) {
            req2[i] = static_cast<char>(req2[i] ^ req3[i]);
        }
        std::string enc;
        enc.append(8, '\0');  // VC
        appendBe32(enc, kCryptoBoth);
        appendBe16(enc, static_cast<unsigned int>(padC_.size()));
        enc += padC_;
        appendBe16(enc, static_cast<unsigned int>(btHs_.size()));
        enc += btHs_;
        send_.process(enc);
        wire_ += hashReq1(secret) + req2 + enc;

        state_ = State::WaitVc;
        vcScanPos_ = 0;
    }

    if (state_ == State::WaitVc) {
        // PadB is 0..512 plaintext bytes; the encrypted VC marker starts at 0..512.
        while (vcScanPos_ + 8 <= static_cast<int>(in_.size())) {
            if (in_.compare(static_cast<size_t>(vcScanPos_), 8, vcMarker_) == 0) {
                const std::string rawVc = in_.substr(static_cast<size_t>(vcScanPos_), 8);
                in_.erase(0, static_cast<size_t>(vcScanPos_) + 8);
                std::string plainVc = rawVc;
                recv_.process(plainVc);
                if (plainVc != std::string(8, '\0')) return fail("bad vc");
                selectBuf_.clear();
                state_ = State::WaitSelect;
                break;
            }
            ++vcScanPos_;
            if (vcScanPos_ > kMaxPad) return fail("no sync marker");
        }
        // Not enough bytes yet to rule out a marker starting at offset 512.
        if (state_ == State::WaitVc && vcScanPos_ > kMaxPad) return fail("no sync marker");
    }

    if (state_ == State::WaitSelect) {
        while (selectBuf_.size() < 6 && !in_.empty()) {
            const char c = in_[0];
            in_.erase(0, 1);
            const unsigned char p = static_cast<unsigned char>(
                static_cast<unsigned char>(c) ^ recv_.nextByte());
            selectBuf_.push_back(static_cast<char>(p));
        }
        if (selectBuf_.size() < 6) return status_;
        const uint32_t sel = readBe32(selectBuf_.data());
        const int padD = readBe16(selectBuf_.data() + 4);
        if (sel != kCryptoPlaintext && sel != kCryptoRc4) return fail("bad crypto select");
        if (padD < 0 || padD > kMaxPad) return fail("pad too long");
        selected_ = sel;
        selectBuf_.clear();
        padDNeed_ = padD;
        state_ = State::WaitPadD;
    }

    if (state_ == State::WaitPadD) {
        while (static_cast<int>(selectBuf_.size()) < padDNeed_ && !in_.empty()) {
            const char c = in_[0];
            in_.erase(0, 1);
            const unsigned char p = static_cast<unsigned char>(
                static_cast<unsigned char>(c) ^ recv_.nextByte());
            selectBuf_.push_back(static_cast<char>(p));
        }
        if (static_cast<int>(selectBuf_.size()) < padDNeed_) return status_;
        selectBuf_.clear();
        state_ = State::Done;
        status_ = Status::Done;
        // Anything after packet 4 is payload: plaintext under 0x01, RC4 under 0x02.
        if (!in_.empty()) {
            std::string rest;
            rest.swap(in_);
            if (selected_ == kCryptoRc4) recv_.process(rest);
            payload_ += rest;
        }
    }
    return status_;
}

std::string Initiator::takeWire() {
    std::string out;
    out.swap(wire_);
    return out;
}

std::string Initiator::takePayload() {
    std::string out;
    out.swap(payload_);
    return out;
}

void Initiator::encryptOutgoing(std::string& data) {
    if (status_ == Status::Done && selected_ == kCryptoRc4) send_.process(data);
}

}  // namespace mse
