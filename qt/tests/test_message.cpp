// End-to-end test of the message layer (wa_message.cpp) against libsignal.
//
// The three-phase dance mirrors test_signal.cpp because a Signal session has
// to exist on both sides:
//
//   phase 1  test_message <vectors> <writeDir>
//              parses the server's key-response BinaryNode, generates our own
//              identity/pre-keys, encrypts "hello from qt" for Bob and writes
//              the stanza plus our public bundle.
//   phase 2  node qt/tests/verify_message.mjs <vectors> <writeDir>
//              libsignal decrypts our <enc>, then encrypts a reply as a
//              <message> stanza (including a deviceSentMessage copy).
//   phase 3  test_message <vectors> <writeDir> <readDir>
//              decrypts those stanzas and checks chat/text routing.
//
// Build:
//   g++ -std=c++17 -I qt/src/direct qt/tests/test_message.cpp qt/src/direct/{wa_message,wa_proto,signal,ed25519,sha256,x25519,aes_gcm,proto_min,binary_node,inflate}.cpp
//      -o /tmp/test_message

#include "binary_node.h"
#include "ed25519.h"
#include "message_test_store.h"
#include "sender_key.h"
#include "wa_message.h"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace wa;
using Bytes = std::vector<uint8_t>;

static Bytes hex(const std::string &h) {
    Bytes out;
    for (size_t i = 0; i + 1 < h.size(); i += 2)
        out.push_back(uint8_t(std::stoi(h.substr(i, 2), nullptr, 16)));
    return out;
}
static std::string toHex(const Bytes &b) { return crypto::toHex(b); }

static int pass = 0, fail = 0;
static void check(bool ok, const char *what, const std::string &extra = "") {
    if (ok) { pass++; return; }
    fail++;
    std::fprintf(stderr, "FAIL %s %s\n", what, extra.c_str());
}

static const std::string kMeJid = "919999999999@s.whatsapp.net";
static const std::string kBobJid = "5511@s.whatsapp.net";
static const std::string kBobDevice = "5511:0@s.whatsapp.net";
static const std::string kText = "hello from qt";

