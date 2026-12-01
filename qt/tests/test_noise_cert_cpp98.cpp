#include "noise.h"
#include "ed25519.h"
#include "proto_min.h"
#include "x25519.h"
#include "aes_gcm.h"
#include <stdexcept>
#include <cstdio>

using wa::proto::Writer;
typedef wa::noise::Bytes Bytes;

static Bytes details(unsigned serial, unsigned issuer, const Bytes &key) {
    Writer w;
    w.fieldVarint(1, serial);
    w.fieldVarint(2, issuer);
    w.fieldBytes(3, key);
    return w.bytes();
}
static Bytes cert(const Bytes &encodedDetails, const Bytes &signingKey) {
    Writer w;
    w.fieldBytes(1, encodedDetails);
    w.fieldBytes(2, wa::crypto::xeddsaSign(signingKey, encodedDetails));
    return w.bytes();
}
static Bytes chain(const Bytes &leaf, const Bytes &intermediate) {
    Writer w;
    w.fieldMessage(1, leaf);
    w.fieldMessage(2, intermediate);
    return w.bytes();
}
static void check(bool condition, const char *name, int &fails) {
    if (!condition) { std::fprintf(stderr, "FAIL certificate: %s\n", name); ++fails; }
}
static Bytes join(const Bytes &a, const Bytes &b) {
    Bytes result = a; result.insert(result.end(), b.begin(), b.end()); return result;
}
static Bytes shared(const Bytes &privateKey, const Bytes &publicKey) {
    Bytes out(32);
    if (!wa::crypto::x25519(&privateKey[0], &publicKey[0], &out[0]))
        throw std::runtime_error("test shared key failed");
    return out;
}
// Create a genuine encrypted ServerHello whose synthetic chain is signed by a
// test root, rather than the built-in WhatsApp root. The handshake must throw.
static bool rejectUntrustedHandshake(const Bytes &certificate, const Bytes &serverPriv,
                                     const Bytes &serverPub) {
    const Bytes clientPriv(32, 0x44), clientPub = wa::crypto::x25519PublicFromPrivate(clientPriv);
    const Bytes serverEphPriv(32, 0x55), serverEphPub = wa::crypto::x25519PublicFromPrivate(serverEphPriv);
    Bytes hash(wa::noise::NOISE_MODE, wa::noise::NOISE_MODE + 32), salt = hash;
    hash = wa::crypto::sha256(join(hash, Bytes(wa::noise::NOISE_HEADER, wa::noise::NOISE_HEADER + 4)));
    hash = wa::crypto::sha256(join(hash, clientPub));
    hash = wa::crypto::sha256(join(hash, serverEphPub));
    Bytes keys = wa::crypto::hkdfSha256(shared(serverEphPriv, clientPub), 64, salt, Bytes());
    salt.assign(keys.begin(), keys.begin() + 32);
    Bytes key(keys.begin() + 32, keys.end()), iv(12, 0);
    wa::proto::ServerHello hello;
    hello.ephemeral = serverEphPub;
    hello.staticKey = wa::crypto::aes256GcmEncrypt(serverPub, key, iv, hash);
    hash = wa::crypto::sha256(join(hash, hello.staticKey));
    keys = wa::crypto::hkdfSha256(shared(serverPriv, clientPub), 64, salt, Bytes());
    key.assign(keys.begin() + 32, keys.end());
    hello.payload = wa::crypto::aes256GcmEncrypt(certificate, key, iv, hash);
    wa::noise::NoiseHandler handler(clientPriv, clientPub);
    bool valid = true;
    try { handler.processHandshake(hello, clientPriv, clientPub, 0, &valid); }
    catch (const std::exception &) { return !valid && !handler.isFinished(); }
    return false;
}
int main() {
    int fails = 0;
    Bytes rootPriv(32, 0x11), intermediatePriv(32, 0x22), serverPriv(32, 0x33);
    Bytes root = wa::crypto::x25519PublicFromPrivate(rootPriv);
    Bytes intermediateKey = wa::crypto::x25519PublicFromPrivate(intermediatePriv);
    Bytes serverKey = wa::crypto::x25519PublicFromPrivate(serverPriv);
    Bytes iDetails = details(17, 0, intermediateKey);
    Bytes lDetails = details(23, 17, serverKey);
    Bytes intermediate = cert(iDetails, rootPriv);
    Bytes leaf = cert(lDetails, intermediatePriv);
    Bytes encoded = chain(leaf, intermediate);
    uint64_t serial = 999;
    check(wa::noise::verifyServerCertificate(encoded, serverKey, root, &serial) && serial == 0,
          "valid test chain", fails);
    check(rejectUntrustedHandshake(encoded, serverPriv, serverKey), "fail-closed handshake", fails);
    Bytes badLeaf = leaf; badLeaf[badLeaf.size() - 1] ^= 1;
    check(!wa::noise::verifyServerCertificate(chain(badLeaf, intermediate), serverKey, root), "leaf signature", fails);
    Bytes badIntermediate = intermediate; badIntermediate[badIntermediate.size() - 1] ^= 1;
    check(!wa::noise::verifyServerCertificate(chain(leaf, badIntermediate), serverKey, root), "intermediate signature", fails);
    check(!wa::noise::verifyServerCertificate(encoded, Bytes(32, 9), root), "static key mismatch", fails);
    check(!wa::noise::verifyServerCertificate(encoded, serverKey, Bytes(32, 9)), "untrusted root", fails);
    check(!wa::noise::verifyServerCertificate(chain(cert(details(23, 18, serverKey), intermediatePriv), intermediate), serverKey, root), "wrong leaf issuer", fails);
    check(!wa::noise::verifyServerCertificate(chain(leaf, cert(details(17, 1, intermediateKey), rootPriv)), serverKey, root), "wrong root issuer", fails);
    Bytes truncated = encoded; truncated.pop_back();
    check(!wa::noise::verifyServerCertificate(truncated, serverKey, root), "truncated certificate", fails);
    Writer dup; dup.fieldMessage(1, leaf); dup.fieldMessage(1, leaf); dup.fieldMessage(2, intermediate);
    check(!wa::noise::verifyServerCertificate(dup.bytes(), serverKey, root), "duplicate leaf", fails);
    Bytes malformed = encoded; malformed.push_back(0x80);
    check(!wa::noise::verifyServerCertificate(malformed, serverKey, root), "trailing malformed varint", fails);
    Bytes overflow; overflow.push_back(0x0a); for (int i=0;i<9;++i) overflow.push_back(0xff); overflow.push_back(0x7f);
    check(!wa::noise::verifyServerCertificate(overflow, serverKey, root), "overflowing length", fails);
    std::printf("Noise certificate verification: %s\n", fails ? "FAILED" : "PASS");
    return fails ? 1 : 0;
}
