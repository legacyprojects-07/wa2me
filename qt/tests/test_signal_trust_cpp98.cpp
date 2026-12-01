#include "signal.h"
#include "sender_key.h"
#include "binary_node.h"
#include "sha256.h"
#include "ed25519.h"
#include "proto_min.h"
#include <cstdio>
#include <map>
#include <stdexcept>

using namespace wa;
typedef signal::Bytes Bytes;
static int fails = 0;
static void check(bool ok, const char *name) {
    if (!ok) { std::fprintf(stderr, "FAIL Signal trust: %s\n", name); ++fails; }
}
class Store : public signal::Store {
public:
    signal::KeyPair identity, signedKey, preKey;
    std::map<std::string, Bytes> pins;
    std::map<std::string, signal::Record> sessions;
    bool havePre, failCommit;
    Store() : havePre(true), failCommit(false) {
        identity = signal::generateKeyPair(); signedKey = signal::generateKeyPair();
        preKey = signal::generateKeyPair();
    }
    signal::KeyPair ourIdentity() { return identity; }
    uint32_t ourRegistrationId() { return 100; }
    bool loadPreKey(uint32_t id, signal::KeyPair &out) {
        if (!havePre || id != 7) return false;
        out = preKey;
        return true;
    }
    bool loadSignedPreKey(uint32_t id, signal::KeyPair &out) {
        if (id != 5) return false;
        out = signedKey;
        return true;
    }
    signal::Record loadSession(const std::string &address) { return sessions[address]; }
    bool loadTrustedIdentity(const std::string &address, Bytes &out) {
        std::map<std::string, Bytes>::const_iterator it = pins.find(address);
        if (it == pins.end()) return false;
        out = it->second;
        return true;
    }
    bool commitSession(const std::string &address, const signal::Record &record,
                       const Bytes &key, bool remove, uint32_t) {
        if (failCommit || (pins.count(address) && pins[address] != key)) return false;
        sessions[address] = record; pins[address] = key; if (remove) havePre = false; return true;
    }
    signal::Bundle bundle() const {
        signal::Bundle b; b.identityKey = identity.pub; b.registrationId = 100;
        b.signedPreKey.id = 5; b.signedPreKey.pair.pub = signedKey.pub;
        b.signedPreKey.signature = crypto::xeddsaSign(identity.priv, signedKey.pub);
        b.hasPreKey = true; b.preKey.id = 7; b.preKey.pair.pub = preKey.pub; return b;
    }
};
class GroupStore : public signal::SenderKeyStore {
public:
    std::map<std::string, signal::SenderKeyState> states;
    bool fail, throwLoad;
    GroupStore() : fail(false), throwLoad(false) {}
    bool loadSenderKey(const std::string &name, signal::SenderKeyState &out) {
        if (throwLoad) throw std::runtime_error("broken group store");
        if (!states.count(name)) return false;
        out = states[name];
        return true;
    }
    bool storeSenderKey(const std::string &name, const signal::SenderKeyState &state) {
        if (fail) return false;
        states[name] = state;
        return true;
    }
};
static void groupRotationChecks() {
    const std::string group = "rotation@g.us", sender = "4411:1@s.whatsapp.net";
    const std::string name = signal::senderKeyName(group, sender);
    std::string error;
    GroupStore first, second, receiver;
    signal::SenderKeyDistribution oldDist, newDist;
    check(signal::createSenderKey(first, group, sender, oldDist, error), "rotation first key");
    check(signal::createSenderKey(second, group, sender, newDist, error), "rotation second key");
    signal::SenderKeyDistribution parsedDist;
    Bytes wire = signal::encodeDistribution(oldDist);
    Bytes badWire = wire; badWire.push_back(0x80);
    check(!signal::decodeDistribution(badWire, parsedDist, error), "truncated distribution rejected");
    proto::Writer duplicate; duplicate.fieldVarint(1, oldDist.id);
    badWire = wire; badWire.insert(badWire.end(), duplicate.bytes().begin(), duplicate.bytes().end());
    check(!signal::decodeDistribution(badWire, parsedDist, error), "duplicate distribution field rejected");
    proto::Writer oversized; oversized.fieldVarint(1, uint64_t(0x100000000ULL));
    oversized.fieldVarint(2, 0); oversized.fieldBytes(3, oldDist.chainKey); oversized.fieldBytes(4, oldDist.signingKey);
    badWire = Bytes(1, 0x33); badWire.insert(badWire.end(), oversized.bytes().begin(), oversized.bytes().end());
    check(!signal::decodeDistribution(badWire, parsedDist, error), "oversized distribution id rejected");
    if (newDist.id == oldDist.id) {
        newDist.id ^= 1;
        second.states[name].keyId = newDist.id;
    }
    Bytes text(4, 'r'), old0, old1, old2, fresh0, fresh1, fresh2, plain;
    check(signal::encryptGroup(first, group, sender, text, old0, error) &&
          signal::encryptGroup(first, group, sender, text, old1, error) &&
          signal::encryptGroup(first, group, sender, text, old2, error) &&
          signal::encryptGroup(second, group, sender, text, fresh0, error), "rotation encrypted fixtures");
    signal::SenderKeyMessage parsedMessage;
    badWire = old0; badWire.insert(badWire.end() - 64, 0x80);
    check(!signal::decodeSenderKeyMessage(badWire, parsedMessage, error), "truncated sender-key message rejected");
    check(signal::decodeSenderKeyMessage(old0, parsedMessage, error), "decode group counter fixture");
    parsedMessage.iteration = 0xffffffffu;
    const Bytes exhaustedMsg = signal::encodeSenderKeyMessage(parsedMessage, first.states[name].signingKey.priv, error);
    first.states[name].iteration = 0xffffffffu;
    Bytes rejectedCipher;
    check(!signal::encryptGroup(first, group, sender, text, rejectedCipher, error) && rejectedCipher.empty(),
          "sender counter exhaustion fails closed");
    check(signal::processDistribution(receiver, group, sender, oldDist, error) &&
          signal::decryptGroup(receiver, group, sender, old0, plain, error) &&
          signal::decryptGroup(receiver, group, sender, old2, plain, error), "first chain installed and used with a skipped key");
    const std::string before = signal::serializeSenderKeyState(receiver.states[name]);
    check(!signal::decryptGroup(receiver, group, sender, exhaustedMsg, plain, error) &&
          signal::serializeSenderKeyState(receiver.states[name]) == before, "receiver counter exhaustion fails closed");
    check(signal::processDistribution(receiver, group, sender, oldDist, error) &&
          signal::serializeSenderKeyState(receiver.states[name]) == before &&
          !signal::decryptGroup(receiver, group, sender, old0, plain, error),
          "delayed same-chain distribution cannot enable message replay");
    receiver.fail = true;
    check(!signal::processDistribution(receiver, group, sender, newDist, error) &&
          signal::serializeSenderKeyState(receiver.states[name]) == before,
          "failed rotation save preserves original chain");
    receiver.fail = false;
    check(signal::processDistribution(receiver, group, sender, newDist, error) &&
          receiver.states[name].previous.count(oldDist.id) == 1, "rotation retains previous chain");
    std::string saved = signal::serializeSenderKeyState(receiver.states[name]);
    signal::SenderKeyState restored;
    check(signal::deserializeSenderKeyState(saved, restored) &&
          signal::serializeSenderKeyState(restored) == saved, "rotation history persists across restart");
    receiver.states[name] = restored;
    check(signal::processDistribution(receiver, group, sender, oldDist, error) &&
          receiver.states[name].keyId == newDist.id, "old distribution does not replace current rotation");
    check(signal::decryptGroup(receiver, group, sender, old1, plain, error) && plain == text &&
          signal::decryptGroup(receiver, group, sender, fresh0, plain, error) && plain == text,
          "delayed old and current rotation messages decrypt after restart");
    check(!signal::decryptGroup(receiver, group, sender, old0, plain, error) &&
          !signal::decryptGroup(receiver, group, sender, old1, plain, error), "old-chain replays rejected after rotation");

    // A later authentic distribution can advance a known chain, but its key
    // must be derivable and skipped messages must remain decryptable.
    check(signal::encryptGroup(second, group, sender, text, fresh1, error) &&
          signal::encryptGroup(second, group, sender, text, fresh2, error), "future distribution fixtures");
    signal::SenderKeyDistribution future;
    check(signal::createSenderKey(second, group, sender, future, error), "export future distribution");
    signal::SenderKeyDistribution forged = future; forged.chainKey[0] ^= 1;
    saved = signal::serializeSenderKeyState(receiver.states[name]);
    check(!signal::processDistribution(receiver, group, sender, forged, error) &&
          signal::serializeSenderKeyState(receiver.states[name]) == saved, "inconsistent future chain rejected");
    forged = future; forged.signingKey[1] ^= 1;
    check(!signal::processDistribution(receiver, group, sender, forged, error), "same id with changed signing key rejected");
    forged = future; forged.iteration += 2001;
    check(!signal::processDistribution(receiver, group, sender, forged, error), "excessive future distribution rejected");
    check(signal::processDistribution(receiver, group, sender, future, error), "valid future chain accepted");
    saved = signal::serializeSenderKeyState(receiver.states[name]);
    check(signal::deserializeSenderKeyState(saved, restored), "future skipped keys persist");
    receiver.states[name] = restored;
    check(signal::decryptGroup(receiver, group, sender, fresh2, plain, error) &&
          signal::decryptGroup(receiver, group, sender, fresh1, plain, error), "future distribution retains skipped keys");
    check(!signal::decryptGroup(receiver, group, sender, fresh1, plain, error), "skipped key cannot be replayed");
    check(!signal::deserializeSenderKeyState(saved + " | C 999999999999 0 ff - ff", restored) &&
          !signal::deserializeSenderKeyState(saved + " | S 4294967296 0 ff", restored) &&
          !signal::deserializeSenderKeyState(saved + " |", restored), "invalid rotation records rejected");

    // Once all eight slots are used, fail closed instead of forgetting an ID
    // and making an old distribution indistinguishable from a new rotation.
    for (uint32_t id = 100; receiver.states[name].previous.size() < 7; ++id) {
        if (id == oldDist.id || id == newDist.id) continue;
        signal::SenderKeyDistribution extra = newDist; extra.id = id;
        check(signal::processDistribution(receiver, group, sender, extra, error), "additional rotation fits");
    }
    saved = signal::serializeSenderKeyState(receiver.states[name]);
    signal::SenderKeyDistribution overflow = newDist; overflow.id = 100000;
    while (overflow.id == receiver.states[name].keyId || receiver.states[name].previous.count(overflow.id)) ++overflow.id;
    check(!signal::processDistribution(receiver, group, sender, overflow, error) &&
          signal::serializeSenderKeyState(receiver.states[name]) == saved, "rotation history cap fails closed");
    check(signal::deserializeSenderKeyState(saved, restored) && restored.previous.size() == 7,
          "full rotation history persists");
}

