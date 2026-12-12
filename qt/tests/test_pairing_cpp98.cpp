#include "pairing.h"
#include "proto_min.h"
#include "sha256.h"
#include "ed25519.h"
#include <cstdio>
#include <fstream>
#include <string>

using namespace wa;
typedef pairing::Bytes Bytes;
static int failures = 0;
static void check(bool ok, const char *name) {
    if (!ok) { std::fprintf(stderr, "FAIL pairing: %s\n", name); ++failures; }
}
static Bytes concat(const Bytes &a, const Bytes &b) {
    Bytes r = a; r.insert(r.end(), b.begin(), b.end()); return r;
}
static BinaryNode makeIq(const Bytes &envelope) {
    BinaryNode id("device-identity"); id.setBytes(envelope);
    BinaryNode device("device"); device.setAttr("jid", "12345:1@s.whatsapp.net");
    BinaryNode pair("pair-success"); pair.addChild(id).addChild(device);
    BinaryNode iq("iq"); iq.setAttr("id", "test-1"); iq.setAttr("type", "set"); iq.addChild(pair);
    return iq;
}
static Bytes makeEnvelope(const Bytes &account, const Bytes &secret, int type) {
    proto::Writer w; w.fieldBytes(1, account); w.fieldBytes(2, crypto::hmacSha256(secret, account));
    if (type >= 0) w.fieldVarint(3, type);
    return w.bytes();
}
static Bytes makeAccount(const Bytes &device, const Bytes &accountPriv, const Bytes &accountPub,
                         const Bytes &identityPub, bool validSig) {
    Bytes msg; msg.push_back(6); msg.push_back(0); msg = concat(concat(msg, device), identityPub);
    Bytes sig = crypto::xeddsaSign(accountPriv, msg);
    if (!validSig) sig[0] ^= 1;
    proto::Writer w; w.fieldBytes(1, device); w.fieldBytes(2, accountPub); w.fieldBytes(3, sig);
    return w.bytes();
}
static bool configure(const BinaryNode &iq, const Bytes &secret, const Bytes &priv, const Bytes &pub,
                      pairing::Result &result) {
    std::string error; return pairing::configure(iq, secret, priv, pub, result, error);
}
int main(int argc, char **argv) {
    Bytes priv(32, 0x44), secret(32, 0x66), accountPriv(32, 0x11);
    Bytes pub = crypto::x25519PublicFromPrivate(priv), accountPub = crypto::x25519PublicFromPrivate(accountPriv);
    proto::Writer d; d.fieldVarint(1, 3); d.fieldVarint(2, 1234); d.fieldVarint(3, 7);
    Bytes account = makeAccount(d.bytes(), accountPriv, accountPub, pub, true);
    Bytes envelope = makeEnvelope(account, secret, -1);
    BinaryNode iq = makeIq(envelope);
    pairing::Result r;
    check(configure(iq, secret, priv, pub, r), "valid E2EE account");
    check(r.jid == "12345:1@s.whatsapp.net" && !r.account.empty(), "paired identity and account");
    check(pairing::validateAccount(r.account, pub), "stored signatures validate");
    Bytes damagedAccount = r.account; damagedAccount[damagedAccount.size() - 1] ^= 1;
    check(!pairing::validateAccount(damagedAccount, pub), "damaged stored device signature");
    check(!pairing::validateAccount(r.account, Bytes(32, 7)), "stored account identity mismatch");
    const BinaryNode *sign = r.reply.child("pair-device-sign");
    const BinaryNode *node = sign ? sign->child("device-identity") : 0;
    check(node && node->attrOr("key-index") == "7" && r.reply.attrOr("id") == "test-1", "reply envelope");
    Bytes tampered = envelope; tampered[tampered.size()-1] ^= 1;
    check(!configure(makeIq(tampered), secret, priv, pub, r) && r.jid.empty() && r.account.empty(), "tampered HMAC fails closed");
    check(!configure(makeIq(envelope), Bytes(32, 9), priv, pub, r), "wrong secret");
    check(!configure(makeIq(envelope), secret, priv, Bytes(32, 9), r), "mismatched identity keys");
    check(!configure(makeIq(makeEnvelope(makeAccount(d.bytes(), accountPriv, accountPub, pub, false), secret, -1)), secret, priv, pub, r), "wrong account signature");
    check(!configure(makeIq(makeEnvelope(account, secret, 1)), secret, priv, pub, r), "hosted account rejected");
    proto::Writer hosted; hosted.fieldVarint(3, 7); hosted.fieldVarint(5, 1);
    check(!configure(makeIq(makeEnvelope(makeAccount(hosted.bytes(), accountPriv, accountPub, pub, true), secret, -1)), secret, priv, pub, r), "hosted device rejected");
    proto::Writer noIndex; noIndex.fieldVarint(1, 1);
    check(!configure(makeIq(makeEnvelope(makeAccount(noIndex.bytes(), accountPriv, accountPub, pub, true), secret, -1)), secret, priv, pub, r), "missing key index");
    BinaryNode bad = iq; bad.children[0].children[1].setAttr("jid", "x@evil.invalid");
    check(!configure(bad, secret, priv, pub, r), "invalid jid");
    bad = iq; bad.children[0].children[1].setAttr("jid", "abc:1@s.whatsapp.net");
    check(!configure(bad, secret, priv, pub, r), "non-numeric jid");
    bad = iq; bad.children[0].children[1].setAttr("jid", "123:999999999999999999@s.whatsapp.net");
    check(!configure(bad, secret, priv, pub, r), "oversized device id");
    bad = iq; bad.addChild(bad.children[0]);
    check(!configure(bad, secret, priv, pub, r), "duplicate pair-success");
    proto::Writer dup; dup.fieldBytes(1, account); dup.fieldBytes(1, account); dup.fieldBytes(2, crypto::hmacSha256(secret, account));
    check(!configure(makeIq(dup.bytes()), secret, priv, pub, r), "duplicate envelope fields");
    Bytes malformed = envelope; malformed.push_back(0x80);
    check(!configure(makeIq(malformed), secret, priv, pub, r), "malformed trailing field");
    if (argc == 3) {
        std::ifstream in(argv[1]); std::string a,b,c,e;
        in >> a >> b >> c >> e;
        Bytes extPriv = crypto::fromHex(a), extPub = crypto::fromHex(b), extSecret = crypto::fromHex(c), extEnvelope = crypto::fromHex(e);
        pairing::Result external;
        bool ok = in && configure(makeIq(extEnvelope), extSecret, extPriv, extPub, external);
        check(ok, "Baileys fixture");
        if (ok) {
            const BinaryNode *p = external.reply.child("pair-device-sign");
            const BinaryNode *i = p ? p->child("device-identity") : 0;
            std::ofstream output(argv[2]);
            output << crypto::toHex(external.account) << '\n' << (i ? crypto::toHex(i->bytes) : "") << '\n';
            check(output.good() && i, "interop output");
        }
    }
    std::printf("Pairing core: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
