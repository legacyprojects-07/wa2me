// Qt runtime exercise of the real credentials stores and IQ callback. This is
// deliberately offline; it does not assert live server or filesystem crash safety.
// Include the implementation so the test can use the private nested store types.
#include "../src/direct/whatsapp_direct.cpp"
#include <QCoreApplication>
#include <QTemporaryFile>
#include <QEventLoop>
#include <QSslCertificate>
#include <cstdio>
#include "test_qt_websocket.h"
#include "test_qt_direct_events.h"
int qtWebSocketFailures();

using namespace wa;
static int failures = 0;
static void check(bool ok, const char *name) {
    if (!ok) { std::fprintf(stderr, "FAIL Qt direct runtime: %s\n", name); ++failures; }
}
class WhatsAppDirectTestAccess {
public:
    static void cacheIdentity(WhatsAppDirect &w, char id) { w.m_identityPub = QByteArray(32, id); w.m_hasMe = true; }
    static void restoreCache(WhatsAppDirect &w) { w.restoreHistoryCache(); }
    static void saveCache(WhatsAppDirect &w) { w.saveHistoryCache(); }
    static QString cachePath(WhatsAppDirect &w) { return w.historyCachePath(); }
    static void cacheLive(WhatsAppDirect &w, const waproto::WebMessageInfo &m, const std::string &jid) { w.cacheMessage(m, jid); }
    static bool cacheWritable(WhatsAppDirect &w) { return w.m_historyCacheWritable; }
    static void applyHistory(WhatsAppDirect &w, const history::SyncData &data) { w.applyHistorySync(data, 1, 42); }
    static void inlineHistory(WhatsAppDirect &w, const waproto::HistorySyncNotification &note) { w.downloadHistory(note); }
    static bool hasMedia(const WhatsAppDirect &w, const QString &chat, const QString &id) {
        return w.m_mediaIndex.contains(chat + QChar(0) + id);
    }
    static void generate(WhatsAppDirect &w) { w.generateNewCredentials(); }
    // Simulate a filesystem failure without changing account context.
    static void forcePath(WhatsAppDirect &w, const QString &path) { w.m_credsPath = path; }
    static bool load(WhatsAppDirect &w) { return w.loadCredentials(); }
    static signal::Store &store(WhatsAppDirect &w) { return *w.m_store; }
    static signal::SenderKeyStore &groups(WhatsAppDirect &w) { return *w.m_senderKeys; }
    static void handle(WhatsAppDirect &w, const BinaryNode &n) { w.handleNode(n); }
    static void disconnected(WhatsAppDirect &w) { w.onDisconnected(); }
    static void pending(WhatsAppDirect &w, const QString &id, quint32 last) {
        w.m_pendingPreKeyUploadId = id; w.m_pendingPreKeyUploadLast = last;
        w.m_preKeyUploadTimer.start();
    }
    static bool uploadTimer(const WhatsAppDirect &w) { return w.m_preKeyUploadTimer.isActive(); }
    static bool reconnectTimer(const WhatsAppDirect &w) { return w.m_reconnectTimer.isActive(); }
    static void timeoutUpload(WhatsAppDirect &w) { w.onPreKeyUploadTimeout(); }
    static void fakeConnected(WhatsAppDirect &w) {
        if (w.m_meJid.isEmpty()) w.m_meJid = "999:1@s.whatsapp.net";
        w.m_connected = true;
        w.m_handshakeDone = true; w.m_manualDisconnect = false;
    }
    static void upload(WhatsAppDirect &w) { w.uploadPreKeys(); }
    static void clearPreKeys(WhatsAppDirect &w) { w.m_preKeys = QJsonArray(); }
    static int preKeyCount(const WhatsAppDirect &w) { return w.m_preKeys.size(); }
    static quint32 nextPreKey(const WhatsAppDirect &w) { return w.m_nextPreKeyId; }
    static QtWsSocket &socket(WhatsAppDirect &w) { return w.m_socket; }
    static void useTestTransport(WhatsAppDirect &w) {
        QObject::disconnect(&w.m_socket, SIGNAL(connected()), &w, SLOT(onConnected()));
        QObject::disconnect(&w.m_socket, SIGNAL(binaryMessageReceived(QByteArray)), &w, SLOT(onBinaryMessage(QByteArray)));
        delete w.m_noise; w.m_noise = new noise::NoiseHandler(Bytes(32, 1), Bytes(32, 2));
        w.m_noise->finishInit();
    }
    static bool startLoopbackUpload(WhatsAppDirect &w) {
        w.m_connected = true; w.m_handshakeDone = true; w.m_manualDisconnect = false;
        w.uploadPreKeys();
        return !w.m_pendingPreKeyUploadId.isEmpty() && w.m_preKeyUploadTimer.isActive() &&
               w.m_lastUploadedPreKeyId == 0;
    }
    static void beginPairingLoopback(WhatsAppDirect &w) {
        w.m_connected = true; w.m_handshakeDone = true; w.m_manualDisconnect = false;
        BinaryNode ref("ref"); ref.setText("test-reference");
        BinaryNode pair("pair-device"); pair.addChild(ref);
        BinaryNode request("iq"); request.setAttr("id", "request-pair"); request.setAttr("type", "set");
        request.addChild(pair); w.handleNode(request);
    }
    static bool validatePairReply(const QByteArray &wire, int index) {
        const Bytes data = toStd(wire);
        const size_t offset = index == 0 ? 4 : 0;
        if (data.size() < offset + 19 || (index == 0 &&
            !std::equal(noise::NOISE_HEADER, noise::NOISE_HEADER + 4, data.begin()))) return false;
        const size_t length = (size_t(data[offset]) << 16) | (size_t(data[offset+1]) << 8) | data[offset+2];
        if (length != data.size() - offset - 3) return false;
        const Bytes salt(noise::NOISE_MODE, noise::NOISE_MODE + 32);
        const Bytes keys = crypto::hkdfSha256(Bytes(), 64, salt, Bytes());
        Bytes iv(12, 0); iv[11] = uint8_t(index);
        Bytes plaintext;
        if (!crypto::aes256GcmDecrypt(Bytes(data.begin() + offset + 3, data.end()),
                                      Bytes(keys.begin(), keys.begin() + 32), iv, Bytes(), plaintext)) return false;
        const binary::DecodeResult decoded = binary::decode(plaintext);
        return decoded.ok && decoded.node.tag == "iq" && decoded.node.attrOr("type") == "result" &&
               decoded.node.attrOr("id") == (index == 0 ? "request-pair" : "pair") &&
               (index == 0 || decoded.node.child("pair-device-sign"));
    }
    static bool validateLoopbackUpload(WhatsAppDirect &w, const QByteArray &wire) {
        const Bytes data = toStd(wire);
        if (data.size() < 23 || !std::equal(noise::NOISE_HEADER, noise::NOISE_HEADER + 4, data.begin())) return false;
        const size_t length = (size_t(data[4]) << 16) | (size_t(data[5]) << 8) | size_t(data[6]);
        if (length != data.size() - 7) return false;
        const Bytes salt(noise::NOISE_MODE, noise::NOISE_MODE + 32);
        const Bytes keys = crypto::hkdfSha256(Bytes(), 64, salt, Bytes());
        const Bytes writeKey(keys.begin(), keys.begin() + 32);
        Bytes plaintext;
        if (!crypto::aes256GcmDecrypt(Bytes(data.begin() + 7, data.end()), writeKey,
                                      Bytes(12, 0), Bytes(), plaintext)) return false;
        const binary::DecodeResult decoded = binary::decode(plaintext);
        const BinaryNode *list = decoded.node.child("list");
        if (!decoded.ok || decoded.node.tag != "iq" || decoded.node.attrOr("xmlns") != "encrypt" ||
            decoded.node.attrOr("type") != "set" || decoded.node.attrOr("id") != w.m_pendingPreKeyUploadId.toStdString() ||
            !list || list->childrenNamed("key").size() != 30 || !decoded.node.child("skey")) return false;
        // Generated private keys were durably saved before the frame was sent.
        WhatsAppDirect loaded; loaded.setCredentialsPath(w.m_credsPath);
        signal::KeyPair first;
        return loaded.loadCredentials() && loaded.m_lastUploadedPreKeyId == 0 &&
               loaded.m_store->loadPreKey(1, first);
    }
    static bool acknowledgeLoopbackUpload(WhatsAppDirect &w) {
        BinaryNode reply("iq"); reply.setAttr("id", w.m_pendingPreKeyUploadId.toStdString());
        reply.setAttr("type", "result"); w.handleNode(reply);
        return w.m_pendingPreKeyUploadId.isEmpty() && !w.m_preKeyUploadTimer.isActive() &&
               w.m_lastUploadedPreKeyId == 30 && w.m_preKeysUploaded;
    }
    static QNetworkReply *pendingReply(WhatsAppDirect &w, const QString &kind, const QString &id) {
        QNetworkReply *reply = w.m_net->get(QNetworkRequest(QUrl("http://127.0.0.1:9/test")));
        w.m_networkReplies.insert(reply);
        if (kind == "upload") {
            reply->setProperty("openknotUploadId", id);
            QObject::connect(reply, SIGNAL(finished()), &w, SLOT(onMediaUploadFinished()));
        } else if (kind == "download") {
            reply->setProperty("openknotRequestKind", "download");
            reply->setProperty("openknotChatJid", "chat");
            reply->setProperty("openknotMessageId", id);
            QObject::connect(reply, SIGNAL(finished()), &w, SLOT(onMediaDownloadFinished()));
        } else QObject::connect(reply, SIGNAL(finished()), &w, SLOT(onHistoryDownloadFinished()));
        return reply;
    }
    static void addUpload(WhatsAppDirect &w, const QString &id, bool waiting) {
        WhatsAppDirect::PendingUpload up; up.send.msgId = id; up.send.jid = "4411@s.whatsapp.net";
        std::string err;
        if (!media::prepareUpload(Bytes(20, 7), media::MediaImage, Bytes(32, 2), 1, up.uploaded, err))
            throw std::runtime_error("test media preparation failed");
        up.type = media::MediaImage;
        w.m_pendingUploads.insert(id, up);
        if (waiting) w.m_waitingForMediaConn.insert("media-request", up.send);
    }
    static void completeUpload(WhatsAppDirect &w, const QString &id) {
        w.finishMediaUpload(id, "{\"url\":\"https://example.invalid/file\"}", QString());
    }
    static void secondMediaWait(WhatsAppDirect &w, const QString &id) {
        w.m_waitingForMediaConn.insert("media-second", w.m_pendingUploads.value(id).send);
    }
    static bool waitingMedia(const WhatsAppDirect &w) { return w.m_waitingForMediaConn.contains("media-request"); }
    static int networkCount(const WhatsAppDirect &w) { return w.m_networkReplies.size(); }
    static int uploadCount(const WhatsAppDirect &w) { return w.m_pendingUploads.size(); }
    static bool opening(const WhatsAppDirect &w) { return w.m_opening; }
    static void downloadFixture(WhatsAppDirect &w) {
        waproto::MediaInfo info; info.directPath = "https://127.0.0.1:9/image"; info.mediaKey = Bytes(32, 3);
        w.m_mediaIndex.insert(QString("chat") + QChar(0) + "download-test", qMakePair(int(media::MediaImage), info));
    }
    static void fillCaches(WhatsAppDirect &w) {
        w.m_bundleCache.insert("user", WhatsAppDirect::CachedBundles());
        w.m_groupCache.insert("group", messaging::GroupInfo());
        w.m_mediaIndex.insert("old-media", qMakePair(int(media::MediaImage), waproto::MediaInfo()));
        w.m_mediaConn.hostname = "old-host"; w.m_mediaConn.auth = "secret";
        w.m_history.chats.push_back(history::Chat());
    }
    static bool cachesEmpty(const WhatsAppDirect &w) {
        return w.m_bundleCache.isEmpty() && w.m_groupCache.isEmpty() && w.m_mediaIndex.isEmpty() &&
               w.m_mediaConn.hostname.empty() && w.m_history.chats.empty() &&
               w.m_identityPriv.isEmpty() && w.m_advSecretKey.isEmpty() && w.m_preKeys.isEmpty();
    }
    static void pendingRequests(WhatsAppDirect &w) {
        WhatsAppDirect::PendingSend direct; direct.msgId = "direct-pending";
        WhatsAppDirect::PendingSend group; group.msgId = "group-pending";
        WhatsAppDirect::PendingSend media; media.msgId = "media-pending";
        WhatsAppDirect::PendingUpload upload; upload.send.msgId = media.msgId;
        WhatsAppDirect::PendingGroupOp op; op.kind = "subject"; op.jid = "1234@g.us";
        w.m_pendingSends.insert("direct-iq", direct); w.m_pendingGroupMeta.insert("group-iq", group);
        w.m_pendingUploads.insert(media.msgId, upload); w.m_waitingForMediaConn.insert("media-iq", media);
        w.m_pendingGroupOps.insert("op-iq", op);
    }
    static bool pendingRequestsEmpty(const WhatsAppDirect &w) {
        return w.m_pendingSends.isEmpty() && w.m_pendingGroupMeta.isEmpty() &&
               w.m_waitingForMediaConn.isEmpty() && w.m_pendingUploads.isEmpty() && w.m_pendingGroupOps.isEmpty();
    }
    static void fakeNoise(WhatsAppDirect &w) {
        delete w.m_noise; w.m_noise = new noise::NoiseHandler(Bytes(32, 1), Bytes(32, 2));
        w.m_handshakeDone = false;
    }
    static bool finish(WhatsAppDirect &w) { return w.sendClientFinish(); }
    static bool noiseFinished(WhatsAppDirect &w) { return w.m_noise && w.m_noise->isFinished(); }
    static bool handshakeDone(const WhatsAppDirect &w) { return w.m_handshakeDone; }
    static void fakeAccount(WhatsAppDirect &w) { w.m_accountIdentity = "fixture"; }
    static void sendDirect(WhatsAppDirect &w, const messaging::DeviceBundle &device) {
        WhatsAppDirect::PendingSend pending;
        pending.jid = "4411@s.whatsapp.net"; pending.msgId = "failed-direct"; pending.text = "fixture";
        std::vector<messaging::DeviceBundle> devices(1, device);
        w.sendWithBundles(pending, devices);
    }
    static void sendGroup(WhatsAppDirect &w, const messaging::DeviceBundle &device) {
        WhatsAppDirect::PendingSend pending;
        pending.jid = "1234@g.us"; pending.msgId = "failed-group"; pending.text = "fixture";
        std::vector<messaging::DeviceBundle> devices(1, device);
        w.sendGroupWithBundles(pending, messaging::GroupInfo(), devices);
    }
    static QString pendingId(const WhatsAppDirect &w) { return w.m_pendingPreKeyUploadId; }
    static quint32 uploaded(const WhatsAppDirect &w) { return w.m_lastUploadedPreKeyId; }
    static bool uploadedFlag(const WhatsAppDirect &w) { return w.m_preKeysUploaded; }
    static bool stopped(const WhatsAppDirect &w) { return w.m_manualDisconnect; }
    static void stop(WhatsAppDirect &w) { w.m_manualDisconnect = true; }
    static void activatePairing(WhatsAppDirect &w) { w.m_pairingActive = true; }
    static void corruptFirstPreKey(WhatsAppDirect &w) {
        QJsonArray keys;
        QJsonObject damaged = w.m_preKeys.at(0).toObject();
        damaged["pub"] = QString::fromLatin1(QByteArray(32, 'x').toBase64());
        keys.append(damaged);
        for (int i = 1; i < w.m_preKeys.size(); ++i) keys.append(w.m_preKeys.at(i));
        w.m_preKeys = keys;
    }
    static Bytes identityPublic(WhatsAppDirect &w) { return toStd(w.m_identityPub); }
    static Bytes pairingSecret(WhatsAppDirect &w) { return toStd(w.m_advSecretKey); }
    static signal::Bundle bundle(WhatsAppDirect &w) {
        signal::Bundle b;
        b.identityKey = w.m_store->ourIdentity().pub;
        b.registrationId = w.m_registrationId;
        b.signedPreKey.id = w.m_signedPreKeyId;
        b.signedPreKey.pair.pub = toStd(w.m_signedPreKeyPub);
        b.signedPreKey.pair.pub.insert(b.signedPreKey.pair.pub.begin(), 5);
        b.signedPreKey.signature = toStd(w.m_signedPreKeySig);
        b.hasPreKey = true; b.preKey.id = 1;
        signal::KeyPair pair;
        if (w.m_store->loadPreKey(1, pair)) b.preKey.pair.pub = pair.pub;
        return b;
    }
};
static QByteArray readAll(const QString &name) {
    QFile f(name); if (!f.open(QIODevice::ReadOnly)) return QByteArray(); return f.readAll();
}
static bool writeAll(const QString &name, const QByteArray &data) {
    QFile f(name); return f.open(QIODevice::WriteOnly | QIODevice::Truncate) && f.write(data) == data.size();
}
static BinaryNode iq(const char *id, const char *type) {
    BinaryNode node("iq"); node.setAttr("id", id); node.setAttr("type", type); return node;
}
static void testHistoryDelivery() {
    WhatsAppDirect client; HistoryEvents events;
    QObject::connect(&client, SIGNAL(chatUpdated(Chat)), &events, SLOT(chat(Chat)));
    QObject::connect(&client, SIGNAL(messageAdded(Message)), &events, SLOT(message(Message)));
    QObject::connect(&client, SIGNAL(historySyncReceived(int,int,int)), &events, SLOT(sync(int,int,int)));
    QObject::connect(&client, SIGNAL(streamError(QString,QString)), &events, SLOT(error(QString,QString)));
    history::SyncData data; history::Chat chat; chat.jid = "111@s.whatsapp.net";
    waproto::WebMessageInfo text; text.hasMessage = true; text.key.id = "one";
    text.message.conversation = "history text"; text.messageTimestamp = 100;
    waproto::WebMessageInfo image; image.hasMessage = true; image.key.id = "two";
    image.message.image.mediaKey = Bytes(32, 3); image.message.image.directPath = "/fixture";
    image.messageTimestamp = 101; image.key.fromMe = true;
    chat.messages.push_back(image); chat.messages.push_back(text); data.chats.push_back(chat);
    WhatsAppDirectTestAccess::applyHistory(client, data);
    check(events.messages == 2 && events.syncs == 1 && events.received.at(0).hasMedia &&
          events.received.at(1).text == "history text" && events.received.at(0).fromMe &&
          WhatsAppDirectTestAccess::hasMedia(client, "111@s.whatsapp.net", "two") &&
          !WhatsAppDirectTestAccess::hasMedia(client, "other", "two"), "history emits text and indexes chat-scoped media");
    WhatsAppDirectTestAccess::applyHistory(client, data);
    check(events.messages == 2 && events.syncs == 2, "duplicate history does not re-emit messages");
    proto::Writer wrapper, conversation, sync;
    wrapper.fieldMessage(1, waproto::encodeWebMessageInfo(text));
    conversation.fieldString(1, "222@s.whatsapp.net"); conversation.fieldMessage(2, wrapper.bytes());
    sync.fieldMessage(2, conversation.bytes());
    const QByteArray compressed = qCompress(toQ(sync.bytes())).mid(4);
    waproto::HistorySyncNotification note; note.inlinePayload = toStd(compressed); note.progress = 50;
    WhatsAppDirectTestAccess::inlineHistory(client, note);
    check(events.messages == 3 && events.received.last().chatJid == "222@s.whatsapp.net" && events.errors == 0,
          "inline zlib history delivered without CDN");
    note.inlinePayload = Bytes(8, 0); WhatsAppDirectTestAccess::inlineHistory(client, note);
    check(events.errors == 1 && events.messages == 3, "bad inline history rejected");
}
static void testHistoryCache(const QString &root) {
    const QString creds = root + "/history-creds.json";
    QString cache;
    {
        WhatsAppDirect writer; writer.setCredentialsPath(creds);
        WhatsAppDirectTestAccess::cacheIdentity(writer, 'a');
        WhatsAppDirectTestAccess::restoreCache(writer);
        history::SyncData data; history::Chat chat; chat.jid = "111@s.whatsapp.net"; chat.name = "Alice";
        waproto::WebMessageInfo msg; msg.hasMessage = true; msg.key.id = "historic";
        msg.message.conversation = "hello"; msg.messageTimestamp = 101;
        chat.messages.push_back(msg); data.chats.push_back(chat);
        WhatsAppDirectTestAccess::applyHistory(writer, data);
        msg.key.id = "live"; msg.message.conversation = "later"; msg.messageTimestamp = 102;
        WhatsAppDirectTestAccess::cacheLive(writer, msg, chat.jid);
        WhatsAppDirectTestAccess::saveCache(writer);
        cache = WhatsAppDirectTestAccess::cachePath(writer);
        check(QFile::exists(cache), "history cache saved");
    }
    {
        WhatsAppDirect reader; reader.setCredentialsPath(creds); WhatsAppDirectTestAccess::cacheIdentity(reader, 'a');
        HistoryEvents events;
        QObject::connect(&reader, SIGNAL(chatUpdated(Chat)), &events, SLOT(chat(Chat)));
        QObject::connect(&reader, SIGNAL(messageAdded(Message)), &events, SLOT(message(Message)));
        QObject::connect(&reader, SIGNAL(historyCacheRestored(int,int)), &events, SLOT(cache(int,int)));
        QObject::connect(&reader, SIGNAL(historySyncReceived(int,int,int)), &events, SLOT(sync(int,int,int)));
        WhatsAppDirectTestAccess::restoreCache(reader);
        check(events.restored == 1 && events.chats == 1 && events.messages == 2 && events.syncs == 0 &&
              events.received.at(1).text == "later", "history and live message restored on restart");
        BinaryNode ib("ib"); WhatsAppDirectTestAccess::handle(reader, ib);
        check(events.syncs == 0, "unrelated ib does not fake zero history progress");
    }
    {
        WhatsAppDirect other; other.setCredentialsPath(creds); WhatsAppDirectTestAccess::cacheIdentity(other, 'b');
        HistoryEvents events; QObject::connect(&other, SIGNAL(messageAdded(Message)), &events, SLOT(message(Message)));
        WhatsAppDirectTestAccess::restoreCache(other);
        check(events.messages == 0 && WhatsAppDirectTestAccess::cachePath(other) != cache,
              "other account cannot load previous account cache");
    }
    {
        QByteArray corrupt = readAll(cache);
        if (corrupt.isEmpty()) { check(false, "cache fixture available for corruption test"); return; }
        const QByteArray valid = corrupt;
        corrupt[corrupt.size() - 1] = char(corrupt.at(corrupt.size() - 1) ^ 1);
        check(writeAll(cache, corrupt), "damage cached file fixture");
        {
            WhatsAppDirect broken; broken.setCredentialsPath(creds); WhatsAppDirectTestAccess::cacheIdentity(broken, 'a');
            HistoryEvents errors; QObject::connect(&broken, SIGNAL(streamError(QString,QString)), &errors, SLOT(error(QString,QString)));
            WhatsAppDirectTestAccess::restoreCache(broken); WhatsAppDirectTestAccess::saveCache(broken);
            check(errors.errors == 1 && !WhatsAppDirectTestAccess::cacheWritable(broken) && readAll(cache) == corrupt,
                  "corrupt cache rejected without overwriting");
        }
        check(writeAll(cache + ".bak", valid), "create history backup fixture");
        WhatsAppDirect reader; reader.setCredentialsPath(creds); WhatsAppDirectTestAccess::cacheIdentity(reader, 'a');
        HistoryEvents events;
        QObject::connect(&reader, SIGNAL(streamError(QString,QString)), &events, SLOT(error(QString,QString)));
        QObject::connect(&reader, SIGNAL(messageAdded(Message)), &events, SLOT(message(Message)));
        WhatsAppDirectTestAccess::restoreCache(reader);
        WhatsAppDirectTestAccess::saveCache(reader);
        check(events.errors == 1 && events.messages == 2 && !WhatsAppDirectTestAccess::cacheWritable(reader) &&
              readAll(cache) == corrupt && QFile::exists(cache + ".bak"),
              "valid backup restored while corrupted cache is preserved");
        reader.logout();
        check(!QFile::exists(cache) && !QFile::exists(cache + ".bak"), "logout removes account history and backup");
    }
    {
        QString shutdownCache;
        {
            WhatsAppDirect writer; writer.setCredentialsPath(creds); WhatsAppDirectTestAccess::cacheIdentity(writer, 'd');
            history::SyncData data; history::Chat chat; chat.jid = "shutdown@s.whatsapp.net";
            waproto::WebMessageInfo msg; msg.hasMessage = true; msg.key.id = "shutdown";
            msg.message.conversation = "saved on shutdown"; chat.messages.push_back(msg); data.chats.push_back(chat);
            WhatsAppDirectTestAccess::applyHistory(writer, data);
            shutdownCache = WhatsAppDirectTestAccess::cachePath(writer);
        }
        check(QFile::exists(shutdownCache), "normal shutdown flushes pending history");
        QFile::remove(shutdownCache);
    }
    {
        WhatsAppDirect client; client.setCredentialsPath(creds); WhatsAppDirectTestAccess::cacheIdentity(client, 'c');
        const QString blocked = WhatsAppDirectTestAccess::cachePath(client);
        check(QDir().mkpath(blocked), "create undeletable history path fixture");
        DirectEvents events; QObject::connect(&client, SIGNAL(connectionUpdate(QString,QString)), &events, SLOT(connection(QString,QString)));
        QObject::connect(&client, SIGNAL(loggedOut()), &events, SLOT(loggedOut()));
        client.logout();
        check(events.connectionErrors == 1 && events.loggedOutCount == 0, "logout reports history removal failure");
        check(QDir().rmdir(blocked), "remove blocked history path fixture");
        client.logout();
        check(events.loggedOutCount == 1, "logout retry retains account history cleanup path");
    }
}
static void testCredentials(const QString &root) {
    const QString path = root + "/credentials.json";
    WhatsAppDirect initial; initial.setCredentialsPath(path);
    WhatsAppDirectTestAccess::generate(initial);
    const QByteArray saved = readAll(path);
    check(registrationIdFromRandom(Bytes(2, 0)) == 0 &&
          registrationIdFromRandom(Bytes(2, 0xff)) == 0x3fffu &&
          WhatsAppDirectTestAccess::store(initial).ourRegistrationId() <= 0x3fffu,
          "new registration ID uses the Signal 14-bit range");
    check(!saved.isEmpty(), "initial credentials saved");
    WhatsAppDirect loaded; loaded.setCredentialsPath(path);
    check(WhatsAppDirectTestAccess::load(loaded), "generated credentials reload");
    check(WhatsAppDirectTestAccess::store(initial).ourIdentity().pub ==
          WhatsAppDirectTestAccess::store(loaded).ourIdentity().pub, "identity survives reload");
    check(QFile::rename(path, path + ".bak"), "simulate interrupted replacement");
    check(writeAll(path + ".tmp", "partial"), "simulate partial temporary file");
    WhatsAppDirect recovered; recovered.setCredentialsPath(path);
    check(WhatsAppDirectTestAccess::load(recovered) && readAll(path) == saved,
          "backup recovers when primary missing");
    check(writeAll(path, "{broken json"), "write corrupt credential fixture");
    WhatsAppDirect invalid; invalid.setCredentialsPath(path);
    invalid.connectToWhatsApp();
    check(WhatsAppDirectTestAccess::stopped(invalid) && readAll(path) == "{broken json",
          "invalid credentials fail closed without replacement");
    check(writeAll(path, saved), "restore credentials fixture");
    QJsonObject old = QJsonDocument::fromJson(saved).object();
    old["identityTrustVersion"] = 1;
    const QByteArray legacy = QJsonDocument(old).toJson(QJsonDocument::Indented);
    check(writeAll(path, legacy), "write legacy fixture");
    WhatsAppDirect oldReader; oldReader.setCredentialsPath(path);
    check(!WhatsAppDirectTestAccess::load(oldReader) && readAll(path) == legacy,
          "legacy credentials rejected without modification");
    check(writeAll(path, saved), "restore original credentials");
    QJsonObject older = QJsonDocument::fromJson(saved).object();
    older["registrationId"] = 65536; // previously generated by this client
    check(writeAll(path, QJsonDocument(older).toJson(QJsonDocument::Indented)), "write previous registration ID fixture");
    WhatsAppDirect olderReader; olderReader.setCredentialsPath(path);
    check(WhatsAppDirectTestAccess::load(olderReader) &&
          WhatsAppDirectTestAccess::store(olderReader).ourRegistrationId() == 65536,
          "existing registration IDs are retained across upgrade");
    older["signedPreKeySig"] = QString::fromLatin1(QByteArray(64, 'x').toBase64());
    check(writeAll(path, QJsonDocument(older).toJson(QJsonDocument::Indented)), "write invalid signature fixture");
    WhatsAppDirect tampered; tampered.setCredentialsPath(path);
    check(!WhatsAppDirectTestAccess::load(tampered), "tampered saved signed pre-key is rejected");
    check(writeAll(path, saved), "restore credential fixture after validation");
}
static void testPreKeyValidation(const QString &root) {
    const QString path = root + "/validate-prekeys.json";
    WhatsAppDirect original; original.setCredentialsPath(path); WhatsAppDirectTestAccess::generate(original);
    const QByteArray saved = readAll(path);
    const QJsonObject base = QJsonDocument::fromJson(saved).object();
    const QJsonArray keys = base.value("preKeys").toArray();
    const QJsonObject first = keys.at(0).toObject();
    for (int kind = 0; kind < 8; ++kind) {
        QJsonObject damaged = base;
        QJsonArray badKeys;
        QJsonObject key = first;
        if (kind == 0) key["pub"] = QString::fromLatin1(QByteArray(32, 'x').toBase64());
        if (kind == 1) key["priv"] = "not base64";
        if (kind == 2) key["id"] = 1.5;
        if (kind == 3) key["id"] = 0;
        if (kind == 4) key["id"] = 31;
        badKeys.append(key);
        for (int i = 1; i < keys.size(); ++i) badKeys.append(keys.at(i));
        if (kind == 5) badKeys.append(first);
        damaged["preKeys"] = badKeys;
        if (kind == 6) damaged["lastUploadedPreKeyId"] = 31;
        if (kind == 7) damaged["signedPreKeyId"] = 0;
        const QByteArray fixture = QJsonDocument(damaged).toJson(QJsonDocument::Indented);
        check(writeAll(path, fixture), "write corrupt pre-key fixture");
        WhatsAppDirect reader; reader.setCredentialsPath(path);
        check(!WhatsAppDirectTestAccess::load(reader) && readAll(path) == fixture,
              "corrupt pre-key data rejected without overwriting credentials");
    }
    WhatsAppDirectTestAccess::corruptFirstPreKey(original);
    signal::KeyPair pair;
    bool threw = false;
    try { WhatsAppDirectTestAccess::store(original).loadPreKey(1, pair); }
    catch (const std::exception &) { threw = true; }
    check(threw, "corrupt in-memory pre-key throws rather than appearing absent");
}
static void testTransaction(const QString &root) {
    const QString alicePath = root + "/alice.json", bobPath = root + "/bob.json";
    WhatsAppDirect alice, bob; alice.setCredentialsPath(alicePath); bob.setCredentialsPath(bobPath);
    WhatsAppDirectTestAccess::generate(alice); WhatsAppDirectTestAccess::generate(bob);
    const std::string sender = "4411:1@s.whatsapp.net", me = "8811@s.whatsapp.net", group = "1234@g.us";
    const std::string address = signalAddress(sender), groupName = signal::senderKeyName(group, sender);
    std::string error;
    check(signal::initOutgoingSession(WhatsAppDirectTestAccess::store(alice), "bob",
                                      WhatsAppDirectTestAccess::bundle(bob), error), "sender initializes Signal session");
    signal::SenderKeyDistribution distribution;
    check(signal::createSenderKey(WhatsAppDirectTestAccess::groups(alice), group, sender,
                                  distribution, error), "sender creates group key");
    waproto::Message msg; msg.hasSenderKeyDistribution = true;
    msg.senderKeyDistribution.groupId = group;
    msg.senderKeyDistribution.axolotl = signal::encodeDistribution(distribution);
    const signal::EncryptResult encrypted = signal::encrypt(WhatsAppDirectTestAccess::store(alice),
        "bob", waproto::padMessage(waproto::encodeMessage(msg)));
    check(encrypted.ok && encrypted.type == 3, "encrypted pre-key distribution fixture");
    BinaryNode node("message"); node.setAttr("from", sender); node.setAttr("id", "fixture");
    BinaryNode enc("enc"); enc.setAttr("type", "pkmsg"); enc.setBytes(encrypted.body); node.addChild(enc);
    const QByteArray before = readAll(bobPath);
    check(writeAll(root + "/blocked", "not a directory"), "create unwritable path fixture");
    WhatsAppDirectTestAccess::forcePath(bob, root + "/blocked/credentials.json");
    messaging::IncomingMessage result;
    check(!messaging::decryptMessageNode(WhatsAppDirectTestAccess::store(bob),
          &WhatsAppDirectTestAccess::groups(bob), node, me, result, error), "failed combined commit rejects plaintext");
    signal::KeyPair pre;
    signal::Bytes pin;
    signal::SenderKeyState state;
    check(!result.decrypted && WhatsAppDirectTestAccess::store(bob).loadPreKey(1, pre) &&
          !WhatsAppDirectTestAccess::store(bob).loadTrustedIdentity(address, pin) &&
          WhatsAppDirectTestAccess::store(bob).loadSession(address).sessions.empty() &&
          !WhatsAppDirectTestAccess::groups(bob).loadSenderKey(groupName, state) && readAll(bobPath) == before,
          "failed combined commit rolls back memory and preserves disk");
    WhatsAppDirectTestAccess::forcePath(bob, bobPath);
    check(QDir().mkdir(bobPath + ".bak"), "block replacement after temporary file write");
    check(!messaging::decryptMessageNode(WhatsAppDirectTestAccess::store(bob),
          &WhatsAppDirectTestAccess::groups(bob), node, me, result, error) &&
          WhatsAppDirectTestAccess::store(bob).loadPreKey(1, pre) &&
          !WhatsAppDirectTestAccess::store(bob).loadTrustedIdentity(address, pin) &&
          !WhatsAppDirectTestAccess::groups(bob).loadSenderKey(groupName, state) &&
          readAll(bobPath) == before && !QFile::exists(bobPath + ".tmp"),
          "failed replacement cleans temporary file and rolls back transaction");
    check(QDir().rmdir(bobPath + ".bak"), "unblock replacement");
    check(messaging::decryptMessageNode(WhatsAppDirectTestAccess::store(bob),
          &WhatsAppDirectTestAccess::groups(bob), node, me, result, error) && result.receivedSenderKey,
          "same distribution succeeds after storage recovers");
    WhatsAppDirect restarted; restarted.setCredentialsPath(bobPath);
    check(WhatsAppDirectTestAccess::load(restarted) &&
          !WhatsAppDirectTestAccess::store(restarted).loadPreKey(1, pre) &&
          WhatsAppDirectTestAccess::store(restarted).loadTrustedIdentity(address, pin) &&
          !WhatsAppDirectTestAccess::store(restarted).loadSession(address).sessions.empty() &&
          WhatsAppDirectTestAccess::groups(restarted).loadSenderKey(groupName, state) &&
          state.signingKey.pub == distribution.signingKey, "combined state survives real Qt JSON reload");
    const QByteArray committed = readAll(bobPath);
    check(!messaging::decryptMessageNode(WhatsAppDirectTestAccess::store(restarted),
          &WhatsAppDirectTestAccess::groups(restarted), node, me, result, error) &&
          readAll(bobPath) == committed, "replayed pre-key distribution is rejected after restart");
}
static BinaryNode pairSuccessFixture(WhatsAppDirect &w, bool corrupt) {
    const wa::crypto::CurveKeyPair primary = wa::crypto::generateCurveKeyPair();
    proto::Writer details; details.fieldVarint(1, 3); details.fieldVarint(2, 1234); details.fieldVarint(3, 7);
    Bytes signedData; signedData.push_back(6); signedData.push_back(0);
    const Bytes &device = details.bytes(); signedData.insert(signedData.end(), device.begin(), device.end());
    const Bytes identity = WhatsAppDirectTestAccess::identityPublic(w);
    signedData.insert(signedData.end(), identity.begin(), identity.end());
    const Bytes signature = crypto::xeddsaSign(primary.priv, signedData);
    proto::Writer account; account.fieldBytes(1, device); account.fieldBytes(2, primary.pub); account.fieldBytes(3, signature);
    Bytes mac = crypto::hmacSha256(WhatsAppDirectTestAccess::pairingSecret(w), account.bytes());
    if (corrupt) mac[0] ^= 1;
    proto::Writer envelope; envelope.fieldBytes(1, account.bytes()); envelope.fieldBytes(2, mac);
    BinaryNode identityNode("device-identity"); identityNode.setBytes(envelope.bytes());
    BinaryNode deviceNode("device"); deviceNode.setAttr("jid", "12345:1@s.whatsapp.net");
    BinaryNode pair("pair-success"); pair.addChild(identityNode).addChild(deviceNode);
    BinaryNode request = iq("pair", "set"); request.addChild(pair); return request;
}
static void testPairingCallbacks(const QString &root) {
    const QString path = root + "/pairing.json";
    WhatsAppDirect invalid; invalid.setCredentialsPath(path); WhatsAppDirectTestAccess::generate(invalid);
    const QByteArray before = readAll(path);
    WhatsAppDirectTestAccess::activatePairing(invalid);
    WhatsAppDirectTestAccess::handle(invalid, pairSuccessFixture(invalid, true));
    check(!invalid.isRegistered() && WhatsAppDirectTestAccess::stopped(invalid) && readAll(path) == before,
          "invalid pairing HMAC is rejected without saving");
    WhatsAppDirect failing; failing.setCredentialsPath(path);
    check(WhatsAppDirectTestAccess::load(failing), "pairing failure fixture loads");
    WhatsAppDirectTestAccess::activatePairing(failing);
    BinaryNode valid = pairSuccessFixture(failing, false);
    WhatsAppDirectTestAccess::forcePath(failing, root + "/blocked/credentials.json");
    WhatsAppDirectTestAccess::handle(failing, valid);
    check(!failing.isRegistered() && WhatsAppDirectTestAccess::stopped(failing) && readAll(path) == before,
          "pairing save failure rolls back registered identity");
    WhatsAppDirect success; success.setCredentialsPath(path);
    check(WhatsAppDirectTestAccess::load(success), "pairing success fixture loads");
    WhatsAppDirectTestAccess::activatePairing(success);
    DirectEvents pairEvents;
    QObject::connect(&success, SIGNAL(paired(QString)), &pairEvents, SLOT(paired(QString)));
    WhatsAppDirectTestAccess::handle(success, pairSuccessFixture(success, false));
    check(pairEvents.pairedCount == 0, "pairing reply failure does not emit paired");
    WhatsAppDirect restarted; restarted.setCredentialsPath(path);
    check(success.isRegistered() && success.myJid() == "12345:1@s.whatsapp.net" &&
          WhatsAppDirectTestAccess::load(restarted) && restarted.isRegistered() &&
          restarted.myJid() == success.myJid(), "authenticated pairing callback saves validated account");
    // No socket was connected; this deliberately does not test an IQ reply or QR scan.
}
static void testAcknowledgements(const QString &root) {
    const QString path = root + "/acks.json";
    WhatsAppDirect w; w.setCredentialsPath(path); WhatsAppDirectTestAccess::generate(w);
    WhatsAppDirectTestAccess::pending(w, "expected", 30);
    WhatsAppDirectTestAccess::handle(w, iq("other", "result"));
    check(WhatsAppDirectTestAccess::pendingId(w) == "expected" && WhatsAppDirectTestAccess::uploadTimer(w) &&
          !WhatsAppDirectTestAccess::uploadedFlag(w),
          "unrelated IQ does not acknowledge upload");
    WhatsAppDirectTestAccess::handle(w, iq("expected", "error"));
    check(WhatsAppDirectTestAccess::pendingId(w).isEmpty() && !WhatsAppDirectTestAccess::uploadTimer(w) &&
          !WhatsAppDirectTestAccess::uploadedFlag(w) && WhatsAppDirectTestAccess::stopped(w),
          "server rejection clears pending and stops without marking uploaded");
    WhatsAppDirectTestAccess::pending(w, "accepted", 30);
    WhatsAppDirectTestAccess::handle(w, iq("accepted", "result"));
    WhatsAppDirect reloaded; reloaded.setCredentialsPath(path);
    check(WhatsAppDirectTestAccess::pendingId(w).isEmpty() && !WhatsAppDirectTestAccess::uploadTimer(w) &&
          WhatsAppDirectTestAccess::uploaded(w) == 30 &&
          WhatsAppDirectTestAccess::load(reloaded) && WhatsAppDirectTestAccess::uploaded(reloaded) == 30 &&
          WhatsAppDirectTestAccess::uploadedFlag(reloaded), "matching result persists upload acknowledgement");
    WhatsAppDirectTestAccess::pending(w, "failure", 31);
    WhatsAppDirectTestAccess::forcePath(w, root + "/blocked/credentials.json");
    WhatsAppDirectTestAccess::handle(w, iq("failure", "result"));
    check(WhatsAppDirectTestAccess::uploaded(w) == 30 && WhatsAppDirectTestAccess::stopped(w),
          "acknowledgement save failure rolls back and disconnects");
    WhatsAppDirectTestAccess::pending(w, "disconnect", 31);
    WhatsAppDirectTestAccess::stop(w); WhatsAppDirectTestAccess::disconnected(w);
    check(WhatsAppDirectTestAccess::pendingId(w).isEmpty() && !WhatsAppDirectTestAccess::uploadTimer(w),
          "disconnect clears pending upload and timeout");
}
static void testSendFailures(const QString &root) {
    WhatsAppDirect alice, bob;
    alice.setCredentialsPath(root + "/send-alice.json");
    bob.setCredentialsPath(root + "/send-bob.json");
    WhatsAppDirectTestAccess::generate(alice); WhatsAppDirectTestAccess::generate(bob);
    WhatsAppDirectTestAccess::activatePairing(alice);
    WhatsAppDirectTestAccess::handle(alice, pairSuccessFixture(alice, false));
    check(alice.isRegistered(), "send failure fixture paired identity");
    DirectEvents events;
    QObject::connect(&alice, SIGNAL(sendResult(QString,bool,QString)), &events, SLOT(sendResult(QString,bool,QString)));
    QObject::connect(&alice, SIGNAL(transportReady()), &events, SLOT(transportReady()));
    QObject::connect(&alice, SIGNAL(streamError(QString,QString)), &events, SLOT(streamError(QString,QString)));
    WhatsAppDirectTestAccess::fakeConnected(alice);
    WhatsAppDirect saveFail; saveFail.setCredentialsPath(root + "/save-fail.json");
    WhatsAppDirectTestAccess::generate(saveFail);
    WhatsAppDirectTestAccess::fakeConnected(saveFail);
    WhatsAppDirectTestAccess::clearPreKeys(saveFail);
    const quint32 nextBefore = WhatsAppDirectTestAccess::nextPreKey(saveFail);
    DirectEvents saveEvents;
    QObject::connect(&saveFail, SIGNAL(streamError(QString,QString)), &saveEvents, SLOT(streamError(QString,QString)));
    WhatsAppDirectTestAccess::forcePath(saveFail, root + "/blocked/credentials.json");
    WhatsAppDirectTestAccess::upload(saveFail);
    check(saveEvents.errors == 1 && saveEvents.lastError == "cannot save generated pre-keys" &&
          WhatsAppDirectTestAccess::preKeyCount(saveFail) == 0 &&
          WhatsAppDirectTestAccess::nextPreKey(saveFail) == nextBefore &&
          WhatsAppDirectTestAccess::pendingId(saveFail).isEmpty() && WhatsAppDirectTestAccess::stopped(saveFail),
          "pre-key save failure rolls back generated keys and never sends");
    WhatsAppDirectTestAccess::stop(saveFail); WhatsAppDirectTestAccess::disconnected(saveFail);
    WhatsAppDirectTestAccess::upload(alice);
    check(WhatsAppDirectTestAccess::pendingId(alice).isEmpty() && !WhatsAppDirectTestAccess::uploadTimer(alice) &&
          !WhatsAppDirectTestAccess::uploadedFlag(alice) && events.errors == 1,
          "upload send failure does not stick pending or report acknowledged");
    WhatsAppDirectTestAccess::pending(alice, "timeout", 30);
    WhatsAppDirectTestAccess::timeoutUpload(alice);
    check(WhatsAppDirectTestAccess::pendingId(alice).isEmpty() && !WhatsAppDirectTestAccess::uploadTimer(alice) &&
          WhatsAppDirectTestAccess::uploaded(alice) == 0 && WhatsAppDirectTestAccess::reconnectTimer(alice),
          "upload timeout preserves progress and schedules reconnect");
    WhatsAppDirect recovered; recovered.setCredentialsPath(root + "/send-alice.json");
    check(WhatsAppDirectTestAccess::load(recovered) && !WhatsAppDirectTestAccess::uploadedFlag(recovered),
          "timeout keeps unacknowledged keys retryable after restart");
    WhatsAppDirectTestAccess::fakeNoise(alice);
    check(!WhatsAppDirectTestAccess::finish(alice) && !WhatsAppDirectTestAccess::handshakeDone(alice) &&
          !WhatsAppDirectTestAccess::noiseFinished(alice) && events.transportCount == 0,
          "failed ClientFinish does not report Noise transport ready");
    WhatsAppDirectTestAccess::fakeConnected(alice); WhatsAppDirectTestAccess::fakeAccount(alice);
    messaging::DeviceBundle device;
    device.jid = "4411:1@s.whatsapp.net"; device.bundle = WhatsAppDirectTestAccess::bundle(bob);
    WhatsAppDirectTestAccess::sendDirect(alice, device);
    check(events.sent == 0 && events.failed == 1 && events.lastError == "could not queue message",
          "disconnected direct send reports failure, not success");
    WhatsAppDirectTestAccess::sendGroup(alice, device);
    check(events.sent == 0 && events.failed == 2 && events.lastError == "could not queue group message",
          "disconnected group send reports failure, not success");
    QObject::connect(&alice, SIGNAL(groupActionResult(QString,QString,bool,QString)),
                     &events, SLOT(groupResult(QString,QString,bool,QString)));
    WhatsAppDirectTestAccess::pendingRequests(alice);
    WhatsAppDirectTestAccess::stop(alice); WhatsAppDirectTestAccess::disconnected(alice);
    check(events.failed == 5 && events.groupFailed == 1 && WhatsAppDirectTestAccess::pendingRequestsEmpty(alice),
          "disconnect fails outstanding IQ operations and clears pending state");
    WhatsAppDirectTestAccess::disconnected(alice);
    check(events.failed == 5 && events.groupFailed == 1, "repeated disconnect does not duplicate failures");
}
void ReconnectDuringLogout::failed(const QString &, const QString &, const QString &) {
    ++calls; client->connectToWhatsApp();
}
void ReentrantMediaEvents::progress(const QString &, const QString &stage) {
    if (stage == trigger) { ++calls; client->disconnectFromWhatsApp(); }
}
static void testNetworkLifecycle(const QString &root) {
    WhatsAppDirect w; w.setCredentialsPath(root + "/lifecycle.json");
    WhatsAppDirectTestAccess::generate(w); WhatsAppDirectTestAccess::fakeConnected(w);
    DirectEvents events;
    QObject::connect(&w, SIGNAL(sendResult(QString,bool,QString)), &events, SLOT(sendResult(QString,bool,QString)));
    QObject::connect(&w, SIGNAL(mediaFailed(QString,QString,QString)), &events, SLOT(mediaFailed(QString,QString,QString)));
    QObject::connect(&w, SIGNAL(loggedOut()), &events, SLOT(loggedOut()));
    QObject::connect(&w, SIGNAL(connectionUpdate(QString,QString)), &events, SLOT(connection(QString,QString)));
    WhatsAppDirectTestAccess::addUpload(w, "inflight", false);
    WhatsAppDirectTestAccess::addUpload(w, "waiting", true);
    QNetworkReply *upload = WhatsAppDirectTestAccess::pendingReply(w, "upload", "inflight");
    QNetworkReply *download = WhatsAppDirectTestAccess::pendingReply(w, "download", "download-1");
    QNetworkReply *historyReply = WhatsAppDirectTestAccess::pendingReply(w, "history", "history-1");
    BinaryNode wrong = iq("unsolicited", "result");
    BinaryNode conn("media_conn"); conn.setAttr("auth", "test"); conn.setAttr("ttl", "60");
    BinaryNode host("host"); host.setAttr("hostname", "example.invalid"); conn.addChild(host); wrong.addChild(conn);
    WhatsAppDirectTestAccess::handle(w, wrong);
    check(WhatsAppDirectTestAccess::waitingMedia(w) && WhatsAppDirectTestAccess::networkCount(w) == 3,
          "unsolicited media connection response cannot start uploads");
    BinaryNode wrongType = wrong; wrongType.setAttr("id", "media-request"); wrongType.setAttr("type", "set");
    WhatsAppDirectTestAccess::handle(w, wrongType);
    check(WhatsAppDirectTestAccess::waitingMedia(w), "media connection requires matching result type");
    w.disconnectFromWhatsApp();
    check(events.failed == 2 && events.mediaFailures == 1 &&
          WhatsAppDirectTestAccess::networkCount(w) == 0 && WhatsAppDirectTestAccess::uploadCount(w) == 0 &&
          !WhatsAppDirectTestAccess::waitingMedia(w), "manual disconnect cancels and reports all media once");
    QMetaObject::invokeMethod(upload, "finished", Qt::DirectConnection);
    QMetaObject::invokeMethod(download, "finished", Qt::DirectConnection);
    QMetaObject::invokeMethod(historyReply, "finished", Qt::DirectConnection);
    WhatsAppDirectTestAccess::completeUpload(w, "inflight");
    check(events.failed == 2 && events.mediaFailures == 1, "late cancelled callbacks do not revive requests");
    w.disconnectFromWhatsApp();
    check(events.failed == 2 && events.mediaFailures == 1, "repeated manual disconnect is idempotent");

    WhatsAppDirectTestAccess::fakeConnected(w);
    WhatsAppDirectTestAccess::addUpload(w, "batch-a", true);
    WhatsAppDirectTestAccess::addUpload(w, "batch-b", false);
    WhatsAppDirectTestAccess::secondMediaWait(w, "batch-b");
    ReentrantMediaEvents duringBatch(&w, "uploading");
    QObject::connect(&w, SIGNAL(mediaProgress(QString,QString)), &duringBatch, SLOT(progress(QString,QString)));
    BinaryNode response = wrong; response.setAttr("id", "media-request");
    WhatsAppDirectTestAccess::handle(w, response);
    check(duringBatch.calls == 1 && events.failed == 4 && WhatsAppDirectTestAccess::uploadCount(w) == 0 &&
          WhatsAppDirectTestAccess::networkCount(w) == 0 && !WhatsAppDirectTestAccess::waitingMedia(w),
          "disconnect while draining media waiters cancels the full batch safely");
    QObject::disconnect(&w, SIGNAL(mediaProgress(QString,QString)), &duringBatch, SLOT(progress(QString,QString)));

    WhatsAppDirectTestAccess::fakeConnected(w);
    WhatsAppDirectTestAccess::addUpload(w, "finished", false);
    ReentrantMediaEvents afterUpload(&w, "uploaded");
    QObject::connect(&w, SIGNAL(mediaProgress(QString,QString)), &afterUpload, SLOT(progress(QString,QString)));
    WhatsAppDirectTestAccess::completeUpload(w, "finished");
    check(afterUpload.calls == 1 && events.failed == 5 && WhatsAppDirectTestAccess::uploadCount(w) == 0,
          "disconnect during upload-complete notification fails instead of sending stale media");
    QObject::disconnect(&w, SIGNAL(mediaProgress(QString,QString)), &afterUpload, SLOT(progress(QString,QString)));

    WhatsAppDirectTestAccess::fakeConnected(w);
    const QString mediaFile = root + "/test-image.jpg";
    check(writeAll(mediaFile, QByteArray("test image data")), "media fixture written");
    ReentrantMediaEvents afterEncrypt(&w, "encrypted");
    QObject::connect(&w, SIGNAL(mediaProgress(QString,QString)), &afterEncrypt, SLOT(progress(QString,QString)));
    w.sendMedia("4411@s.whatsapp.net", mediaFile);
    check(afterEncrypt.calls == 1 && events.failed == 6 && WhatsAppDirectTestAccess::uploadCount(w) == 0,
          "disconnect during encryption notification cannot queue a stale request");
    QObject::disconnect(&w, SIGNAL(mediaProgress(QString,QString)), &afterEncrypt, SLOT(progress(QString,QString)));

    WhatsAppDirectTestAccess::fakeConnected(w); WhatsAppDirectTestAccess::downloadFixture(w);
    ReentrantMediaEvents duringDownload(&w, "downloading");
    QObject::connect(&w, SIGNAL(mediaProgress(QString,QString)), &duringDownload, SLOT(progress(QString,QString)));
    check(!w.downloadMedia("chat", "download-test", root + "/never-written") &&
          duringDownload.calls == 1 && events.mediaFailures == 2 &&
          WhatsAppDirectTestAccess::networkCount(w) == 0 && !QFile::exists(root + "/never-written"),
          "download cancelled from progress callback reports failure and never writes");
    QObject::disconnect(&w, SIGNAL(mediaProgress(QString,QString)), &duringDownload, SLOT(progress(QString,QString)));

    WhatsAppDirectTestAccess::fakeConnected(w); WhatsAppDirectTestAccess::fillCaches(w);
    WhatsAppDirectTestAccess::addUpload(w, "logout-upload", false);
    WhatsAppDirectTestAccess::pendingReply(w, "download", "logout-download");
    ReconnectDuringLogout reconnect(&w);
    QObject::connect(&w, SIGNAL(mediaFailed(QString,QString,QString)), &reconnect, SLOT(failed(QString,QString,QString)));
    QNetworkReply *old = WhatsAppDirectTestAccess::pendingReply(w, "upload", "logout-upload");
    w.logout();
    check(events.loggedOutCount == 1 && events.failed == 7 && !w.isRegistered() &&
          WhatsAppDirectTestAccess::cachesEmpty(w) && !QFile::exists(root + "/lifecycle.json") &&
          reconnect.calls == 1 && !WhatsAppDirectTestAccess::opening(w),
          "logout clears account caches and cancels in-flight media");
    QObject::disconnect(&w, SIGNAL(mediaFailed(QString,QString,QString)), &reconnect, SLOT(failed(QString,QString,QString)));
    QMetaObject::invokeMethod(old, "finished", Qt::DirectConnection);
    check(events.failed == 7 && WhatsAppDirectTestAccess::networkCount(w) == 0,
          "old account reply cannot resume after logout");
    WhatsAppDirectTestAccess::generate(w); WhatsAppDirectTestAccess::fakeConnected(w);
    WhatsAppDirectTestAccess::fillCaches(w);
    BinaryNode denied("failure"); denied.setAttr("reason", "401");
    WhatsAppDirectTestAccess::handle(w, denied);
    check(events.loggedOutCount == 2 && WhatsAppDirectTestAccess::cachesEmpty(w) &&
          !QFile::exists(root + "/lifecycle.json"), "server 401 uses full logout cleanup");
    const QString undeletable = root + "/credential-directory";
    check(QDir().mkdir(undeletable), "logout failure fixture directory");
    w.setCredentialsPath(undeletable);
    w.logout();
    check(events.loggedOutCount == 2 && events.connectionErrors == 1 &&
          events.lastError.contains("logout is incomplete") && QDir(undeletable).exists(),
          "logout reports a credential deletion failure without claiming success");
    w.connectToWhatsApp();
    check(events.connectionErrors == 2 && !WhatsAppDirectTestAccess::opening(w),
          "incomplete logout blocks reconnect");
    QDir().rmdir(undeletable);
    w.logout();
    check(events.loggedOutCount == 3, "logout can be retried after deletion issue is resolved");
}
static void testCredentialPathSwitch(const QString &root) {
    const QString firstPath = root + "/switch-first.json";
    const QString secondPath = root + "/switch-second.json";
    WhatsAppDirect second; second.setCredentialsPath(secondPath); WhatsAppDirectTestAccess::generate(second);
    const Bytes secondIdentity = WhatsAppDirectTestAccess::identityPublic(second);
    WhatsAppDirect client; client.setCredentialsPath(firstPath); WhatsAppDirectTestAccess::generate(client);
    const QByteArray firstSaved = readAll(firstPath);
    DirectEvents events;
    QObject::connect(&client, SIGNAL(connectionUpdate(QString,QString)), &events, SLOT(connection(QString,QString)));
    QObject::connect(&client, SIGNAL(mediaFailed(QString,QString,QString)), &events, SLOT(mediaFailed(QString,QString,QString)));
    WhatsAppDirectTestAccess::fakeConnected(client); WhatsAppDirectTestAccess::fillCaches(client);
    client.setCredentialsPath(secondPath);
    check(client.credentialsPath() == firstPath && events.connectionErrors == 1 &&
          !WhatsAppDirectTestAccess::cachesEmpty(client),
          "credentials path change while connected is rejected without changing account");
    client.disconnectFromWhatsApp();
    QNetworkReply *old = WhatsAppDirectTestAccess::pendingReply(client, "download", "path-switch");
    client.setCredentialsPath(secondPath);
    check(client.credentialsPath() == secondPath && events.mediaFailures == 1 &&
          WhatsAppDirectTestAccess::networkCount(client) == 0 && WhatsAppDirectTestAccess::cachesEmpty(client) &&
          readAll(firstPath) == firstSaved, "disconnected path switch cancels old requests and clears caches without deleting credentials");
    QMetaObject::invokeMethod(old, "finished", Qt::DirectConnection);
    check(events.mediaFailures == 1 && WhatsAppDirectTestAccess::load(client) &&
          WhatsAppDirectTestAccess::identityPublic(client) == secondIdentity,
          "new credential identity loads without late old-account callback");
}
DirectUploadEvents::DirectUploadEvents(WhatsAppDirect *w, QEventLoop *l)
    : client(w), loop(l), uploadQueued(false), acknowledged(false) {}