int main() {
    const std::string d0 = signalAddress("5511@s.whatsapp.net");
    const std::string d1 = signalAddress("5511:1@s.whatsapp.net");
    check(d0 == signalAddress("5511:0@s.whatsapp.net"), "primary aliases");
    check(!d0.empty() && !d1.empty() && d0 != d1, "device addresses distinct");
    check(signalAddress("5511:999999999999@s.whatsapp.net").empty(), "malformed device rejected");
    check(signalAddress("5511:1@lid") != d1, "LID and phone domains distinct");
    check(signal::senderKeyName("group@g.us", "5511:1@s.whatsapp.net") !=
          signal::senderKeyName("group@g.us", "5511:2@s.whatsapp.net"), "group sender device isolation");

    Store alice, bob0, bob1, attacker;
    std::string error;
    signal::Bundle b0 = bob0.bundle(), b1 = bob1.bundle();
    signal::Bundle tampered = b0; tampered.signedPreKey.signature[0] ^= 1;
    check(!signal::initOutgoingSession(alice, d0, tampered, error) && alice.pins.empty(), "bad pre-key signature cannot pin");
    alice.failCommit = true;
    check(!signal::initOutgoingSession(alice, d0, b0, error) && alice.pins.empty(), "failed initial commit cannot pin");
    alice.failCommit = false;
    check(signal::initOutgoingSession(alice, d0, b0, error), "first use establishes pin");
    signal::Record decoded;
    Bytes record = signal::serializeRecord(alice.sessions[d0]);
    record.push_back(0);
    check(!signal::deserializeRecord(record, decoded), "session trailing corruption rejected");
    Bytes overflow(8, 0xff); overflow[0] = 0; overflow[1] = 0; overflow[2] = 0; overflow[3] = 1;
    check(!signal::deserializeRecord(overflow, decoded), "session oversized field rejected");
    check(signal::initOutgoingSession(alice, d1, b1, error), "different device establishes independent pin");
    check(!signal::initOutgoingSession(alice, d0, attacker.bundle(), error), "changed outgoing identity rejected");
    check(alice.pins[d0] == b0.identityKey && alice.pins[d1] == b1.identityKey, "pins remain unchanged");

    Bytes text(4, 'x');
    const Bytes before = signal::serializeRecord(alice.sessions[d0]);
    alice.failCommit = true;
    signal::EncryptResult failed = signal::encrypt(alice, d0, text);
    check(!failed.ok && failed.body.empty() && signal::serializeRecord(alice.sessions[d0]) == before,
          "failed send commit exposes no ciphertext or ratchet change");
    alice.failCommit = false;
    signal::EncryptResult m0 = signal::encrypt(alice, d0, text);
    signal::EncryptResult m1 = signal::encrypt(alice, d1, text);
    check(m0.ok && m1.ok, "encrypt per device");
    Bytes plain; Bytes corrupt = m0.body; corrupt[corrupt.size()-1] ^= 1;
    check(!signal::decrypt(bob0, "sender", 3, corrupt, plain, error) && bob0.pins.empty() && bob0.havePre,
          "unauthenticated incoming message cannot pin or consume pre-key");
    bob0.failCommit = true;
    check(!signal::decrypt(bob0, "sender", 3, m0.body, plain, error) && plain.empty() && bob0.pins.empty() && bob0.havePre,
          "failed receive commit exposes no plaintext or key change");
    bob0.failCommit = false;
    check(signal::decrypt(bob0, "sender", 3, m0.body, plain, error) && plain == text && !bob0.havePre,
          "receive pins and consumes pre-key together");
    check(signal::decrypt(bob1, "sender", 3, m1.body, plain, error) && plain == text,
          "other device independently decrypts");
    Store mallory;
    // New identity, correctly formed ciphertext to Bob's fresh signed pre-key;
    // the first sender's pin must reject it even when cryptography is valid.
    signal::Bundle noOneTime = bob0.bundle(); noOneTime.hasPreKey = false;
    check(signal::initOutgoingSession(mallory, "bob", noOneTime, error), "attacker session fixture");
    signal::EncryptResult evil = signal::encrypt(mallory, "bob", text);
    check(evil.ok && !signal::decrypt(bob0, "sender", evil.type, evil.body, plain, error) && plain.empty(),
          "changed incoming identity rejected");

    GroupStore group; signal::SenderKeyDistribution dist; Bytes groupMsg;
    group.fail = true;
    check(!signal::createSenderKey(group, "group@g.us", "5511:1@s.whatsapp.net", dist, error) && group.states.empty(),
          "new group key persistence failure");
    group.fail = false;
    check(signal::createSenderKey(group, "group@g.us", "5511:1@s.whatsapp.net", dist, error), "group sender key created");
    const std::string groupName = signal::senderKeyName("group@g.us", "5511:1@s.whatsapp.net");
    const std::string groupBefore = signal::serializeSenderKeyState(group.states[groupName]);
    group.fail = true;
    check(!signal::encryptGroup(group, "group@g.us", "5511:1@s.whatsapp.net", text, groupMsg, error) && groupMsg.empty() &&
          signal::serializeSenderKeyState(group.states[groupName]) == groupBefore, "group ratchet commit failure");
    group.fail = false;
    check(signal::encryptGroup(group, "group@g.us", "5511:1@s.whatsapp.net", text, groupMsg, error), "group message fixture");
    GroupStore receiver;
    check(signal::processDistribution(receiver, "group@g.us", "5511:1@s.whatsapp.net", dist, error), "group distribution installed");
    const std::string storedKey = signal::senderKeyName("group@g.us", "5511:1@s.whatsapp.net");
    signal::SenderKeyState restored;
    const std::string serialized = signal::serializeSenderKeyState(receiver.states[storedKey]);
    check(signal::deserializeSenderKeyState(serialized, restored) && restored.signingKey.priv.empty() &&
          restored.signingKey.pub == receiver.states[storedKey].signingKey.pub, "received sender key survives restart");
    std::string legacy = serialized;
    const std::string::size_type marker = legacy.find(" - ");
    if (marker != std::string::npos) legacy.replace(marker, 3, "  ");
    check(signal::deserializeSenderKeyState(legacy, restored) && restored.signingKey.priv.empty(), "legacy received sender key recovers");
    check(!signal::deserializeSenderKeyState(serialized + " | 0 zz", restored), "corrupt sender key rejected");
    check(signal::deserializeSenderKeyState(serialized, receiver.states[storedKey]), "restore received sender key");
    receiver.fail = true;
    check(!signal::decryptGroup(receiver, "group@g.us", "5511:1@s.whatsapp.net", groupMsg, plain, error) && plain.empty(),
          "failed group receive commit exposes no plaintext");
    receiver.fail = false;
    check(signal::decryptGroup(receiver, "group@g.us", "5511:1@s.whatsapp.net", groupMsg, plain, error) && plain == text,
          "group receive succeeds after persistence recovers");
    group.throwLoad = true;
    check(!signal::createSenderKey(group, "group@g.us", "5511:1@s.whatsapp.net", dist, error), "group store exception caught");
    groupRotationChecks();
    std::printf("Signal identity and persistence tests: %s\n", fails ? "FAILED" : "PASS");
    return fails ? 1 : 0;
}
