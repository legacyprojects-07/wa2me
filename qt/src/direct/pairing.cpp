#include "pairing.h"
#include "proto_min.h"
#include "sha256.h"
#include "ed25519.h"
#include <sstream>

namespace wa { namespace pairing {
namespace {
struct Fields {
    Bytes a, b, c, d;
    bool seenA, seenB, seenC, seenD;
    uint64_t type;
    bool hasType;
    Fields() : seenA(false), seenB(false), seenC(false), seenD(false), type(0), hasType(false) {}
};

// Only the protobuf messages in this protocol are accepted. Reject duplicate
// security-critical fields instead of allowing different interpretations.
bool readFields(const Bytes &input, Fields &out, bool hmacEnvelope) {
    proto::Reader reader(input);
    proto::Field field;
    while (reader.next(field)) {
        if (hmacEnvelope && field.number == 3) {
            if (field.wireType != 0 || out.hasType) return false;
            out.hasType = true; out.type = field.varint;
        } else if (field.number >= 1 && field.number <= (hmacEnvelope ? 2U : 4U)) {
            if (field.wireType != 2) return false;
            Bytes *target = 0; bool *seen = 0;
            switch (field.number) {
            case 1: target = &out.a; seen = &out.seenA; break;
            case 2: target = &out.b; seen = &out.seenB; break;
            case 3: target = &out.c; seen = &out.seenC; break;
            default: target = &out.d; seen = &out.seenD; break;
            }
            if (*seen) return false;
            *seen = true; *target = field.bytes;
        }
    }
    return reader.ok();
}

bool readDeviceDetails(const Bytes &data, uint32_t &index) {
    proto::Reader reader(data);
    proto::Field field;
    bool seenIndex = false, seenDeviceType = false, seenAccountType = false;
    while (reader.next(field)) {
        if (field.number == 3) {
            if (field.wireType != 0 || seenIndex || field.varint > 0xffffffffULL) return false;
            seenIndex = true; index = uint32_t(field.varint);
        } else if (field.number == 4) {
            if (field.wireType != 0 || seenAccountType || field.varint != 0) return false;
            seenAccountType = true;
        } else if (field.number == 5) {
            // Hosted devices have different signature prefixes in newer clients.
            if (field.wireType != 0 || seenDeviceType || field.varint != 0) return false;
            seenDeviceType = true;
        }
    }
    return reader.ok() && seenIndex;
}

Bytes prefixed(uint8_t a, uint8_t b, const Bytes &first, const Bytes &second,
               const Bytes &third = Bytes()) {
    Bytes result;
    result.push_back(a); result.push_back(b);
    result.insert(result.end(), first.begin(), first.end());
    result.insert(result.end(), second.begin(), second.end());
    result.insert(result.end(), third.begin(), third.end());
    return result;
}

Bytes encodeAccount(const Bytes &details, const Bytes &accountKey,
                    const Bytes &accountSignature, const Bytes &deviceSignature,
                    bool includeKey) {
    proto::Writer writer;
    writer.fieldBytes(1, details);
    if (includeKey) writer.fieldBytes(2, accountKey);
    writer.fieldBytes(3, accountSignature);
    writer.fieldBytes(4, deviceSignature);
    return writer.bytes();
}

bool validDeviceJid(const std::string &jid) {
    const std::string suffix("@s.whatsapp.net");
    const size_t at = jid.find('@');
    if (at == std::string::npos || jid.substr(at) != suffix) return false;
    const size_t colon = jid.find(':');
    const size_t userEnd = colon == std::string::npos ? at : colon;
    if (userEnd == 0 || userEnd > 18 || userEnd > at) return false;
    for (size_t i = 0; i < userEnd; ++i)
        if (jid[i] < '0' || jid[i] > '9') return false;
    if (colon != std::string::npos) {
        if (colon >= at || at - colon < 2 || at - colon > 6) return false;
        unsigned device = 0;
        for (size_t i = colon + 1; i < at; ++i) {
            if (jid[i] < '0' || jid[i] > '9') return false;
            device = device * 10 + unsigned(jid[i] - '0');
        }
        if (device > 65535) return false;
    }
    return true;
}

bool fail(std::string &error, const char *message) { error = message; return false; }
} // namespace

bool validateAccount(const Bytes &encoded, const Bytes &identityPublic) {
    Fields account;
    uint32_t index = 0;
    if (identityPublic.size() != 32 || !readFields(encoded, account, false) ||
        !account.seenA || !account.seenB || !account.seenC || !account.seenD ||
        account.b.size() != 32 || account.c.size() != 64 || account.d.size() != 64 ||
        !readDeviceDetails(account.a, index)) return false;
    return crypto::xeddsaVerify(account.b, prefixed(6, 0, account.a, identityPublic), account.c) &&
           crypto::xeddsaVerify(identityPublic, prefixed(6, 1, account.a, identityPublic, account.b), account.d);
}

bool configure(const BinaryNode &iq, const Bytes &advSecret, const Bytes &identityPrivate,
               const Bytes &identityPublic, Result &out, std::string &error) {
    out = Result(); error.clear();
    if (advSecret.size() != 32 || identityPrivate.size() != 32 || identityPublic.size() != 32 ||
        crypto::x25519PublicFromPrivate(identityPrivate) != identityPublic)
        return fail(error, "invalid pairing credentials");
    if (iq.tag != "iq" || iq.attrOr("id").empty() || iq.attrOr("type") != "set")
        return fail(error, "invalid pairing stanza");
    const std::vector<const BinaryNode *> pairs = iq.childrenNamed("pair-success");
    if (pairs.size() != 1) return fail(error, "missing or duplicate pair-success");
    const std::vector<const BinaryNode *> ids = pairs[0]->childrenNamed("device-identity");
    const std::vector<const BinaryNode *> devices = pairs[0]->childrenNamed("device");
    if (ids.size() != 1 || devices.size() != 1 || ids[0]->contentType != BinaryNode::Content::Bytes)
        return fail(error, "missing or invalid device identity");
    const std::string jid = devices[0]->attrOr("jid");
    if (!validDeviceJid(jid))
        return fail(error, "invalid paired device jid");
    Fields envelope;
    if (!readFields(ids[0]->bytes, envelope, true) || !envelope.seenA || !envelope.seenB ||
        envelope.b.size() != 32 || (envelope.hasType && envelope.type != 0))
        return fail(error, "invalid or unsupported identity envelope");
    if (!crypto::constantTimeEquals(crypto::hmacSha256(advSecret, envelope.a), envelope.b))
        return fail(error, "pairing HMAC verification failed");
    Fields account;
    if (!readFields(envelope.a, account, false) || !account.seenA || !account.seenB ||
        !account.seenC || account.b.size() != 32 || account.c.size() != 64 || account.seenD)
        return fail(error, "invalid account identity");
    uint32_t index = 0;
    if (!readDeviceDetails(account.a, index)) return fail(error, "invalid or unsupported device details");
    const Bytes accountMessage = prefixed(6, 0, account.a, identityPublic);
    if (!crypto::xeddsaVerify(account.b, accountMessage, account.c))
        return fail(error, "account signature verification failed");
    const Bytes deviceMessage = prefixed(6, 1, account.a, identityPublic, account.b);
    const Bytes signature = crypto::xeddsaSign(identityPrivate, deviceMessage);
    if (signature.size() != 64) return fail(error, "device signature failed");
    std::ostringstream number;
    number << index;
    BinaryNode identity("device-identity");
    identity.setAttr("key-index", number.str());
    identity.setBytes(encodeAccount(account.a, account.b, account.c, signature, false));
    BinaryNode sign("pair-device-sign");
    sign.addChild(identity);
    BinaryNode reply("iq");
    reply.setAttr("to", "s.whatsapp.net");
    reply.setAttr("type", "result");
    reply.setAttr("id", iq.attrOr("id"));
    reply.addChild(sign);
    out.jid = jid;
    out.account = encodeAccount(account.a, account.b, account.c, signature, true);
    out.reply = reply;
    return true;
}
} }
