// WhatsApp Noise transport — faithful C++ port of Baileys
// lib/Utils/noise-handler.js (Noise_XX_25519_AESGCM_SHA256).
//
// Responsibilities:
//   * derive the handshake hash / salt / cipher keys
//   * process the server's ServerHello (Noise XX) and produce the client's
//     encrypted static key (`keyEnc`) for the ClientFinish message
//   * encrypt/decrypt every frame after the handshake
//   * frame the byte stream with WhatsApp's 3-byte big-endian length prefix
//     and the "WA\x06\x03" header on the first outgoing frame
//
// Crypto primitives come from the dependency-free implementations in this
// directory (sha256/hkdf, x25519, aes_gcm). The Qt orchestration and
// Symbian device integration and pairing are not finished.

#pragma once

#include <stdint.h>
#include <string>
#include <vector>

#include "proto_min.h"
#include "sha256.h"

namespace wa {
namespace noise {

typedef std::vector<uint8_t> Bytes;

// Defaults from Baileys Defaults/index.js
extern const char *const NOISE_MODE;               // "Noise_XX_25519_AESGCM_SHA256\0\0\0\0"
extern const uint8_t NOISE_HEADER[4];              // 87 65 6 3  ("WA\x06\x03")

// Verify signatures rooted at rootKey and bind the leaf to serverStatic.
// Public for deterministic test vectors using an isolated test trust root.
bool verifyServerCertificate(const Bytes &chain, const Bytes &serverStatic,
                             const Bytes &rootKey, uint64_t *issuerSerial = 0);

// The sink and adapter keep the protocol independent of C++11 callback
// types. An adapter lives only for the synchronous decodeFrames call.
class FrameSink {
public:
    virtual ~FrameSink() {}
    virtual void onFrame(const Bytes &frame) = 0;
};

template <typename F> class FrameAdapter : public FrameSink {
public:
    explicit FrameAdapter(const F &fn) : fn_(fn) {}
    void onFrame(const Bytes &frame) { fn_(frame); }
private:
    F fn_;
};

class NoiseHandler {
public:
    // `ephPriv`/`ephPub`: the per-connection ephemeral X25519 key pair sent in
    // ClientHello (Baileys: `ephemeralKeyPair`). `noisePriv`/`noisePub` (the
    // long-lived creds `noiseKey`) are supplied to processHandshake, exactly
    // as Baileys passes `creds.noiseKey` there.
    NoiseHandler(Bytes ephPriv, Bytes ephPub, Bytes routingInfo = Bytes());

    // Noise XX step 2: consumes the server's ServerHello.
    // Returns the encrypted static key for the ClientFinish message.
    // Throws on malformed or unauthenticated certificates before returning any
    // ClientFinish data. A failed handler must be discarded, not retried.
    Bytes processHandshake(const proto::ServerHello &serverHello,
                           const Bytes &noisePriv, const Bytes &noisePub,
                           uint64_t *certChainSerial = 0,
                           bool *certValid = 0);

    // Encrypt/decrypt a post-handshake frame payload.
    Bytes encrypt(const Bytes &plaintext);
    bool decrypt(const Bytes &ciphertext, Bytes &plaintext);

    // Called after the ClientFinish message has been sent.
    void finishInit();

    // Handshake-hash absorbing (exposed for tests / debugging).
    void authenticate(const Bytes &data);

    // Frame assembly / disassembly.
    Bytes encodeFrame(const Bytes &data);          // adds header/length prefix
    // Feeds raw websocket bytes; invokes onFrame for each complete payload.
    void decodeFramesTo(const Bytes &newData, FrameSink &sink);
    template <typename F>
    void decodeFrames(const Bytes &newData, const F &onFrame) {
        FrameAdapter<F> sink(onFrame);
        decodeFramesTo(newData, sink);
    }

    bool isFinished() const { return finished_; }
    const Bytes &hash() const { return hash_; }

private:
    void mixIntoKey(const Bytes &data);
    void localHKDF(const Bytes &data, Bytes &writeKey, Bytes &readKey);
    static Bytes generateIV(uint32_t counter);

    Bytes ephPriv_;
    Bytes ephPub_;
    Bytes routingInfo_;

    Bytes hash_;
    Bytes salt_;
    Bytes encKey_;
    Bytes decKey_;

    uint32_t readCounter_;
    uint32_t writeCounter_;
    bool finished_;
    bool sentIntro_;

    Bytes inBytes_;
};

} // namespace noise
} // namespace wa
