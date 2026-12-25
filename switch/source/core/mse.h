// MSE/PE (BitTorrent Message Stream Encryption / Protocol Encryption).
// Pure C++17: no sockets, no OS randomness; host-tested in tests/test_torrent.cpp.
// Wire contract (initiator A, responder B):
//   A -> B  Ya (96) || PadA (0..512)
//   B -> A  Yb (96) || PadB (0..512, plaintext) || RC4(keyB)(VC || crypto_select || len(PadD) || PadD)
//   A -> B  HASH("req1", S) || HASH("req2", SKEY) ^ HASH("req3", S) ||
//           RC4(keyA)(VC || crypto_provide || len(PadC) || PadC || len(IA) || IA)
//   payload follows under RC4 (0x02) or as plaintext (0x01). VC is 8 zero bytes.
// DH is the 768-bit MODP group from the MSE spec with generator 2.
#pragma once

#include <cstdint>
#include <string>

namespace mse {

constexpr int kKeyLength = 96;  // 768-bit DH numbers (big-endian, left zero-padded)
constexpr int kMaxPad = 512;    // PadA, PadB, PadC, PadD are 0..512 bytes
constexpr unsigned int kCryptoPlaintext = 0x01;
constexpr unsigned int kCryptoRc4 = 0x02;
constexpr unsigned int kCryptoBoth = kCryptoPlaintext | kCryptoRc4;

// RC4 stream cipher. MSE discards the first 1024 keystream bytes of each direction.
class Rc4 {
public:
    void init(const std::string& key, int discard = 0);
    void process(std::string& data);
    unsigned char nextByte();
    bool ready() const { return ready_; }

private:
    unsigned char s_[256];
    unsigned int i_ = 0;
    unsigned int j_ = 0;
    bool ready_ = false;
};

// Diffie-Hellman over the 768-bit MSE prime (generator 2).
// priv20: 20-byte big-endian private exponent, high bit set (>= 2^159).
bool validPrivateKey(const std::string& priv20);
bool validPublicKey(const std::string& pub96);  // true when 2 <= key <= P-2
bool dhPublicKey(const std::string& priv20, std::string& pub96);
bool dhSharedSecret(const std::string& priv20, const std::string& remotePub96,
                    std::string& secret96);

// Handshake hashes (SHA-1).
std::string hashReq1(const std::string& secret96);  // HASH("req1" + S)
std::string hashReq2(const std::string& skey20);    // HASH("req2" + SKEY)
std::string hashReq3(const std::string& secret96);  // HASH("req3" + S)
std::string hashKeyA(const std::string& secret96, const std::string& skey20);
std::string hashKeyB(const std::string& secret96, const std::string& skey20);

// MSE initiator (the side that dials out) state machine.
//
//   Initiator m;
//   if (!m.start(skey20, btHandshake, priv20, padA, padC)) ... // queues packet 1
//   send m.takeWire();
//   ...
//   status = m.feed(rawBytesFromPeer);
//   send m.takeWire();              // packet 3 as soon as Yb arrived
//   pass m.takePayload() to the BitTorrent layer (decrypted when RC4 is selected)
//   ...
//   m.encryptOutgoing(bytes);       // after Done: RC4 when RC4 was selected
//
// feed() may be called again after Done with later socket bytes: they are
// decrypted (or passed through) into the payload queue.
class Initiator {
public:
    enum class Status { NeedMore, Done, Failed };

    // skey20: 20-byte info hash. btHandshake: IA placed in packet 3 (68 bytes for
    // BitTorrent, 1..65535 allowed). priv20: private exponent. padA/padC: 0..512 bytes.
    bool start(const std::string& skey20, const std::string& btHandshake,
               const std::string& priv20, const std::string& padA,
               const std::string& padC);

    Status feed(const std::string& raw);
    std::string takeWire();
    std::string takePayload();

    Status status() const { return status_; }
    bool done() const { return status_ == Status::Done; }
    bool rc4() const { return selected_ == kCryptoRc4; }
    unsigned int selected() const { return selected_; }
    const std::string& failReason() const { return failReason_; }
    // Short name of the current handshake step (for diagnostics).
    const char* stateName() const {
        switch (state_) {
            case State::Idle: return "idle";
            case State::WaitKey: return "no key yet";
            case State::WaitVc: return "wait vc";
            case State::WaitSelect: return "wait select";
            case State::WaitPadD: return "wait pad";
            case State::Done: return "done";
        }
        return "?";
    }

    // Encrypt application data for the wire once the handshake is done.
    void encryptOutgoing(std::string& data);

private:
    enum class State { Idle, WaitKey, WaitVc, WaitSelect, WaitPadD, Done };
    Status fail(const std::string& why);

    State state_ = State::Idle;
    Status status_ = Status::NeedMore;
    std::string skey_;
    std::string priv_;
    std::string btHs_;
    std::string padC_;
    std::string in_;        // raw bytes from the peer not yet consumed
    std::string wire_;      // bytes to send to the peer
    std::string payload_;   // bytes for the BitTorrent layer
    std::string selectBuf_; // decrypted packet 4 bytes being collected
    Rc4 send_;
    Rc4 recv_;
    unsigned int selected_ = 0;
    std::string vcMarker_;  // RC4(keyB)(VC): the encrypted VC to find after PadB
    int vcScanPos_ = 0;     // next raw offset checked for the VC marker
    int padDNeed_ = 0;
    std::string failReason_;
};

}  // namespace mse
