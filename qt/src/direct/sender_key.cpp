#include "sender_key.h"

#include "compat.h"

#include <cstring>
#include <sstream>
#include <exception>

#include "aes_gcm.h"
#include "binary_node.h"
#include "ed25519.h"
#include "sha256.h"

namespace wa {
namespace signal {

namespace {

// Use wa::signal::Bytes from the enclosing namespace. Importing another
// Bytes typedef here makes lookup ambiguous with older GCCE compilers.
const uint8_t kVersion = 0x33;
const uint32_t kMaxFutureMessages = 2000;
const size_t kMaxSkippedKeys = 2000;
const size_t kMaxPreviousChains = 7;

Bytes concat(const Bytes &a, const Bytes &b) {
    Bytes out = a;
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

// HMAC(chainKey, [seed])
Bytes derive(const Bytes &chainKey, uint8_t seed) {
    return crypto::hmacSha256(chainKey, compat::bytes(seed));
}

// messageSeed -> (cipherKey, iv), exactly like Baileys' SenderMessageKey:
// deriveSecrets(seed, zeros32, "WhisperGroup") gives 64 bytes; the IV is the
// first 16 and the cipher key is bytes 16..48.
bool messageKeys(const Bytes &seed, Bytes &cipherKey, Bytes &iv) {
    const Bytes zeroSalt(32, 0);
    const std::string info = "WhisperGroup";
    const Bytes derived = crypto::hkdfSha256(seed, 64, zeroSalt,
                                             Bytes(info.begin(), info.end()));
    if (derived.size() != 64) return false;
    iv.assign(derived.begin(), derived.begin() + 16);
    cipherKey.clear();
    cipherKey.insert(cipherKey.end(), derived.begin() + 16, derived.begin() + 48);
    return true;
}

std::string hexOf(const Bytes &b) { return crypto::toHex(b); }

} // namespace

// ── Distribution message ──────────────────────────────────────────────────

Bytes encodeDistribution(const SenderKeyDistribution &dist) {
    proto::Writer w;
    w.fieldVarint(1, dist.id);
    w.fieldVarint(2, dist.iteration);
    if (!dist.chainKey.empty()) w.fieldBytes(3, dist.chainKey);
    if (!dist.signingKey.empty()) w.fieldBytes(4, dist.signingKey);
    Bytes out(1, kVersion);
    const Bytes body = w.bytes();
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

bool decodeDistribution(const Bytes &data, SenderKeyDistribution &out, std::string &error) {
    out = SenderKeyDistribution();
    if (data.size() < 2) {
        error = "distribution message too short";
        return false;
    }
    size_t offset = 0;
    if (data[0] == kVersion) offset = 1;   // tolerate a missing version byte
    proto::Reader r(wa::compat::dataOf(data) + offset, data.size() - offset);
    proto::Field f;
    unsigned seen = 0;
    while (r.next(f)) {
        if (f.number >= 1 && f.number <= 4) {
            const unsigned bit = 1u << f.number;
            if ((seen & bit) || f.wireType != (f.number <= 2 ? 0u : 2u) ||
                (f.number <= 2 && f.varint > 0xffffffffu)) {
                error = "invalid distribution message field"; return false;
            }
            seen |= bit;
        }
        if (f.number == 1) out.id = uint32_t(f.varint);
        else if (f.number == 2) out.iteration = uint32_t(f.varint);
        else if (f.number == 3) out.chainKey = f.bytes;
        else if (f.number == 4) out.signingKey = f.bytes;
    }
    if (!r.ok() || !r.atEnd()) { error = "malformed distribution message"; return false; }
    if (out.chainKey.size() != 32) {
        error = "distribution message has no 32-byte chain key";
        return false;
    }
    if (out.signingKey.size() != 32 &&
        (out.signingKey.size() != 33 || out.signingKey[0] != 0x05)) {
        error = "distribution message has no signing key";
        return false;
    }
    if (out.signingKey.size() == 32) out.signingKey.insert(out.signingKey.begin(), 0x05);
    return true;
}

// ── SenderKeyMessage ──────────────────────────────────────────────────────

Bytes encodeSenderKeyMessage(const SenderKeyMessage &msg, const Bytes &signingPrivateKey,
                             std::string &error) {
    proto::Writer w;
    w.fieldVarint(1, msg.id);
    w.fieldVarint(2, msg.iteration);
    if (!msg.ciphertext.empty()) w.fieldBytes(3, msg.ciphertext);

    Bytes signedPart(1, kVersion);
    const Bytes body = w.bytes();
    signedPart.insert(signedPart.end(), body.begin(), body.end());

    const Bytes signature = crypto::xeddsaSign(signingPrivateKey, signedPart);
    if (signature.size() != 64) {
        error = "xeddsa signing failed";
        return Bytes();
    }
    return concat(signedPart, signature);
}

bool decodeSenderKeyMessage(const Bytes &data, SenderKeyMessage &out, std::string &error) {
    out = SenderKeyMessage();
    if (data.size() < 1 + 64) {
        error = "sender key message too short";
        return false;
    }
    if (data[0] != kVersion) {
        error = "unsupported sender key message version";
        return false;
    }
    const size_t bodyLen = data.size() - 64;
    proto::Reader r(wa::compat::dataOf(data) + 1, bodyLen - 1);
    proto::Field f;
    unsigned seen = 0;
    while (r.next(f)) {
        if (f.number >= 1 && f.number <= 3) {
            const unsigned bit = 1u << f.number;
            if ((seen & bit) || f.wireType != (f.number <= 2 ? 0u : 2u) ||
                (f.number <= 2 && f.varint > 0xffffffffu)) {
                error = "invalid sender key message field"; return false;
            }
            seen |= bit;
        }
        if (f.number == 1) out.id = uint32_t(f.varint);
        else if (f.number == 2) out.iteration = uint32_t(f.varint);
        else if (f.number == 3) out.ciphertext = f.bytes;
    }
    if (!r.ok() || !r.atEnd()) { error = "malformed sender key message"; return false; }
    out.signature.assign(data.begin() + long(bodyLen), data.end());
    if (out.ciphertext.empty()) {
        error = "sender key message has no ciphertext";
        return false;
    }
    return true;
}

bool verifySenderKeyMessage(const SenderKeyMessage &msg, const Bytes &signedPart,
                            const Bytes &signingPublicKey, std::string &error) {
    const Bytes raw = rawPublicKey(signingPublicKey);
    if (raw.size() != 32) {
        error = "sender signing key has the wrong length";
        return false;
    }
    if (!crypto::xeddsaVerify(raw, signedPart, msg.signature)) {
        error = "sender key message signature did not verify";
        return false;
    }
    return true;
}

// ── Names ────────────────────────────────────────────────────────────────

std::string senderKeyName(const std::string &groupJid, const std::string &senderJid) {
    const std::string sender = wa::signalAddress(senderJid);
    return sender.empty() ? std::string() : groupJid + "::" + sender;
}

// ── Sending ──────────────────────────────────────────────────────────────

bool createSenderKey(SenderKeyStore &store, const std::string &groupJid,
                     const std::string &meJid, SenderKeyDistribution &out,
                     std::string &error) try {
    const std::string name = senderKeyName(groupJid, meJid);
    if (name.empty()) { error = "invalid sender device address"; return false; }
    SenderKeyState state;
    const bool haveKey = store.loadSenderKey(name, state);
    if (haveKey && (state.chainKey.size() != 32 || !state.signingKey.valid())) {
        error = "invalid saved sender key"; return false;
    }
    if (!haveKey) {
        state = SenderKeyState();
        // keyhelper.generateSenderKeyId(): a positive 31-bit random id.
        const Bytes idBytes = crypto::randomBytes(4);
        const uint32_t id = (uint32_t(idBytes[0]) << 24 | uint32_t(idBytes[1]) << 16 |
                             uint32_t(idBytes[2]) << 8 | uint32_t(idBytes[3])) &
                            0x7fffffffu;
        state.keyId = id ? id : 1;
        state.chainKey = crypto::randomBytes(32);
        state.iteration = 0;
        state.signingKey = generateKeyPair();
        state.skipped.clear();
        if (!store.storeSenderKey(name, state)) {
            error = "cannot persist new sender key"; return false;
        }
    }
    out.id = state.keyId;
    out.iteration = state.iteration;
    out.chainKey = state.chainKey;
    out.signingKey = state.signingKey.pub;
    return true;
} catch (const std::exception &e) {
    out = SenderKeyDistribution(); error = e.what(); return false;
}

bool encryptGroup(SenderKeyStore &store, const std::string &groupJid,
                  const std::string &meJid, const Bytes &plaintext, Bytes &skmsg,
                  std::string &error) try {
    skmsg.clear();
    const std::string name = senderKeyName(groupJid, meJid);
    if (name.empty()) { error = "invalid sender device address"; return false; }
    SenderKeyState state;
    if (!store.loadSenderKey(name, state) || state.chainKey.size() != 32 ||
        state.signingKey.priv.size() != 32) {
        error = "no sender key for " + groupJid + " (create one first)";
        return false;
    }

    if (state.iteration == 0xffffffffu) { error = "sender key iteration exhausted"; return false; }
    const Bytes seed = derive(state.chainKey, 0x01);
    Bytes cipherKey, iv;
    if (!messageKeys(seed, cipherKey, iv)) {
        error = "cannot derive group message keys";
        return false;
    }

    SenderKeyMessage msg;
    msg.id = state.keyId;
    msg.iteration = state.iteration;
    msg.ciphertext = crypto::aes256CbcEncrypt(plaintext, cipherKey, iv);

    // NB: Baileys advances to iteration+1 for every message after the first
    // (a quirk of its GroupCipher). Receivers resynchronise by iteration, so
    // the plain 0,1,2… sequence below is both simpler and compatible.
    state.chainKey = derive(state.chainKey, 0x02);
    state.iteration += 1;
    if (!store.storeSenderKey(name, state)) {
        error = "cannot persist sending sender-key ratchet"; return false;
    }

    skmsg = encodeSenderKeyMessage(msg, state.signingKey.priv, error);
    return !skmsg.empty();
} catch (const std::exception &e) {
    skmsg.clear(); error = e.what(); return false;
}

// ── Receiving ────────────────────────────────────────────────────────────

bool processDistribution(SenderKeyStore &store, const std::string &groupJid,
                         const std::string &senderJid,
                         const SenderKeyDistribution &dist, std::string &error) try {
    if (dist.chainKey.size() != 32 ||
        (dist.signingKey.size() != 32 &&
         (dist.signingKey.size() != 33 || dist.signingKey[0] != 0x05))) {
        error = "distribution message has invalid keys";
        return false;
    }
    const std::string name = senderKeyName(groupJid, senderJid);
    if (name.empty()) { error = "invalid sender device address"; return false; }
    SenderKeyState state;
    const bool have = store.loadSenderKey(name, state);
    const Bytes signing = dist.signingKey.size() == 33
                            ? dist.signingKey : concat(compat::bytes(0x05), dist.signingKey);
    SenderKeyChain *known = 0;
    if (have && state.keyId == dist.id) known = &state;
    else if (have) {
        std::map<uint32_t, SenderKeyChain>::iterator old = state.previous.find(dist.id);
        if (old != state.previous.end()) known = &old->second;
    }
    if (known) {
        if (known->signingKey.pub != signing) {
            error = "sender key id reused with a different signing key"; return false;
        }
        if (dist.iteration < known->iteration) return true; // never rewind
        if (dist.iteration - known->iteration > kMaxFutureMessages) {
            error = "sender key distribution is too far in the future"; return false;
        }
        SenderKeyChain advanced = *known;
        while (advanced.iteration < dist.iteration) {
            advanced.skipped[advanced.iteration] = derive(advanced.chainKey, 0x01);
            advanced.chainKey = derive(advanced.chainKey, 0x02);
            ++advanced.iteration;
            while (advanced.skipped.size() > kMaxSkippedKeys)
                advanced.skipped.erase(advanced.skipped.begin());
        }
        if (advanced.chainKey != dist.chainKey) {
            error = "sender key distribution disagrees with known chain"; return false;
        }
        if (advanced.iteration == known->iteration) return true;
        *known = advanced;
        if (!store.storeSenderKey(name, state)) {
            error = "cannot persist advanced sender key"; return false;
        }
        return true;
    }
    SenderKeyState fresh;
    if (have) {
        if (state.previous.size() >= kMaxPreviousChains) {
            error = "sender key rotation history is full"; return false;
        }
        fresh.previous = state.previous;
        fresh.previous[state.keyId] = state;
    }
    fresh.keyId = dist.id;
    fresh.chainKey = dist.chainKey;
    fresh.iteration = dist.iteration;
    fresh.signingKey.priv.clear();
    fresh.signingKey.pub = signing;
    if (!store.storeSenderKey(name, fresh)) {
        error = "cannot persist received sender key"; return false;
    }
    return true;
} catch (const std::exception &e) {
    error = e.what(); return false;
}

bool decryptGroup(SenderKeyStore &store, const std::string &groupJid,
                  const std::string &senderJid, const Bytes &skmsg, Bytes &plaintext,
                  std::string &error) try {
    plaintext.clear();
    const std::string name = senderKeyName(groupJid, senderJid);
    if (name.empty()) { error = "invalid sender device address"; return false; }

    SenderKeyMessage msg;
    if (!decodeSenderKeyMessage(skmsg, msg, error)) return false;
    const Bytes signedPart(skmsg.begin(), skmsg.end() - 64);

    SenderKeyState state;
    if (!store.loadSenderKey(name, state)) {
        error = "no sender key for " + senderJid + " in " + groupJid +
                " (waiting for a distribution message)";
        return false;
    }
    SenderKeyChain *chain = 0;
    if (state.keyId == msg.id) chain = &state;
    else {
        std::map<uint32_t, SenderKeyChain>::iterator old = state.previous.find(msg.id);
        if (old != state.previous.end()) chain = &old->second;
    }
    if (!chain) {
        error = "unknown sender key id " + compat::toString(msg.id);
        return false;
    }
    if (msg.iteration == 0xffffffffu) {
        error = "sender key iteration exhausted"; return false;
    }
    if (!verifySenderKeyMessage(msg, signedPart, chain->signingKey.pub, error)) return false;

    Bytes seed;
    bool usedSkipped = false;
    if (chain->iteration > msg.iteration) {
        std::map<uint32_t, Bytes>::iterator it = chain->skipped.find(msg.iteration);
        if (it == chain->skipped.end()) {
            error = "group message iteration " + compat::toString(msg.iteration) +
                    " is older than the chain (" + compat::toString(chain->iteration) +
                    ") and its key is gone";
            return false;
        }
        seed = it->second;
        chain->skipped.erase(it);
        usedSkipped = true;
    } else {
        if (msg.iteration - chain->iteration > kMaxFutureMessages) {
            error = "group message is more than 2000 messages into the future";
            return false;
        }
        while (chain->iteration < msg.iteration) {
            chain->skipped[chain->iteration] = derive(chain->chainKey, 0x01);
            chain->chainKey = derive(chain->chainKey, 0x02);
            chain->iteration++;
            while (chain->skipped.size() > kMaxSkippedKeys)
                chain->skipped.erase(chain->skipped.begin());
        }
        seed = derive(chain->chainKey, 0x01);
        chain->chainKey = derive(chain->chainKey, 0x02);
        chain->iteration++;
    }

    Bytes cipherKey, iv;
    if (!messageKeys(seed, cipherKey, iv)) {
        error = "cannot derive group message keys";
        return false;
    }
    if (!crypto::aes256CbcDecrypt(msg.ciphertext, cipherKey, iv, plaintext)) {
        error = "group message decryption failed (bad padding)";
        return false;
    }
    if (!store.storeSenderKey(name, state)) {
        plaintext.clear(); error = "cannot persist receiving sender-key ratchet"; return false;
    }
    (void)usedSkipped;
    return true;
} catch (const std::exception &e) {
    plaintext.clear(); error = e.what(); return false;
}

// ── Persistence ──────────────────────────────────────────────────────────

namespace {
bool readUint32(std::istream &ss, uint32_t &value) {
    std::string token;
    if (!(ss >> token) || token.empty()) return false;
    uint32_t parsed = 0;
    for (size_t i = 0; i < token.size(); ++i) {
        if (token[i] < '0' || token[i] > '9') return false;
        const unsigned digit = unsigned(token[i] - '0');
        if (parsed > (0xffffffffu - digit) / 10u) return false;
        parsed = parsed * 10u + digit;
    }
    value = parsed;
    return true;
}
void writeChain(std::ostream &ss, const SenderKeyChain &chain) {
    ss << chain.keyId << ' ' << chain.iteration << ' ' << hexOf(chain.chainKey) << ' '
       << (chain.signingKey.priv.empty() ? "-" : hexOf(chain.signingKey.priv))
       << ' ' << hexOf(chain.signingKey.pub);
}
bool readChain(std::istream &ss, SenderKeyChain &chain, bool legacy) {
    std::string key, priv, pub, extra;
    if (!readUint32(ss, chain.keyId) || !readUint32(ss, chain.iteration) || !(ss >> key >> priv)) return false;
    if (!(ss >> pub)) {
        if (!legacy) return false;
        pub = priv; priv = "-"; ss.clear();
    }
    if (ss >> extra) return false;
    chain.chainKey = crypto::fromHex(key);
    chain.signingKey.priv = priv == "-" ? Bytes() : crypto::fromHex(priv);
    chain.signingKey.pub = crypto::fromHex(pub);
    return chain.chainKey.size() == 32 && crypto::toHex(chain.chainKey) == key &&
        chain.signingKey.pub.size() == 33 && chain.signingKey.pub[0] == 5 &&
        crypto::toHex(chain.signingKey.pub) == pub &&
        (priv == "-" || (chain.signingKey.priv.size() == 32 &&
         crypto::toHex(chain.signingKey.priv) == priv &&
         keyPairFromPrivate(chain.signingKey.priv).pub == chain.signingKey.pub));
}
bool readSkipped(std::istream &item, SenderKeyChain &chain) {
    uint32_t iteration = 0;
    std::string seed, extra;
    if (!readUint32(item, iteration) || !(item >> seed) || (item >> extra) || chain.skipped.size() >= kMaxSkippedKeys ||
        chain.skipped.count(iteration)) return false;
    Bytes bytes = crypto::fromHex(seed);
    if (bytes.size() != 32 || crypto::toHex(bytes) != seed || iteration >= chain.iteration) return false;
    chain.skipped[iteration] = bytes;
    return true;
}
} // namespace

std::string serializeSenderKeyState(const SenderKeyState &state) {
    std::ostringstream ss;
    writeChain(ss, state);
    for (std::map<uint32_t, Bytes>::const_iterator entry = state.skipped.begin();
         entry != state.skipped.end(); ++entry)
        ss << " | " << entry->first << ' ' << hexOf(entry->second);
    for (std::map<uint32_t, SenderKeyChain>::const_iterator it = state.previous.begin();
         it != state.previous.end(); ++it) {
        ss << " | C ";
        writeChain(ss, it->second);
        for (std::map<uint32_t, Bytes>::const_iterator entry = it->second.skipped.begin();
             entry != it->second.skipped.end(); ++entry)
            ss << " | S " << it->first << ' ' << entry->first << ' ' << hexOf(entry->second);
    }
    return ss.str();
}

bool deserializeSenderKeyState(const std::string &text, SenderKeyState &out) {
    SenderKeyState parsed;
    std::istringstream head(text);
    std::string part;
    if (!std::getline(head, part, '|')) return false;
    std::istringstream first(part);
    if (!readChain(first, parsed, true)) return false;
    while (std::getline(head, part, '|')) {
        std::istringstream item(part);
        std::string kind;
        if (!(item >> kind)) return false;
        if (kind == "C") {
            SenderKeyChain chain;
            if (parsed.previous.size() >= kMaxPreviousChains || !readChain(item, chain, false) ||
                chain.keyId == parsed.keyId || parsed.previous.count(chain.keyId)) return false;
            parsed.previous[chain.keyId] = chain;
        } else if (kind == "S") {
            uint32_t id = 0;
            if (!readUint32(item, id) || !parsed.previous.count(id) ||
                !readSkipped(item, parsed.previous[id])) return false;
        } else {
            // Legacy and current active-chain skipped key format.
            std::istringstream skipped(part);
            if (!readSkipped(skipped, parsed)) return false;
        }
    }
    if (!text.empty() && text[text.size()-1] == '|') return false;
    out = parsed;
    return true;
}

} // namespace signal
} // namespace wa