void DirectUploadEvents::connected() {
    uploadQueued = WhatsAppDirectTestAccess::startLoopbackUpload(*client);
    if (!uploadQueued) loop->quit();
}
void DirectUploadEvents::binary(const QByteArray &data) {
    if (!uploadQueued || !WhatsAppDirectTestAccess::validateLoopbackUpload(*client, data)) {
        errorText = "invalid or unpersisted pre-key upload"; loop->quit(); return;
    }
    acknowledged = WhatsAppDirectTestAccess::acknowledgeLoopbackUpload(*client);
    WhatsAppDirectTestAccess::stop(*client);
    WhatsAppDirectTestAccess::socket(*client).close();
    loop->quit();
}
void DirectUploadEvents::error(const QString &text) { errorText = text; loop->quit(); }
static int testUploadLoopback(int port, const QString &certificate) {
    const QList<QSslCertificate> ca = QSslCertificate::fromPath(certificate);
    if (ca.isEmpty()) return 1;
    QSslSocket::setDefaultCaCertificates(ca);
    QTemporaryFile temp(QDir::tempPath() + "/wa-upload-loopback-XXXXXX");
    if (!temp.open()) return 1;
    const QString file = temp.fileName(); temp.close(); temp.remove();
    WhatsAppDirect client; client.setCredentialsPath(file);
    WhatsAppDirectTestAccess::generate(client);
    WhatsAppDirectTestAccess::activatePairing(client);
    WhatsAppDirectTestAccess::handle(client, pairSuccessFixture(client, false));
    if (!client.isRegistered()) return 1;
    WhatsAppDirectTestAccess::useTestTransport(client);
    QEventLoop loop; QTimer timer; timer.setSingleShot(true);
    QObject::connect(&timer, SIGNAL(timeout()), &loop, SLOT(quit()));
    DirectUploadEvents events(&client, &loop);
    QtWsSocket &socket = WhatsAppDirectTestAccess::socket(client);
    QObject::connect(&socket, SIGNAL(connected()), &events, SLOT(connected()));
    QObject::connect(&socket, SIGNAL(binaryMessageReceived(QByteArray)), &events, SLOT(binary(QByteArray)));
    QObject::connect(&socket, SIGNAL(error(QString)), &events, SLOT(error(QString)));
    timer.start(10000);
    socket.open(QUrl(QString("wss://127.0.0.1:%1/socket?test=1").arg(port)),
                "https://web.whatsapp.com", "OpenKnot test");
    loop.exec();
    WhatsAppDirect restarted; restarted.setCredentialsPath(file);
    const bool ok = events.uploadQueued && events.acknowledged && events.errorText.isEmpty() &&
                    WhatsAppDirectTestAccess::load(restarted) && WhatsAppDirectTestAccess::uploaded(restarted) == 30;
    QFile::remove(file); QFile::remove(file + ".bak"); QFile::remove(file + ".tmp");
    if (!ok) std::fprintf(stderr, "Qt pre-key loopback failed: queued=%d ack=%d error=%s\n",
                          int(events.uploadQueued), int(events.acknowledged), events.errorText.toUtf8().constData());
    return ok ? 0 : 1;
}
DirectPairEvents::DirectPairEvents(WhatsAppDirect *w, QEventLoop *l)
    : client(w), loop(l), replies(0), pairedCount(0) {}