static std::string readFile(const std::string &path) {
    std::ifstream in(path);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// In-memory group sender-key store (the Qt client backs this with creds.json).
class MemSenderKeys : public signal::SenderKeyStore {
public:
    bool loadSenderKey(const std::string &name, signal::SenderKeyState &out) override {
        auto it = states.find(name);
        if (it == states.end()) return false;
        out = it->second;
        return true;
    }
    bool storeSenderKey(const std::string &name, const signal::SenderKeyState &state) override {
        if (fail) return false;
        states[name] = state;
        return true;
    }
    std::map<std::string, signal::SenderKeyState> states;
    bool fail = false;
};

// This test store models a shared transactional backend and can inject failure
// before any change. The Qt backend has its own separate implementation.
class TransactionStore : public test::TestStore {
public:
    MemSenderKeys *groups = nullptr;
    bool failCombined = false;
    bool failSession = false;
    bool commitSession(const std::string &address, const signal::Record &record,
                       const Bytes &key, bool remove, uint32_t id) override {
        return !failSession && test::TestStore::commitSession(address, record, key, remove, id);
    }
    bool commitSessionAndSenderKey(const std::string &address, const signal::Record &record,
                                   const Bytes &key, bool remove, uint32_t id,
                                   signal::SenderKeyStore &target, const std::string &name,
                                   const signal::SenderKeyState &state) override {
        if (failCombined || failSession || &target != groups) return false;
        if (!test::TestStore::commitSession(address, record, key, remove, id)) return false;
        groups->states[name] = state;
        return true;
    }
};

static const std::string kGroupJid = "120363041234567890@g.us";
static const std::string kPeerJid = "5511@s.whatsapp.net";

static void runDistributionTransactionChecks() {
    TransactionStore sender, receiver;
    const auto senderIdentity = signal::generateKeyPair();
    const auto receiverIdentity = signal::generateKeyPair();
    const auto signedKey = signal::generateKeyPair();
    const auto preKey = signal::generateKeyPair();
    sender.setIdentity(senderIdentity, 111);
    receiver.setIdentity(receiverIdentity, 222);
    signal::PreKeyRecord signedRecord; signedRecord.id = 5; signedRecord.pair = signedKey;
    receiver.addSignedPreKey(5, signedRecord);
    receiver.addPreKey(7, preKey);
    signal::Bundle bundle; bundle.identityKey = receiverIdentity.pub; bundle.registrationId = 222;
    bundle.signedPreKey.id = 5; bundle.signedPreKey.pair.pub = signedKey.pub;
    bundle.signedPreKey.signature = crypto::xeddsaSign(receiverIdentity.priv, signedKey.pub);
    bundle.hasPreKey = true; bundle.preKey.id = 7; bundle.preKey.pair.pub = preKey.pub;
    std::string error;
    check(signal::initOutgoingSession(sender, "receiver", bundle, error), "transaction sender session", error);
    MemSenderKeys peerKeys, receiverKeys; receiver.groups = &receiverKeys;
    signal::SenderKeyDistribution distribution;
    check(signal::createSenderKey(peerKeys, kGroupJid, kPeerJid, distribution, error), "transaction sender distribution", error);
    waproto::Message message; message.hasSenderKeyDistribution = true;
    message.senderKeyDistribution.groupId = kGroupJid;
    message.senderKeyDistribution.axolotl = signal::encodeDistribution(distribution);
    const signal::EncryptResult encrypted = signal::encrypt(sender, "receiver", waproto::padMessage(waproto::encodeMessage(message)));
    check(encrypted.ok && encrypted.type == 3, "transaction pre-key message", encrypted.error);
    BinaryNode node("message"); node.setAttr("from", kPeerJid); node.setAttr("id", "TX1");
    BinaryNode enc("enc"); enc.setAttr("type", "pkmsg"); enc.setBytes(encrypted.body); node.addChild(enc);
    messaging::IncomingMessage incoming;
    signal::KeyPair savedPre;
    const std::string address = signalAddress(kPeerJid);
    Bytes pin;
    check(!messaging::decryptMessageNode(receiver, node, kMeJid, incoming, error) &&
          !incoming.decrypted && receiver.loadPreKey(7, savedPre) &&
          !receiver.loadTrustedIdentity(address, pin), "missing group store does not commit Signal state");
    receiver.failCombined = true;
    check(!messaging::decryptMessageNode(receiver, &receiverKeys, node, kMeJid, incoming, error) &&
          !incoming.decrypted && incoming.text.empty() && receiver.loadPreKey(7, savedPre) &&
          !receiver.loadTrustedIdentity(address, pin) && receiver.loadSession(address).sessions.empty() &&
          receiverKeys.states.empty(), "combined failure preserves pre-key, pin, ratchet and sender key");
    receiver.failCombined = false;
    check(messaging::decryptMessageNode(receiver, &receiverKeys, node, kMeJid, incoming, error) &&
          incoming.receivedSenderKey && !receiver.loadPreKey(7, savedPre) &&
          receiver.loadTrustedIdentity(address, pin) && !receiver.loadSession(address).sessions.empty() &&
          receiverKeys.states.count(signal::senderKeyName(kGroupJid, kPeerJid)) == 1,
          "retry commits sender key and Signal state together", error);

    // Invalid padding must not advance a 1:1 ratchet either.
    TransactionStore other; other.setIdentity(receiverIdentity, 222);
    other.addSignedPreKey(5, signedRecord); other.addPreKey(7, preKey);
    TransactionStore badSender; badSender.setIdentity(senderIdentity, 111);
    check(signal::initOutgoingSession(badSender, "receiver", bundle, error), "bad padding fixture session");
    auto bad = signal::encrypt(badSender, "receiver", Bytes(1, 2));
    BinaryNode badNode("message"); badNode.setAttr("from", kPeerJid);
    BinaryNode badEnc("enc"); badEnc.setAttr("type", "pkmsg"); badEnc.setBytes(bad.body); badNode.addChild(badEnc);
    check(bad.ok && !messaging::decryptMessageNode(other, badNode, kMeJid, incoming, error) &&
          other.loadPreKey(7, savedPre) && !other.loadTrustedIdentity(address, pin) &&
          other.loadSession(address).sessions.empty(), "invalid payload does not commit Signal state");
}

// A plausible peer bundle: real Curve25519/XEdDSA keys, no private halves.
static messaging::DeviceBundle fakeBundle(const std::string &jid) {
    messaging::DeviceBundle d;
    d.jid = jid;
    const signal::KeyPair identity = signal::generateKeyPair();
    const signal::KeyPair signedPreKey = signal::generateKeyPair();
    const signal::KeyPair preKey = signal::generateKeyPair();
    d.bundle.identityKey = identity.pub;
    d.bundle.registrationId = 77;
    d.bundle.signedPreKey.id = 5;
    d.bundle.signedPreKey.pair.pub = signedPreKey.pub;
    d.bundle.signedPreKey.signature = crypto::xeddsaSign(identity.priv, signedPreKey.pub);
    d.bundle.preKey.id = 9;
    d.bundle.preKey.pair.pub = preKey.pub;
    d.bundle.hasPreKey = true;
    return d;
}

// Two devices belonging to one user must never share ratchet state or pins.
static void runMultiDeviceChecks(signal::Store &base) {
    test::TestStore store;
    store.setIdentity(base.ourIdentity(), base.ourRegistrationId());
    // A server-provided plaintext child must not masquerade as E2EE text,
    // including when it is supplied as a fallback to an invalid ciphertext.
    waproto::Message clear; clear.conversation = "forged plaintext";
    BinaryNode unencrypted("message");
    unencrypted.setAttr("from", "7711@s.whatsapp.net");
    unencrypted.addChild(BinaryNode("plaintext").setBytes(waproto::encodeMessage(clear)));
    messaging::IncomingMessage incoming;
    std::string clearError;
    check(!messaging::decryptMessageNode(store, unencrypted, kMeJid, incoming, clearError), "plaintext rejected as chat");
    BinaryNode invalid("enc"); invalid.setAttr("type", "msg"); invalid.setBytes(Bytes(1, 0));
    unencrypted.addChild(invalid);
    check(!messaging::decryptMessageNode(store, unencrypted, kMeJid, incoming, clearError), "no plaintext fallback after decrypt failure");
    const std::vector<messaging::DeviceBundle> bundles{
        fakeBundle("7711:0@s.whatsapp.net"), fakeBundle("7711:2@s.whatsapp.net")};
    messaging::SendPlan plan;
    std::string error;
    const bool built = messaging::buildTextStanza(store, kMeJid, "7711@s.whatsapp.net",
                                                  "two devices", "MULTI1", bundles, plan, error);
    check(built, "multi-device stanza", error);
    if (!built) return;
    const BinaryNode *participants = plan.stanza.child("participants");
    check(participants && participants->childrenNamed("to").size() == 2, "two encrypted recipients");
    const std::string a = signalAddress(bundles[0].jid), b = signalAddress(bundles[1].jid);
    signal::Record first = store.loadSession(a), second = store.loadSession(b);
    check(a != b && first.openSession() && second.openSession(), "separate sessions per device");
    check(first.openSession() && second.openSession() &&
          first.openSession()->remoteIdentityKey == bundles[0].bundle.identityKey &&
          second.openSession()->remoteIdentityKey == bundles[1].bundle.identityKey,
          "separate device identity keys");
    std::vector<messaging::DeviceBundle> replaced = bundles;
    replaced[1] = fakeBundle(bundles[1].jid);
    check(!messaging::buildTextStanza(store, kMeJid, "7711@s.whatsapp.net",
                                      "changed identity", "MULTI2", replaced, plan, error),
          "changed identity rejected with existing session");
}

// Group send/receive: stanza shape, distribution fan-out, skmsg round trip.
static void runGroupChecks(signal::Store &store) {
    std::string error;
    MemSenderKeys mine;

    const std::vector<messaging::DeviceBundle> bundles{
        fakeBundle("6611:0@s.whatsapp.net"), fakeBundle("5522:0@s.whatsapp.net"),
        fakeBundle(kMeJid)};

    messaging::GroupSendPlan plan;
    check(messaging::buildGroupTextStanza(store, mine, kMeJid, kGroupJid, "hi group",
                                          "GROUPID1", bundles, {}, plan, error),
          "build group stanza", error);
    check(plan.stanza.tag == "message", "group stanza tag");
    check(plan.stanza.attrOr("to") == kGroupJid, "group stanza recipient");
    check(plan.stanza.attrOr("type") == "text", "group stanza type");

    const BinaryNode *body = plan.stanza.child("enc");
    check(body != nullptr, "group body enc node");
    if (body) {
        check(body->attrOr("type") == "skmsg", "group body is an skmsg", body->attrOr("type"));
        check(body->bytes.size() > 40, "skmsg carries protobuf + signature");
    }

    const BinaryNode *participants = plan.stanza.child("participants");
    check(participants != nullptr, "distribution participants node");
    check(participants && participants->childrenNamed("to").size() == 3,
          "distribution sent to every device including our own");
    check(plan.distributedTo.size() == 3, "distributedTo lists the devices");
    check(plan.usedPreKey, "group distribution identifies pre-key messages");
    check(!plan.distribution.empty(), "distribution message serialized");

    // Every <to> must carry a Signal-encrypted sender-key distribution message.
    if (participants) {
        for (const BinaryNode *to : participants->childrenNamed("to")) {
            const BinaryNode *enc = to->child("enc");
            check(enc != nullptr && enc->attrOr("type") == "pkmsg",
                  "distribution wrapped in a Signal message");
        }
    }

    // Second send: devices in the sender-key memory are skipped, our own
    // devices always get the (idempotent) distribution message.
    std::set<std::string> already{plan.distributedTo[0], plan.distributedTo[1]};
    messaging::GroupSendPlan plan2;
    check(messaging::buildGroupTextStanza(store, mine, kMeJid, kGroupJid, "again", "GROUPID2",
                                          bundles, already, plan2, error),
          "build second group stanza", error);
    const BinaryNode *participants2 = plan2.stanza.child("participants");
    check(participants2 && participants2->childrenNamed("to").size() == 1,
          "sender-key memory suppresses repeat distributions");

    // The wire format must survive our own encoder.
    const Bytes wire = binary::encode(plan.stanza);
    check(binary::decode(wire).ok, "group stanza re-decodes");

    // Decoding a Message that carries a distribution message round-trips.
    {
        waproto::Message distMessage;
        distMessage.hasSenderKeyDistribution = true;
        distMessage.senderKeyDistribution.groupId = kGroupJid;
        distMessage.senderKeyDistribution.axolotl = plan.distribution;
        const Bytes encoded = waproto::encodeMessage(distMessage);
        waproto::Message parsed;
        check(waproto::decodeMessage(encoded, parsed), "distribution message encodes");
        check(parsed.hasSenderKeyDistribution, "distribution flag survives");
        check(parsed.senderKeyDistribution.groupId == kGroupJid, "group id survives");
        check(parsed.senderKeyDistribution.axolotl == plan.distribution, "skdm bytes survive");
    }

    // ── Inbound: another member's sender key + skmsg body ────────────────
    MemSenderKeys peer;
    signal::SenderKeyDistribution peerDist;
    check(signal::createSenderKey(peer, kGroupJid, kPeerJid, peerDist, error),
          "peer creates a sender key", error);

    MemSenderKeys ours;
    check(signal::processDistribution(ours, kGroupJid, kPeerJid, peerDist, error),
          "we install the peer distribution", error);

    waproto::Message peerMessage;
    peerMessage.conversation = "hello from the group";
    Bytes skmsg;
    check(signal::encryptGroup(peer, kGroupJid, kPeerJid,
                               waproto::padMessage(waproto::encodeMessage(peerMessage)), skmsg,
                               error),
          "peer encrypts a group message", error);

    BinaryNode inbound("message");
    inbound.setAttr("from", kGroupJid);
    inbound.setAttr("participant", kPeerJid);
    inbound.setAttr("id", "GRPIN1");
    inbound.setAttr("t", "1700000000");
    BinaryNode enc("enc");
    enc.setAttr("type", "skmsg");
    enc.setAttr("v", "2");
    enc.setBytes(skmsg);
    inbound.addChild(enc);

    const binary::DecodeResult onWire = binary::decode(binary::encode(inbound));
    check(onWire.ok, "inbound group stanza re-decodes", onWire.error);

    messaging::IncomingMessage incoming;
    const std::string groupName = signal::senderKeyName(kGroupJid, kPeerJid);
    const std::string beforeReceive = signal::serializeSenderKeyState(ours.states[groupName]);
    ours.fail = true;
    check(!messaging::decryptMessageNode(store, &ours, onWire.node, kMeJid, incoming, error) &&
          !incoming.decrypted && signal::serializeSenderKeyState(ours.states[groupName]) == beforeReceive,
          "group message commit failure leaves ratchet unchanged");
    ours.fail = false;
    check(messaging::decryptMessageNode(store, &ours, onWire.node, kMeJid, incoming, error),
          "decrypt inbound group message", error);
    check(incoming.text == "hello from the group", "group text decrypted", incoming.text);
    check(incoming.isGroup, "routed as a group message");
    check(incoming.chatJid == kGroupJid, "chat is the group", incoming.chatJid);
    check(incoming.senderJid == kPeerJid, "sender is the participant", incoming.senderJid);
    check(!incoming.fromMe, "not from us");
    Bytes invalidGroup;
    check(signal::encryptGroup(peer, kGroupJid, kPeerJid, Bytes(1, 2), invalidGroup, error),
          "invalid group payload fixture", error);
    BinaryNode invalidNode("message"); invalidNode.setAttr("from", kGroupJid);
    invalidNode.setAttr("participant", kPeerJid);
    BinaryNode invalidEnc("enc"); invalidEnc.setAttr("type", "skmsg"); invalidEnc.setBytes(invalidGroup);
    invalidNode.addChild(invalidEnc);
    const std::string afterReceive = signal::serializeSenderKeyState(ours.states[groupName]);
    check(!messaging::decryptMessageNode(store, &ours, invalidNode, kMeJid, incoming, error) &&
          signal::serializeSenderKeyState(ours.states[groupName]) == afterReceive,
          "invalid group payload does not commit ratchet");

    // Same stanza without a sender-key store must fail cleanly, not crash.
    messaging::IncomingMessage noStore;
    const bool withoutStore =
        messaging::decryptMessageNode(store, onWire.node, kMeJid, noStore, error);
    check(!withoutStore, "skmsg without a sender-key store is rejected", error);

    // Group metadata request/response.
    const BinaryNode iq = messaging::buildGroupMetadataRequest("IQ1", kGroupJid);
    check(iq.attrOr("xmlns") == "w:g2", "metadata iq namespace");
    check(iq.attrOr("type") == "get", "metadata iq type");
    check(iq.attrOr("to") == kGroupJid, "metadata iq target");
    const BinaryNode *query = iq.child("query");
    check(query != nullptr, "metadata iq has <query/>");
    if (query) check(query->attrOr("request") == "interactive", "metadata iq asks interactive");

    BinaryNode result("iq");
    result.setAttr("type", "result");
    BinaryNode group("group");
    group.setAttr("id", kGroupJid);
    group.setAttr("subject", "Qt test group");
    group.setAttr("addressing_mode", "pn");
    for (const char *member : {kPeerJid.c_str(), "5522@s.whatsapp.net"}) {
        BinaryNode p("participant");
        p.setAttr("jid", member);
        group.addChild(p);
    }
    result.addChild(group);

    messaging::GroupInfo info;
    check(messaging::parseGroupMetadata(result, info, error), "parse group metadata", error);
    check(info.subject == "Qt test group", "group subject", info.subject);
    check(info.participants.size() == 2, "participants parsed");
    check(info.addressingMode == "pn", "addressing mode parsed");

    // An error reply must be reported, not silently ignored.
    BinaryNode failure("iq");
    failure.setAttr("type", "error");
    BinaryNode errNode("error");
    errNode.setAttr("code", "403");
    errNode.setAttr("text", "not-a-member");
    failure.addChild(errNode);
    messaging::GroupInfo failed;
    check(!messaging::parseGroupMetadata(failure, failed, error), "group error reported");
    check(error.find("not-a-member") != std::string::npos, "error text propagated", error);

    // ── Group administration stanzas (Baileys groups.js shapes) ──────────
    {
        // create: <iq type=set to="@g.us"><create subject key><participant/>…</create></iq>
        const BinaryNode create = messaging::buildGroupCreateRequest(
            "IQC", "Qt admins", {kPeerJid, "5522@s.whatsapp.net"}, "KEY123");
        check(create.attrOr("type") == "set" && create.attrOr("xmlns") == "w:g2",
              "create iq type/ns");
        check(create.attrOr("to") == "@g.us", "create iq goes to @g.us");
        const BinaryNode *createNode = create.child("create");
        check(createNode != nullptr, "create has <create>");
        if (createNode) {
            check(createNode->attrOr("subject") == "Qt admins", "create subject attr");
            check(createNode->attrOr("key") == "KEY123", "create key attr");
            check(createNode->childrenNamed("participant").size() == 2,
                  "create participants");
        }

        // The stanza must survive the wire codec unchanged.
        const auto encoded = wa::binary::encode(create);
        const auto decoded = wa::binary::decode(encoded);
        check(decoded.ok, "create stanza decodes", decoded.error);
        check(decoded.ok && decoded.node.child("create") != nullptr,
              "create stanza keeps <create>");
        check(decoded.ok && decoded.node.attrOr("xmlns") == "w:g2",
              "create stanza keeps xmlns");

        // leave: <iq type=set to="@g.us"><leave><group id/></leave></iq>
        const BinaryNode leave = messaging::buildGroupLeaveRequest("IQL", kGroupJid);
        const BinaryNode *leaveNode = leave.child("leave");
        check(leaveNode && leaveNode->child("group") &&
                  leaveNode->child("group")->attrOr("id") == kGroupJid,
              "leave names the group");
        check(leave.attrOr("to") == "@g.us", "leave goes to @g.us");

        // subject: text content, not an attribute.
        const BinaryNode subject =
            messaging::buildGroupSubjectRequest("IQS", kGroupJid, "New name");
        const BinaryNode *subjectNode = subject.child("subject");
        check(subjectNode && subjectNode->contentType == BinaryNode::Content::Text &&
                  subjectNode->text == "New name",
              "subject carries text content");

        // description: set (id + prev + <body>) and delete (delete=true).
        const BinaryNode desc = messaging::buildGroupDescriptionRequest(
            "IQD", kGroupJid, "Rules", "PREV1", "DESC2");
        const BinaryNode *descNode = desc.child("description");
        check(descNode && descNode->attrOr("id") == "DESC2" &&
                  descNode->attrOr("prev") == "PREV1",
              "description id/prev");
        check(descNode && descNode->child("body") &&
                  descNode->child("body")->text == "Rules",
              "description body");
        const BinaryNode descDelete = messaging::buildGroupDescriptionRequest(
            "IQD2", kGroupJid, "", "PREV1", "");
        const BinaryNode *delNode = descDelete.child("description");
        check(delNode && delNode->attrOr("delete") == "true" && !delNode->child("body"),
              "description delete");

        // participants: <add><participant jid/>…</add>
        const BinaryNode add = messaging::buildGroupParticipantsRequest(
            "IQA", kGroupJid, messaging::GroupAdd, {kPeerJid});
        const BinaryNode *addNode = add.child("add");
        check(addNode && addNode->childrenNamed("participant").size() == 1,
              "add participant node");
        check(addNode && addNode->childrenNamed("participant")[0]->attrOr("jid") == kPeerJid,
              "add participant jid");
        check(messaging::groupActionTag(messaging::GroupPromote) ==
                      std::string("promote"),
              "promote tag");
        messaging::GroupAction parsedAction = messaging::GroupAdd;
        check(messaging::parseGroupAction("demote", parsedAction) &&
                  parsedAction == messaging::GroupDemote,
              "action names parse");

        // Replies: per-participant status, "200" when the error attr is absent.
        BinaryNode addReply("iq");
        addReply.setAttr("type", "result");
        BinaryNode addReplyNode("add");
        BinaryNode okParticipant("participant");
        okParticipant.setAttr("jid", kPeerJid);
        BinaryNode rejectedParticipant("participant");
        rejectedParticipant.setAttr("jid", "5522@s.whatsapp.net");
        rejectedParticipant.setAttr("error", "403");
        addReplyNode.addChild(okParticipant);
        addReplyNode.addChild(rejectedParticipant);
        addReply.addChild(addReplyNode);

        std::vector<messaging::ParticipantChange> changes;
        check(messaging::parseGroupParticipantsResult(addReply, messaging::GroupAdd,
                                                      changes, error),
              "participants reply parses", error);
        check(changes.size() == 2, "both participants reported");
        check(changes.size() == 2 && changes[0].ok() && !changes[1].ok(),
              "per-participant status");
        check(changes.size() == 2 && changes[1].status == "403",
              "error code kept", changes.size() == 2 ? changes[1].status : "");

        BinaryNode addError("iq");
        addError.setAttr("type", "error");
        BinaryNode errNode2("error");
        errNode2.setAttr("code", "401");
        errNode2.setAttr("text", "not-authorized");
        addError.addChild(errNode2);
        changes.clear();
        check(!messaging::parseGroupParticipantsResult(
                  addError, messaging::GroupAdd, changes, error),
              "participants iq error is fatal");
        check(error.find("not-authorized") != std::string::npos,
              "participants error text", error);

        // create reply.
        BinaryNode created("iq");
        created.setAttr("type", "result");
        BinaryNode createdGroup("group");
        createdGroup.setAttr("id", kGroupJid);
        createdGroup.setAttr("subject", "Qt admins");
        BinaryNode mine("participant");
        mine.setAttr("jid", kMeJid);
        createdGroup.addChild(mine);
        created.addChild(createdGroup);
        messaging::GroupInfo createdInfo;
        check(messaging::parseGroupCreated(created, createdInfo, error),
              "create reply parses", error);
        check(createdInfo.jid == kGroupJid && createdInfo.subject == "Qt admins",
              "created group id/subject");
        check(!messaging::parseGroupCreated(addError, createdInfo, error),
              "create error is reported");

        // invite request + reply, revoke uses type=set.
        const BinaryNode inviteGet = messaging::buildGroupInviteRequest("IQI", kGroupJid, false);
        check(inviteGet.attrOr("type") == "get" && inviteGet.child("invite"),
              "invite query");
        const BinaryNode inviteRevoke =
            messaging::buildGroupInviteRequest("IQI2", kGroupJid, true);
        check(inviteRevoke.attrOr("type") == "set", "invite revoke is a set");

        BinaryNode inviteReply("iq");
        inviteReply.setAttr("type", "result");
        BinaryNode inviteNode("invite");
        inviteNode.setAttr("code", "ABC123");
        inviteReply.addChild(inviteNode);
        std::string code;
        check(messaging::parseGroupInviteCode(inviteReply, code, error),
              "invite code parses", error);
        check(code == "ABC123", "invite code value", code);

        // accept invite: <iq type=set to="@g.us"><invite code/></iq>
        const BinaryNode accept = messaging::buildGroupAcceptInviteRequest("IQJ", "ABC123");
        check(accept.attrOr("to") == "@g.us" && accept.child("invite") &&
                  accept.child("invite")->attrOr("code") == "ABC123",
              "accept invite stanza");
        BinaryNode acceptReply("iq");
        acceptReply.setAttr("type", "result");
        BinaryNode accepted("group");
        accepted.setAttr("jid", kGroupJid);
        acceptReply.addChild(accepted);
        std::string joined;
        check(messaging::parseGroupAcceptInvite(acceptReply, joined, error),
              "accept invite parses", error);
        check(joined == kGroupJid, "joined group jid", joined);
    }
}

static const BinaryNode *firstToNode(const BinaryNode &stanza) {
    const BinaryNode *participants = stanza.child("participants");
    if (!participants) return nullptr;
    for (const BinaryNode *to : participants->childrenNamed("to")) return to;
    return nullptr;
}

int main(int argc, char **argv) {
    const std::string vectorsPath = argc > 1 ? argv[1] : "qt/tests/message_vectors.txt";
    const std::string writeDir = argc > 2 ? argv[2] : "/tmp";
    const std::string readDir = argc > 3 ? argv[3] : std::string();

    std::ifstream in(vectorsPath);
    if (!in) { std::fprintf(stderr, "cannot open %s\n", vectorsPath.c_str()); return 2; }

    Bytes bundleFrame;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ss(line);
        std::string kind;
        ss >> kind;
        if (kind == "KEYRESP") {
            std::string frameHex;
            ss >> frameHex;
            bundleFrame = hex(frameHex);
        }
    }
    if (bundleFrame.empty()) {
        std::fprintf(stderr, "no KEYRESP vector\n");
        return 2;
    }

    test::TestStore store;

    if (readDir.empty()) {
        // ── Phase 1: our keys, parse the bundle, encrypt for Bob ──────────
        const signal::KeyPair identity = signal::generateKeyPair();
        const signal::KeyPair signedPreKey = signal::generateKeyPair();
        const signal::KeyPair preKey = signal::generateKeyPair();
        const Bytes signature = crypto::xeddsaSign(identity.priv, signedPreKey.pub);

        store.setIdentity(identity, 1234);
        store.addSignedPreKey(5, signal::PreKeyRecord{5, signedPreKey, signature});
        store.addPreKey(4242, preKey);

        // The key response arrives as a full BinaryNode frame off the wire.
        const binary::DecodeResult decoded = binary::decode(bundleFrame);
        check(decoded.ok, "decode key-response frame", decoded.error);
        if (!decoded.ok) return 1;

        std::vector<messaging::DeviceBundle> bundles;
        std::string error;
        check(messaging::parseKeyResponse(decoded.node, bundles, error),
              "parse key response", error);
        check(bundles.size() == 1, "one device bundle");
        if (bundles.empty()) return 1;

        const auto &db = bundles.front();
        check(db.jid == kBobJid, "device jid (device 0 has no suffix)", db.jid);
        check(db.bundle.identityKey.size() == 33, "identity key prefixed");
        check(db.bundle.signedPreKey.pair.pub.size() == 33, "signed pre-key prefixed");
        check(db.bundle.signedPreKey.signature.size() == 64, "signed pre-key signature");
        check(db.bundle.hasPreKey, "one-time pre-key present");
        check(db.bundle.registrationId != 0, "registration id parsed");
        check(!db.bundle.signedPreKey.pair.priv.size(), "bundles carry no private keys");

        messaging::SendPlan plan;
        check(messaging::buildTextStanza(store, kMeJid, kBobJid, kText, "MSGID1", bundles,
                                         plan, error),
              "build text stanza", error);
        check(plan.stanza.tag == "message", "stanza tag");
        check(plan.stanza.attrOr("type") == "text", "stanza type");
        check(plan.stanza.attrOr("to") == kBobJid, "stanza recipient");
        check(plan.stanza.attrOr("id") == "MSGID1", "stanza id");
        check(plan.deviceCount == 1, "device count");
        check(plan.usedPreKey, "first message is a pre-key message");

        const BinaryNode *to = firstToNode(plan.stanza);
        check(to != nullptr, "participant node");
        if (to) {
            check(to->attrOr("jid") == kBobJid, "participant jid");
            const BinaryNode *enc = to->child("enc");
            check(enc != nullptr, "enc node");
            if (enc) {
                check(enc->attrOr("v") == "2", "enc v=2");
                check(enc->attrOr("type") == "pkmsg", "enc type pkmsg");
                check(enc->bytes.size() > 32, "ciphertext non-empty");
            }
        }

        // The wire frame must survive our own encoder (this is what sendNode sends).
        const Bytes wire = binary::encode(plan.stanza);
        const binary::DecodeResult roundTrip = binary::decode(wire);
        check(roundTrip.ok, "stanza re-decodes", roundTrip.error);

        // Second send on the same session must be a plain whisper message.
        messaging::SendPlan plan2;
        check(messaging::buildTextStanza(store, kMeJid, kBobJid, "second", "MSGID2", bundles,
                                         plan2, error),
              "second stanza", error);
        check(plan2.usedPreKey, "pre-key repeated until the peer answers (libsignal)");

        // Own-device copies get the deviceSentMessage wrapper.
        BinaryNode wrapped;
        bool wrappedPreKey = false;
        waproto::Message textMsg;
        textMsg.conversation = kText;
        check(messaging::encryptForDevice(store, bundles.front(), textMsg, true, kBobJid,
                                          wrapped, wrappedPreKey, error),
              "encrypt wrapped", error);
        check(wrapped.tag == "to" && wrapped.child("enc") != nullptr, "wrapped node shape");
        check(wrappedPreKey, "wrapped copy also uses the pre-key message");

        runGroupChecks(store);
        runMultiDeviceChecks(store);
        runDistributionTransactionChecks();

        std::ofstream out(writeDir + "/cpp_message.txt");
        out << "CPPSTANZA " << toHex(wire) << "\n";
        out << "CPPWRAPPED " << toHex(binary::encode(wrapped)) << "\n";
        out << "CPPIDENTITY " << toHex(identity.priv) << " " << toHex(identity.pub) << " 1234\n";
        out << "CPPSIGNED 5 " << toHex(signedPreKey.pub) << " " << toHex(signature) << "\n";
        out << "CPPPREKEY 4242 " << toHex(preKey.pub) << "\n";
        out.close();
        store.save(writeDir + "/cpp_message_store.txt");

        std::printf("\n=== Message layer (phase 1: build) ===\n");
        std::printf("%d passed, %d failed\n", pass, fail);
        std::printf("%s\n", fail == 0 ? "MESSAGE BUILD OK" : "MESSAGE BUILD FAILED");
        return fail == 0 ? 0 : 1;
    }

    // ── Phase 3: decrypt what libsignal sent us ──────────────────────────
    store.load(readDir + "/cpp_message_store.txt");

    const std::string stanzaHex = readFile(readDir + "/node_message.txt");
    check(!stanzaHex.empty(), "node message exists");
    if (fail) return 1;

    std::istringstream lines(stanzaHex);
    std::string kind, hexPayload;
    std::getline(lines, kind, ' ');
    std::getline(lines, hexPayload, '\n');
    check(kind == "NODESTANZA", "node stanza kind", kind);

    const binary::DecodeResult decoded = binary::decode(hex(hexPayload));
    check(decoded.ok, "decode node stanza", decoded.error);
    if (!decoded.ok) return 1;

    messaging::IncomingMessage msg;
    std::string error;
    check(messaging::decryptMessageNode(store, decoded.node, kMeJid, msg, error),
          "decrypt node message", error);
    check(msg.decrypted, "message decrypted");
    check(msg.chatJid == kBobJid, "chat jid", msg.chatJid);
    check(msg.senderJid == kBobJid, "sender jid", msg.senderJid);
    check(!msg.fromMe, "not from me");
    check(msg.id == "NODE1", "message id", msg.id);
    check(msg.text == "hello from node", "message text", msg.text);
    check(msg.timestamp == 1700001234ULL, "timestamp");

    // A second stanza from the same session (plain whisper message).
    std::string hex2;
    {
        std::istringstream rest(readFile(readDir + "/node_message2.txt"));
        std::string k2;
        std::getline(rest, k2, ' ');
        std::getline(rest, hex2, '\n');
    }
    if (!hex2.empty()) {
        const binary::DecodeResult d2 = binary::decode(hex(hex2));
        check(d2.ok, "decode second stanza", d2.error);
        if (d2.ok) {
            messaging::IncomingMessage msg2;
            check(messaging::decryptMessageNode(store, d2.node, kMeJid, msg2, error),
                  "decrypt second stanza", error);
            check(msg2.text == "second from node", "second text", msg2.text);
        }
    }

    // deviceSentMessage wrapper: our own device copy carries the real chat.
    const std::string wrappedHex = readFile(readDir + "/node_wrapped.txt");
    if (!wrappedHex.empty()) {
        std::istringstream ws(wrappedHex);
        std::string k3, payload;
        std::getline(ws, k3, ' ');
        std::getline(ws, payload, '\n');
        const binary::DecodeResult d3 = binary::decode(hex(payload));
        check(d3.ok, "decode wrapped stanza", d3.error);
        if (d3.ok) {
            messaging::IncomingMessage msg3;
            check(messaging::decryptMessageNode(store, d3.node, kMeJid, msg3, error),
                  "decrypt wrapped stanza", error);
            check(msg3.text == "hello from qt", "wrapped inner text", msg3.text);
            check(msg3.chatJid == kBobJid, "wrapped destination jid", msg3.chatJid);
        }
    }

    std::printf("\n=== Message layer (phase 3: decrypt) ===\n");
    std::printf("%d passed, %d failed\n", pass, fail);
    std::printf("%s\n", fail == 0 ? "MESSAGE DECRYPT OK" : "MESSAGE DECRYPT FAILED");
    return fail == 0 ? 0 : 1;
}