void DirectPairEvents::connected() { WhatsAppDirectTestAccess::beginPairingLoopback(*client); }
void DirectPairEvents::binary(const QByteArray &data) {
    if (replies >= 2 || !WhatsAppDirectTestAccess::validatePairReply(data, replies)) {
        errorText = "invalid pairing reply"; loop->quit(); return;
    }
    ++replies;
    if (replies == 1) WhatsAppDirectTestAccess::handle(*client, pairSuccessFixture(*client, false));
    else {
        WhatsAppDirectTestAccess::stop(*client);
        WhatsAppDirectTestAccess::socket(*client).close();
        loop->quit();
    }
}
void DirectPairEvents::error(const QString &text) { errorText = text; loop->quit(); }
static int testPairLoopback(int port, const QString &certificate) {
    const QList<QSslCertificate> ca = QSslCertificate::fromPath(certificate);
    if (ca.isEmpty()) return 1;
    QSslSocket::setDefaultCaCertificates(ca);
    QTemporaryFile temp(QDir::tempPath() + "/wa-pair-loopback-XXXXXX");
    if (!temp.open()) return 1;
    const QString file = temp.fileName(); temp.close(); temp.remove();
    WhatsAppDirect client; client.setCredentialsPath(file);
    WhatsAppDirectTestAccess::generate(client);
    WhatsAppDirectTestAccess::useTestTransport(client);
    QEventLoop loop; QTimer timer; timer.setSingleShot(true);
    QObject::connect(&timer, SIGNAL(timeout()), &loop, SLOT(quit()));
    DirectPairEvents events(&client, &loop);
    QtWsSocket &socket = WhatsAppDirectTestAccess::socket(client);
    QObject::connect(&socket, SIGNAL(connected()), &events, SLOT(connected()));
    QObject::connect(&socket, SIGNAL(binaryMessageReceived(QByteArray)), &events, SLOT(binary(QByteArray)));
    QObject::connect(&socket, SIGNAL(error(QString)), &events, SLOT(error(QString)));
    QObject::connect(&client, SIGNAL(paired(QString)), &events, SLOT(paired(QString)));
    timer.start(10000);
    socket.open(QUrl(QString("wss://127.0.0.1:%1/socket?test=1").arg(port)),
                "https://web.whatsapp.com", "OpenKnot test");
    loop.exec();
    WhatsAppDirect restarted; restarted.setCredentialsPath(file);
    const bool ok = events.replies == 2 && events.pairedCount == 1 && events.errorText.isEmpty() &&
                    WhatsAppDirectTestAccess::load(restarted) && restarted.isRegistered();
    QFile::remove(file); QFile::remove(file + ".bak"); QFile::remove(file + ".tmp");
    if (!ok) std::fprintf(stderr, "Qt pairing loopback failed: replies=%d paired=%d error=%s\n",
                          events.replies, events.pairedCount, events.errorText.toUtf8().constData());
    return ok ? 0 : 1;
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc == 4 && QByteArray(argv[1]) == "--pair-test")
        return testPairLoopback(QByteArray(argv[2]).toInt(), QString::fromLocal8Bit(argv[3]));
    if (argc == 4 && QByteArray(argv[1]) == "--upload-test")
        return testUploadLoopback(QByteArray(argv[2]).toInt(), QString::fromLocal8Bit(argv[3]));
    if (argc == 5 && QByteArray(argv[1]) == "--network-test")
        return testQtWebSocketNetwork(QByteArray(argv[2]).toInt(), QString::fromLocal8Bit(argv[3]),
                                      QByteArray(argv[4]) == "trusted");
    QTemporaryFile temp(QDir::tempPath() + "/wa-direct-test-XXXXXX");
    if (!temp.open()) { std::fprintf(stderr, "cannot create test directory\n"); return 1; }
    const QString root = temp.fileName(); temp.close(); temp.remove();
    if (!QDir().mkpath(root)) return 1;
    testHistoryDelivery(); testHistoryCache(root); testCredentials(root); testPreKeyValidation(root); testTransaction(root); testAcknowledgements(root); testPairingCallbacks(root); testSendFailures(root); testNetworkLifecycle(root); testCredentialPathSwitch(root);
    testQtWebSocket(); failures += qtWebSocketFailures();
    QDir dir(root);
    const QStringList files = dir.entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
    for (int i = 0; i < files.size(); ++i) dir.remove(files.at(i));
    QDir().rmdir(root);
    std::printf("Qt direct runtime: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
