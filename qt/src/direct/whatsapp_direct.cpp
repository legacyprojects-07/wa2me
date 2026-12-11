#include "whatsapp_direct.h"
#include "compat.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QDebug>
#include <QSslSocket>

#include <set>
#include <stdexcept>

#include "aes_gcm.h"
#include "ed25519.h"
#include "media_crypto.h"
#include "inflate.h"
#include "proto_min.h"
#include "pairing.h"
#include "sha256.h"
#include "x25519.h"
#include "wa_proto.h"

using wa::BinaryNode;
using wa::proto::Bytes;

namespace {

// wss://web.whatsapp.com/ws/chat — DEFAULT_CONNECTION_CONFIG.waWebSocketUrl
const char *const kWebSocketUrl = "wss://web.whatsapp.com/ws/chat";
const char *const kOrigin = "https://web.whatsapp.com";

QByteArray toQ(const Bytes &b) {
    return QByteArray(reinterpret_cast<const char *>(wa::compat::dataOf(b)), int(b.size()));
}
Bytes toStd(const QByteArray &b) {
    return Bytes(reinterpret_cast<const uint8_t *>(b.constData()),
                 reinterpret_cast<const uint8_t *>(b.constData()) + size_t(b.size()));
}
QString b64(const QByteArray &b) { return QString::fromLatin1(b.toBase64()); }
QByteArray fromB64(const QString &s) { return QByteArray::fromBase64(s.toLatin1()); }
quint32 registrationIdFromRandom(const Bytes &random) {
    if (random.size() != 2) throw std::runtime_error("invalid registration entropy");
    return ((quint32(random[0]) << 8) | quint32(random[1])) & 0x3fffu;
}
bool jsonUInt(const QJsonValue &value, quint32 minimum, quint32 maximum, quint32 &out) {
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!(number >= minimum && number <= maximum)) return false;
    const quint32 converted = quint32(number);
    if (number != double(converted)) return false;
    out = converted;
    return true;
}
bool decodePreKey(const QJsonValue &value, quint32 &id, wa::signal::KeyPair &out) {
    if (!value.isObject()) return false;
    const QJsonObject object = value.toObject();
    const QJsonValue privateValue = object.value("priv"), publicValue = object.value("pub");
    if (!jsonUInt(object.value("id"), 1, 0xffffffu, id) ||
        !privateValue.isString() || !publicValue.isString()) return false;
    const QByteArray priv = fromB64(privateValue.toString()), pub = fromB64(publicValue.toString());
    if (priv.size() != 32 || pub.size() != 32 || b64(priv) != privateValue.toString() ||
        b64(pub) != publicValue.toString() || wa::crypto::x25519PublicFromPrivate(toStd(priv)) != toStd(pub))
        return false;
    out.priv = toStd(priv); out.pub = toStd(pub); out.pub.insert(out.pub.begin(), 5);
    return true;
}

// Class-level logging so every line is visible in the direct-mode debug view.
#define DLOG(w, msg) (w)->logLine(QStringLiteral("[direct] ") + (msg))

} // namespace

// ── Signal store backed by the creds.json document ─────────────────────────
//
// wa::signal::Store needs identity/pre-keys/sessions; the Qt client keeps them
// in the same JSON file as the Noise key, which is what makes the account
// resumable after a restart (the wireless equivalent of Baileys' authState).
class WhatsAppDirect::CredsStore : public wa::signal::Store {
public:
    explicit CredsStore(WhatsAppDirect *owner) : q(owner) {}

    wa::signal::KeyPair ourIdentity() {
        wa::signal::KeyPair kp;
        kp.priv = toStd(q->m_identityPriv);
        kp.pub = withPrefix(toStd(q->m_identityPub));
        return kp;
    }

    uint32_t ourRegistrationId() { return q->m_registrationId; }

    bool loadPreKey(uint32_t id, wa::signal::KeyPair &out) {
        for (int i = 0; i < q->m_preKeys.size(); ++i) {
            const QJsonValue value = q->m_preKeys.at(i);
            quint32 keyId = 0;
            if (!value.isObject() || !jsonUInt(value.toObject().value("id"), 1, 0xffffffu, keyId))
                throw std::runtime_error("corrupt saved one-time pre-key");
            if (keyId != id) continue;
            if (!decodePreKey(value, keyId, out))
                throw std::runtime_error("corrupt saved one-time pre-key");
            return true;
        }
        return false;
    }

    bool loadSignedPreKey(uint32_t id, wa::signal::KeyPair &out) {
        if (id != q->m_signedPreKeyId) return false;
        out.priv = toStd(q->m_signedPreKeyPriv);
        out.pub = withPrefix(toStd(q->m_signedPreKeyPub));
        return out.priv.size() == 32;
    }

    wa::signal::Record loadSession(const std::string &address) {
        wa::signal::Record record;
        const QString key = QString::fromStdString(address);
        if (!q->m_sessions.contains(key)) return record;
        const QJsonValue v = q->m_sessions.value(key);
        const std::string raw = v.toString().toStdString();
        const Bytes bytes = wa::crypto::fromHex(raw);
        if (!v.isString() || wa::crypto::toHex(bytes) != raw ||
            !wa::signal::deserializeRecord(bytes, record))
            throw std::runtime_error("corrupt saved Signal session");
        return record;
    }

    bool loadTrustedIdentity(const std::string &address, Bytes &identity) {
        const QString key = QString::fromStdString(address);
        if (!q->m_trustedIdentities.contains(key)) return false;
        const QJsonValue value = q->m_trustedIdentities.value(key);
        const std::string raw = value.toString().toStdString();
        identity = wa::crypto::fromHex(raw);
        if (!value.isString() || identity.size() != 33 || identity[0] != 5 ||
            wa::crypto::toHex(identity) != raw)
            throw std::runtime_error("corrupt trusted Signal identity");
        return true;
    }

    bool commitSession(const std::string &address, const wa::signal::Record &record,
                       const Bytes &identity, bool removePreKey, uint32_t preKeyId) {
        return commit(address, record, identity, removePreKey, preKeyId, 0, 0);
    }

    bool commitSessionAndSenderKey(const std::string &address, const wa::signal::Record &record,
                                  const Bytes &identity, bool removePreKey, uint32_t preKeyId,
                                  wa::signal::SenderKeyStore &store, const std::string &name,
                                  const wa::signal::SenderKeyState &state);

private:
    bool commit(const std::string &address, const wa::signal::Record &record,
                const Bytes &identity, bool removePreKey, uint32_t preKeyId,
                const std::string *senderName, const wa::signal::SenderKeyState *senderState) {
        Bytes oldIdentity;
        if (loadTrustedIdentity(address, oldIdentity) && oldIdentity != identity) return false;
        const QJsonObject oldSessions = q->m_sessions;
        const QJsonObject oldIdentities = q->m_trustedIdentities;
        const QJsonArray oldPreKeys = q->m_preKeys;
        const QJsonObject oldSenderKeys = q->m_senderKeyJson;
        const QString key = QString::fromStdString(address);
        q->m_sessions[key] = QString::fromStdString(
            wa::crypto::toHex(wa::signal::serializeRecord(record)));
        q->m_trustedIdentities[key] = QString::fromStdString(wa::crypto::toHex(identity));
        if (removePreKey) {
            QJsonArray kept;
            for (int i = 0; i < q->m_preKeys.size(); ++i) {
                const QJsonValue v = q->m_preKeys.at(i);
                if (quint32(v.toObject().value("id").toInt()) != preKeyId) kept.append(v);
            }
            q->m_preKeys = kept;
        }
        if (senderName && senderState)
            q->m_senderKeyJson[QString::fromStdString(*senderName)] =
                QString::fromStdString(wa::signal::serializeSenderKeyState(*senderState));
        if (q->saveCredentials()) return true;
        q->m_sessions = oldSessions;
        q->m_trustedIdentities = oldIdentities;
        q->m_preKeys = oldPreKeys;
        q->m_senderKeyJson = oldSenderKeys;
        return false;
    }

    // Public keys on the Signal wire carry WhatsApp's 0x05 bundle prefix.
    static Bytes withPrefix(const Bytes &raw) {
        if (raw.size() == 33) return raw;
        Bytes out;
        out.push_back(0x05);
        out.insert(out.end(), raw.begin(), raw.end());
        return out;
    }

    WhatsAppDirect *q;
};



// ── Group sender keys (one chain per group + member) ───────────────────────
//
// Group bodies are encrypted once with a per-sender chain key; only the
// distribution message is Signal-encrypted per device. The chains live in
// creds.json next to the 1:1 session records so they survive a restart.
class WhatsAppDirect::SenderKeysStore : public wa::signal::SenderKeyStore {
public:
    explicit SenderKeysStore(WhatsAppDirect *owner) : q(owner) {}

    bool loadSenderKey(const std::string &name, wa::signal::SenderKeyState &out) {
        const QJsonValue v = q->m_senderKeyJson.value(QString::fromStdString(name));
        if (!q->m_senderKeyJson.contains(QString::fromStdString(name))) return false;
        if (!v.isString() || !wa::signal::deserializeSenderKeyState(v.toString().toStdString(), out))
            throw std::runtime_error("corrupt saved sender key");
        return true;
    }

    bool storeSenderKey(const std::string &name, const wa::signal::SenderKeyState &state) {
        const QJsonObject old = q->m_senderKeyJson;
        q->m_senderKeyJson[QString::fromStdString(name)] =
            QString::fromStdString(wa::signal::serializeSenderKeyState(state));
        if (q->saveCredentials()) return true;
        q->m_senderKeyJson = old;
        return false;
    }

private:
    WhatsAppDirect *q;
};

bool WhatsAppDirect::CredsStore::commitSessionAndSenderKey(
        const std::string &address, const wa::signal::Record &record, const Bytes &identity,
        bool removePreKey, uint32_t preKeyId, wa::signal::SenderKeyStore &store,
        const std::string &name, const wa::signal::SenderKeyState &state) {
    // Only the companion store backed by this same credentials document can
    // participate in the transaction.
    if (&store != static_cast<wa::signal::SenderKeyStore *>(q->m_senderKeys)) return false;
    return commit(address, record, identity, removePreKey, preKeyId, &name, &state);
}

WhatsAppDirect::WhatsAppDirect(QObject *parent)
    : QObject(parent),
      m_store(0),
      m_senderKeys(0),
      m_net(0),
      m_connectionEpoch(0),
      m_nextPreKeyId(1),
      m_lastUploadedPreKeyId(0),
      m_pendingPreKeyUploadLast(0),
      m_historyLoaded(false),
      m_historyCacheWritable(true),
      m_restoringHistory(false),
      m_preKeysUploaded(false),
      m_noise(0),
      m_pairingActive(false),
      m_signedPreKeyId(1),
      m_registrationId(0),
      m_browserOs("Ubuntu"),
      m_browserName("Chrome"),
      m_syncFullHistory(true),
      m_markOnlineOnConnect(true),
      m_hasMe(false),
      m_connected(false),
      m_opening(false),
      m_handshakeDone(false),
      m_manualDisconnect(false),
      m_resetting(false),
      m_logoutIncomplete(false),
      m_reconnectAttempts(0),
      m_appVersionPrimary(2),
      m_appVersionSecondary(3000),
      m_appVersionTertiary(1035939187) {
    m_keepAlive.setInterval(30000);   // keepAliveIntervalMs
    connect(&m_keepAlive, SIGNAL(timeout()), this, SLOT(sendKeepAlive()));

    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, SIGNAL(timeout()), this, SLOT(onReconnectTimeout()));
    m_preKeyUploadTimer.setSingleShot(true);
    m_preKeyUploadTimer.setInterval(30000);
    connect(&m_preKeyUploadTimer, SIGNAL(timeout()), this, SLOT(onPreKeyUploadTimeout()));
    m_pairingTimer.setSingleShot(true);
    connect(&m_pairingTimer, SIGNAL(timeout()), this, SLOT(advancePairingQr()));
    m_historySaveTimer.setSingleShot(true);
    m_historySaveTimer.setInterval(1000);
    connect(&m_historySaveTimer, SIGNAL(timeout()), this, SLOT(saveHistoryCache()));

    connect(&m_socket, SIGNAL(connected()), this, SLOT(onConnected()));
    connect(&m_socket, SIGNAL(disconnected()), this, SLOT(onDisconnected()));
    connect(&m_socket, SIGNAL(binaryMessageReceived(QByteArray)), this,
            SLOT(onBinaryMessage(QByteArray)));
    connect(&m_socket, SIGNAL(error(QString)), this, SLOT(onSocketError(QString)));

    m_net = new QNetworkAccessManager(this);
    m_store = new CredsStore(this);
    m_senderKeys = new SenderKeysStore(this);

    m_credsPath = QDir::homePath() + "/.openknot-qt/creds.json";
}

WhatsAppDirect::~WhatsAppDirect() {
    if (m_historySaveTimer.isActive()) saveHistoryCache();
    delete m_noise;
    delete m_store;
    delete m_senderKeys;  // m_net is a QObject child
}

void WhatsAppDirect::setCredentialsPath(const QString &path) {
    if (path == m_credsPath) return;
    if (m_resetting || m_logoutIncomplete || m_connected || m_opening) {
        emit connectionUpdate("error", "Disconnect and finish logout before changing credentials path");
        return;
    }
    // Persist any pending old-account cache before changing identity.
    const quint64 epoch = m_connectionEpoch;
    if (m_historySaveTimer.isActive()) saveHistoryCache();
    if (epoch != m_connectionEpoch || m_resetting || m_logoutIncomplete || m_connected || m_opening) return;
    // Do not reuse history, CDN credentials, device bundles, or callbacks
    // from a different credentials file. Preserve the old file on disk.
    m_resetting = true;
    clearAccountState();
    disconnectFromWhatsApp();
    m_credsPath = path;
    m_resetting = false;
}

void WhatsAppDirect::setBrowser(const QString &os, const QString &browser) {
    m_browserOs = os;
    m_browserName = browser;
}

// ─── Credentials ────────────────────────────────────────────────────────────

QByteArray WhatsAppDirect::randomBytes32() {
    const Bytes b = wa::crypto::randomBytes(32);
    return toQ(b);
}

void WhatsAppDirect::generateNewCredentials() {
    // structs from Baileys auth-utils: noiseKey (Curve25519 X25519),
    // signedIdentityKey (same curve), signedPreKey (curve key + signature),
    // registrationId (uint14-ish random), advSecretKey (32 random bytes).
    const wa::crypto::CurveKeyPair noise = wa::crypto::generateCurveKeyPair();
    m_noisePriv = toQ(noise.priv);
    m_noisePub = toQ(noise.pub);

    const wa::crypto::CurveKeyPair identity = wa::crypto::generateCurveKeyPair();
    m_identityPriv = toQ(identity.priv);
    m_identityPub = toQ(identity.pub);

    const wa::crypto::CurveKeyPair preKey = wa::crypto::generateCurveKeyPair();
    m_signedPreKeyPriv = toQ(preKey.priv);
    m_signedPreKeyPub = toQ(preKey.pub);
    // The server (and the peer) verify an XEdDSA signature over the *prefixed*
    // 33-byte signed pre-key, exactly like libsignal's generateSignedPreKey.
    Bytes prefixedSignedKey = toStd(m_signedPreKeyPub);
    prefixedSignedKey.insert(prefixedSignedKey.begin(), 0x05);
    m_signedPreKeySig = toQ(wa::crypto::xeddsaSign(toStd(m_identityPriv), prefixedSignedKey));
    m_signedPreKeyId = 1;

    // Baileys: a random 14-bit registration id.
    m_registrationId = registrationIdFromRandom(wa::crypto::randomBytes(2));
    m_advSecretKey = randomBytes32();
    m_meJid.clear();
    m_accountIdentity.clear();
    m_hasMe = false;
    m_preKeys = QJsonArray();
    m_sessions = QJsonObject();
    m_trustedIdentities = QJsonObject();
    m_senderKeyJson = QJsonObject();
    m_nextPreKeyId = 1;
    m_lastUploadedPreKeyId = 0;
    m_pendingPreKeyUploadId.clear();
    m_pendingPreKeyUploadLast = 0;
    m_preKeysUploaded = false;
    ensurePreKeys(30);   // INITIAL_PREKEY_COUNT
    if (!saveCredentials()) throw std::runtime_error("cannot save new credentials");
}

bool WhatsAppDirect::loadCredentials() {
    // Recover the last complete file if a previous replacement was interrupted.
    const QString backup = m_credsPath + ".bak";
    if (!QFile::exists(m_credsPath) && QFile::exists(backup) && !QFile::rename(backup, m_credsPath))
        return false;
    QFile f(m_credsPath);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    // Old builds merged different devices into one session and did not store
    // trust pins. Never silently reinterpret those credentials as trusted.
    if (o.value("identityTrustVersion").toInt(0) != 2 ||
        !o.value("trustedIdentities").isObject() || !o.value("sessions").isObject() ||
        !o.value("senderKeys").isObject() || !o.value("preKeys").isArray()) return false;
    m_noisePriv = fromB64(o.value("noisePriv").toString());
    m_noisePub = fromB64(o.value("noisePub").toString());
    m_identityPriv = fromB64(o.value("identityPriv").toString());
    m_identityPub = fromB64(o.value("identityPub").toString());
    m_signedPreKeyPriv = fromB64(o.value("signedPreKeyPriv").toString());
    m_signedPreKeyPub = fromB64(o.value("signedPreKeyPub").toString());
    m_signedPreKeySig = fromB64(o.value("signedPreKeySig").toString());
    if (!jsonUInt(o.value("signedPreKeyId"), 1, 0xffffffu, m_signedPreKeyId)) return false;
    m_registrationId = quint32(o.value("registrationId").toInt(0));
    m_advSecretKey = fromB64(o.value("advSecretKey").toString());
    m_accountIdentity = fromB64(o.value("accountIdentity").toString());
    m_meJid = o.value("meJid").toString();
    m_hasMe = !m_meJid.isEmpty();
    m_preKeys = o.value("preKeys").toArray();
    m_sessions = o.value("sessions").toObject();
    m_trustedIdentities = o.value("trustedIdentities").toObject();
    m_senderKeyJson = o.value("senderKeys").toObject();
    if (!jsonUInt(o.value("nextPreKeyId"), 1, 0x1000000u, m_nextPreKeyId) ||
        !jsonUInt(o.value("lastUploadedPreKeyId"), 0, 0xffffffu, m_lastUploadedPreKeyId) ||
        m_lastUploadedPreKeyId >= m_nextPreKeyId) return false;
    QSet<quint32> preKeyIds;
    for (int i = 0; i < m_preKeys.size(); ++i) {
        quint32 id = 0;
        wa::signal::KeyPair pair;
        if (!decodePreKey(m_preKeys.at(i), id, pair) || id >= m_nextPreKeyId || preKeyIds.contains(id))
            return false;
        preKeyIds.insert(id);
    }
    m_preKeysUploaded = o.value("preKeysUploaded").toBool(false);

    if (o.contains("appVersion")) {
        const QJsonObject v = o.value("appVersion").toObject();
        m_appVersionPrimary = quint32(v.value("primary").toInt(2));
        m_appVersionSecondary = quint32(v.value("secondary").toInt(3000));
        m_appVersionTertiary = quint32(v.value("tertiary").toInt(1035939187));
    }
    Bytes prefixedSigned = toStd(m_signedPreKeyPub);
    prefixedSigned.insert(prefixedSigned.begin(), 0x05);
    return m_noisePriv.size() == 32 && m_noisePub.size() == 32 &&
           m_identityPriv.size() == 32 && m_identityPub.size() == 32 &&
           m_signedPreKeyPriv.size() == 32 && m_signedPreKeyPub.size() == 32 &&
           m_signedPreKeySig.size() == 64 && m_advSecretKey.size() == 32 &&
           wa::crypto::x25519PublicFromPrivate(toStd(m_noisePriv)) == toStd(m_noisePub) &&
           wa::crypto::x25519PublicFromPrivate(toStd(m_identityPriv)) == toStd(m_identityPub) &&
           wa::crypto::x25519PublicFromPrivate(toStd(m_signedPreKeyPriv)) == toStd(m_signedPreKeyPub) &&
           wa::crypto::xeddsaVerify(toStd(m_identityPub), prefixedSigned, toStd(m_signedPreKeySig)) &&
           m_nextPreKeyId >= 1 && m_nextPreKeyId <= 0x1000000u &&
           (!m_hasMe || wa::pairing::validateAccount(toStd(m_accountIdentity), toStd(m_identityPub)));
}

bool WhatsAppDirect::saveCredentials() {
    if (!QDir().mkpath(QFileInfo(m_credsPath).absolutePath())) return false;
    QJsonObject o;
    o["identityTrustVersion"] = 2;
    o["noisePriv"] = b64(m_noisePriv);
    o["noisePub"] = b64(m_noisePub);
    o["identityPriv"] = b64(m_identityPriv);
    o["identityPub"] = b64(m_identityPub);
    o["signedPreKeyPriv"] = b64(m_signedPreKeyPriv);
    o["signedPreKeyPub"] = b64(m_signedPreKeyPub);
    o["signedPreKeySig"] = b64(m_signedPreKeySig);
    o["signedPreKeyId"] = int(m_signedPreKeyId);
    o["registrationId"] = int(m_registrationId);
    o["advSecretKey"] = b64(m_advSecretKey);
    o["accountIdentity"] = b64(m_accountIdentity);
    o["meJid"] = m_meJid;
    o["preKeys"] = m_preKeys;
    o["sessions"] = m_sessions;
    o["trustedIdentities"] = m_trustedIdentities;
    o["senderKeys"] = m_senderKeyJson;
    o["nextPreKeyId"] = int(m_nextPreKeyId);
    o["lastUploadedPreKeyId"] = int(m_lastUploadedPreKeyId);
    o["preKeysUploaded"] = m_preKeysUploaded;
    QJsonObject v;
    v["primary"] = int(m_appVersionPrimary);
    v["secondary"] = int(m_appVersionSecondary);
    v["tertiary"] = int(m_appVersionTertiary);
    o["appVersion"] = v;
    const QByteArray data = QJsonDocument(o).toJson(QJsonDocument::Indented);
    const QString temp = m_credsPath + ".tmp";
    const QString backup = m_credsPath + ".bak";
    QFile::remove(temp);
    QFile file(temp);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(data) != data.size() || !file.flush()) {
        file.close();
        QFile::remove(temp);
        emit logLine("[direct] cannot write credentials: " + m_credsPath);
        return false;
    }
    file.close();
    if (file.error() != QFile::NoError) {
        QFile::remove(temp);
        emit logLine("[direct] error closing credentials: " + m_credsPath);
        return false;
    }
    const bool hadOriginal = QFile::exists(m_credsPath);
    if (hadOriginal && QFile::exists(backup) && !QFile::remove(backup)) {
        QFile::remove(temp); return false;
    }
    if (hadOriginal && !QFile::rename(m_credsPath, backup)) {
        QFile::remove(temp); return false;
    }
    if (!QFile::rename(temp, m_credsPath)) {
        if (hadOriginal && !QFile::rename(backup, m_credsPath))
            emit logLine("[direct] credentials recovery needed: " + backup);
        QFile::remove(temp);
        return false;
    }
    if (hadOriginal) QFile::remove(backup);
    return true;
}

// ─── Connection lifecycle ───────────────────────────────────────────────────

void WhatsAppDirect::connectToWhatsApp() {
    if (m_resetting) return;
    if (m_logoutIncomplete) {
        emit connectionUpdate("error", "Finish removing credential files before reconnecting");
        return;
    }
    if (m_connected) {
        requestPairingQr();
        return;
    }
    if (m_opening) return;
    m_reconnectTimer.stop();
    m_manualDisconnect = false;
    m_handshakeDone = false;
    m_pairingTimer.stop();
    m_pairingRefs.clear();
    m_currentPairingQr.clear();
    m_pairingActive = false;

    if (!loadCredentials()) {
        if (QFile::exists(m_credsPath) || QFile::exists(m_credsPath + ".bak")) {
            m_manualDisconnect = true;
            emit connectionUpdate("error", "Credentials are invalid or could not be recovered; existing data was not overwritten");
            return;
        }
        DLOG(this, "no credentials found - generating a new device identity");
        try {
            generateNewCredentials();
        } catch (const std::exception &e) {
            m_manualDisconnect = true;
            const QString error = QString::fromUtf8(e.what());
            emit connectionUpdate("error", error);
            DLOG(this, "identity generation failed: " + error);
            return;
        }
    }

    if (m_hasMe && !m_historyLoaded) {
        const quint64 epoch = m_connectionEpoch;
        restoreHistoryCache();
        if (epoch != m_connectionEpoch || m_manualDisconnect) return;
    }

    // WhatsApp requires the browser Origin and a desktop User-Agent; both go
    // into the HTTP upgrade request of the transport.
    const QString userAgent =
        QString("Mozilla/5.0 (%1) AppleWebKit/537.36 (KHTML, like Gecko) "
                "Chrome/120.0.0.0 Safari/537.36").arg(m_browserOs);

    // Symbian is the platform where TLS is most likely to be missing: Qt's
    // QSslSocket needs an OpenSSL build, and a phone without it fails the
    // handshake with no useful error. Say so up front.
    if (!QSslSocket::supportsSsl()) {
        DLOG(this, "WARNING: this Qt build has no TLS (QSslSocket::supportsSsl() "
                   "is false) - direct mode cannot connect");
    } else {
#if QT_VERSION >= QT_VERSION_CHECK(4, 8, 0)
        DLOG(this, "TLS: " + QSslSocket::sslLibraryVersionString());
#else
        DLOG(this, "TLS: available");
#endif
    }

    m_opening = true;
    emit connectionUpdate("connecting", "opening websocket");
    DLOG(this, "connecting to " + QString::fromLatin1(kWebSocketUrl));
    m_socket.open(QUrl(QString::fromLatin1(kWebSocketUrl)), kOrigin, userAgent.toUtf8());
}

void WhatsAppDirect::disconnectFromWhatsApp() {
    m_manualDisconnect = true;
    m_opening = false;
    m_keepAlive.stop();
    m_reconnectTimer.stop();
    m_preKeyUploadTimer.stop();
    m_pendingPreKeyUploadId.clear();
    m_pendingPreKeyUploadLast = 0;
    m_pairingTimer.stop();
    m_pairingActive = false;
    m_pairingRefs.clear();
    m_currentPairingQr.clear();
    const quint64 before = m_connectionEpoch;
    m_socket.close();
    // close/abort only emits disconnected for an upgraded socket; cleanup is
    // also needed while opening, and must not run twice after a synchronous signal.
    if (m_connectionEpoch == before) onDisconnected();
}

void WhatsAppDirect::clearAccountState() {
    m_bundleCache.clear(); m_groupCache.clear(); m_mediaIndex.clear();
    m_mediaConn = wa::media::MediaConn();
    m_historySaveTimer.stop();
    m_history = wa::history::SyncData();
    m_historyLoaded = false; m_historyCacheWritable = true; m_restoringHistory = false;
    m_accountIdentity.clear(); m_noisePriv.clear(); m_noisePub.clear();
    m_identityPriv.clear(); m_identityPub.clear();
    m_signedPreKeyPriv.clear(); m_signedPreKeyPub.clear(); m_signedPreKeySig.clear();
    m_advSecretKey.clear(); m_ephPriv.clear(); m_ephPub.clear(); m_keyEnc.clear();
    m_preKeys = QJsonArray(); m_sessions = QJsonObject();
    m_trustedIdentities = QJsonObject(); m_senderKeyJson = QJsonObject();
    m_meJid.clear(); m_hasMe = false;
    m_nextPreKeyId = 1; m_lastUploadedPreKeyId = 0; m_preKeysUploaded = false;
    m_signedPreKeyId = 1; m_registrationId = 0;
}

void WhatsAppDirect::logout() {
    if (m_resetting) return;
    m_resetting = true;
    const QString currentHistoryPath = historyCachePath();
    if (!currentHistoryPath.isEmpty()) m_logoutHistoryPath = currentHistoryPath;
    const QString historyPath = m_logoutHistoryPath;
    // Discard all account-scoped caches before cancellation emits callbacks.
    clearAccountState();
    disconnectFromWhatsApp();
    bool removed = true;
    QStringList files = QStringList() << m_credsPath << m_credsPath + ".bak" << m_credsPath + ".tmp";
    if (!historyPath.isEmpty()) files << historyPath << historyPath + ".bak" << historyPath + ".tmp";
    for (int i = 0; i < files.size(); ++i)
        if (QFile::exists(files.at(i)) && !QFile::remove(files.at(i))) removed = false;
    m_logoutIncomplete = !removed;
    m_resetting = false;
    if (!removed) {
        emit connectionUpdate("error", "Could not remove all credentials or history files; logout is incomplete");
        return;
    }
    m_logoutHistoryPath.clear();
    emit loggedOut();
}

void WhatsAppDirect::requestPairingQr() {
    if (!m_currentPairingQr.isEmpty()) emit qrCode(m_currentPairingQr);
    else DLOG(this, "no active pairing QR; connect to request one");
}

void WhatsAppDirect::onConnected() {
    m_opening = false;
    m_connected = true;
    m_reconnectAttempts = 0;
    emit connectionUpdate("connected", "websocket open");
    if (!m_connected || !m_socket.isConnected() || m_manualDisconnect) return;

    try {
        // Builds a fresh Noise handler with a new ephemeral key.
        if (!sendClientHello()) {
            emit connectionUpdate("error", "could not send Noise ClientHello");
            m_socket.abort();
            if (m_connected) onDisconnected();
        }
    } catch (const std::exception &e) {
        m_manualDisconnect = true;
        const QString error = QString::fromUtf8(e.what());
        emit connectionUpdate("error", error);
        DLOG(this, "could not start handshake: " + error);
        m_socket.abort();
    }
}

void WhatsAppDirect::cancelNetworkRequests() {
    const QSet<QNetworkReply *> replies = m_networkReplies;
    m_networkReplies.clear();
    QList<QPair<QString, QString> > downloads;
    for (QSet<QNetworkReply *>::const_iterator it = replies.constBegin(); it != replies.constEnd(); ++it) {
        QNetworkReply *reply = *it;
        if (reply->property("openknotRequestKind").toString() == "download")
            downloads.append(qMakePair(reply->property("openknotChatJid").toString(),
                                       reply->property("openknotMessageId").toString()));
        // abort() can emit finished synchronously. Disconnect first, and remove
        // tracking before notifying any observers.
        QObject::disconnect(reply, 0, this, 0);
        reply->abort();
        reply->deleteLater();
    }
    for (int i = 0; i < downloads.size(); ++i)
        emit mediaFailed(downloads.at(i).first, downloads.at(i).second, "connection closed during download");
}

void WhatsAppDirect::onDisconnected() {
    ++m_connectionEpoch;
    const bool wasConnected = m_connected;
    m_connected = false;
    m_opening = false;
    m_handshakeDone = false;
    m_keepAlive.stop();
    m_pairingTimer.stop();
    m_pairingActive = false;
    m_pairingRefs.clear();
    m_currentPairingQr.clear();
    m_preKeyUploadTimer.stop();
    m_pendingPreKeyUploadId.clear();
    m_pendingPreKeyUploadLast = 0;
    // IQ responses from the old socket cannot resolve pending operations on
    // the new one. Remove first, then notify, to tolerate reentrant callbacks.
    const QHash<QString, PendingSend> sends = m_pendingSends;
    const QHash<QString, PendingSend> groupMeta = m_pendingGroupMeta;
    const QHash<QString, PendingGroupOp> groupOps = m_pendingGroupOps;
    const QHash<QString, PendingUpload> uploads = m_pendingUploads;
    m_pendingSends.clear(); m_pendingGroupMeta.clear();
    m_pendingGroupOps.clear(); m_waitingForMediaConn.clear(); m_pendingUploads.clear();
    m_mediaConn = wa::media::MediaConn();
    cancelNetworkRequests();
    for (QHash<QString, PendingSend>::const_iterator it = sends.constBegin(); it != sends.constEnd(); ++it)
        emit sendResult(it.value().msgId, false, "connection lost while requesting device bundles");
    for (QHash<QString, PendingSend>::const_iterator it = groupMeta.constBegin(); it != groupMeta.constEnd(); ++it)
        emit sendResult(it.value().msgId, false, "connection lost while requesting group metadata");
    for (QHash<QString, PendingUpload>::const_iterator it = uploads.constBegin(); it != uploads.constEnd(); ++it)
        emit sendResult(it.value().send.msgId, false, "connection lost during media upload");
    for (QHash<QString, PendingGroupOp>::const_iterator it = groupOps.constBegin(); it != groupOps.constEnd(); ++it)
        emit groupActionResult(it.value().kind, it.value().jid, false, "connection lost while requesting group action");
    if (wasConnected) emit connectionUpdate("close", m_manualDisconnect ? "manual" : "socket closed");

    if (!m_manualDisconnect && !m_connected && !m_opening) {
        DLOG(this, "disconnected - reconnecting in 5s");
        m_reconnectTimer.start(5000);
    }
}

void WhatsAppDirect::onSocketError(const QString &reason) {
    m_opening = false;
    emit connectionUpdate("error", reason);
    DLOG(this, "socket error: " + reason);
    // Before the WebSocket upgrade there is no disconnected signal. Once
    // upgraded, onDisconnected owns reconnect scheduling instead.
    if (!m_connected && !m_manualDisconnect && !m_reconnectTimer.isActive())
        m_reconnectTimer.start(5000);
}

// ─── Handshake ─────────────────────────────────────────────────────────────

bool WhatsAppDirect::sendClientHello() {
    // Baileys generates a fresh ephemeral pair per socket and builds the Noise
    // handler on it; the long-lived creds noiseKey is only used in ClientFinish.
    const wa::crypto::CurveKeyPair eph = wa::crypto::generateCurveKeyPair();
    m_ephPriv = toQ(eph.priv);
    m_ephPub = toQ(eph.pub);
    // std::make_unique is C++14; the Symbian toolchain stops earlier.
    delete m_noise;   // a reconnect replaces the handler
    m_noise = new wa::noise::NoiseHandler(eph.priv, eph.pub);

    wa::proto::ClientHello hello;
    hello.ephemeral = eph.pub;

    const Bytes encoded = wa::proto::encodeClientHello(hello);
    const Bytes frame = m_noise->encodeFrame(encoded);
    if (!m_socket.sendBinaryMessage(toQ(frame))) return false;
    DLOG(this, QString("ClientHello queued (%1 bytes)").arg(frame.size()));
    return true;
}

bool WhatsAppDirect::handleServerHello(const QByteArray &frame) {
    // decodeFrames has reassembled the 3-byte-prefixed Noise frame.
    wa::proto::ServerHello hello;
    if (!wa::proto::decodeServerHello(toStd(frame), hello)) {
        streamError("handshake", "could not decode ServerHello");
        return false;
    }

    uint64_t serial = 0;
    bool certValid = false;
    Bytes keyEnc;
    try {
        keyEnc = m_noise->processHandshake(hello, toStd(m_noisePriv), toStd(m_noisePub),
                                           &serial, &certValid);
    } catch (const std::exception &e) {
        streamError("handshake", QString::fromUtf8(e.what()));
        return false;
    }
    if (!certValid) {
        emit streamError("handshake", "server certificate verification failed");
        return false;
    }
    m_keyEnc = toQ(keyEnc);
    DLOG(this, "ServerHello processed - Noise keys mixed");
    return sendClientFinish();
}

bool WhatsAppDirect::sendClientFinish() {
    wa::proto::ClientPayload payload;
    payload.connectType = 1;      // WIFI_UNKNOWN
    payload.connectReason = 1;    // USER_ACTIVATED
    payload.hasUserAgent = true;
    payload.userAgent.platform = 1;   // WEB
    payload.userAgent.appVersion.primary = m_appVersionPrimary;
    payload.userAgent.appVersion.secondary = m_appVersionSecondary;
    payload.userAgent.appVersion.tertiary = m_appVersionTertiary;
    payload.userAgent.localeCountryIso31661Alpha2 = "US";
    payload.webSubPlatform = 0;       // WEB_BROWSER
    payload.hasPassive = true;
    payload.passive = false;

    if (!m_hasMe) {
        // Registration (QR pairing) payload, mirroring generateRegistrationNode.
        payload.hasPull = true;
        payload.pull = false;
        payload.hasDevicePairingData = true;

        wa::proto::DevicePairingData &d = payload.devicePairingData;
        d.eRegid = wa::proto::encodeBigEndian(m_registrationId);
        d.eKeytype = wa::compat::bytes(5);   // KEY_BUNDLE_TYPE
        d.eIdent = toStd(m_identityPub);
        d.eSkeyId = wa::proto::encodeBigEndian(m_signedPreKeyId, 3);
        d.eSkeyVal = toStd(m_signedPreKeyPub);
        d.eSkeySig = toStd(m_signedPreKeySig);
        const std::string versionStr = QString("%1.%2.%3")
                                           .arg(m_appVersionPrimary)
                                           .arg(m_appVersionSecondary)
                                           .arg(m_appVersionTertiary)
                                           .toStdString();
        d.buildHash = wa::proto::md5(Bytes(versionStr.begin(), versionStr.end()));
        d.deviceProps = wa::proto::encodeDeviceProps(
            m_browserOs.toStdString(), 15 /* CHROME platform type */, m_syncFullHistory,
            wa::proto::HistorySyncConfig());
    } else {
        // Login payload, mirroring generateLoginNode.
        const wa::Jid me = wa::jidDecode(m_meJid.toStdString());
        payload.username = QString::fromStdString(me.user).toULongLong();
        payload.hasDevice = true;
        payload.device = quint32(me.device > 0 ? me.device : 0);
        payload.hasPull = true;
        payload.pull = true;
    }

    const Bytes plain = wa::proto::encodeClientPayload(payload);
    const Bytes encPayload = m_noise->encrypt(plain);

    wa::proto::ClientFinish finish;
    finish.staticKey = toStd(m_keyEnc);
    finish.payload = encPayload;
    const Bytes finishBytes = wa::proto::encodeClientFinish(finish);
    const Bytes frame = m_noise->encodeFrame(finishBytes);
    if (!m_socket.sendBinaryMessage(toQ(frame))) {
        emit streamError("handshake", "could not send Noise ClientFinish");
        return false;
    }

    m_noise->finishInit();
    m_handshakeDone = true;
    startKeepAlive();
    DLOG(this, QString("ClientFinish queued (%1) - Noise transport initialized")
                   .arg(m_hasMe ? "login" : "registration"));
    emit transportReady();
    return true;
}

void WhatsAppDirect::startKeepAlive() { m_keepAlive.start(); }

void WhatsAppDirect::sendKeepAlive() {
    if (!m_connected || !m_handshakeDone) return;
    BinaryNode iq("iq");
    iq.setAttr("id", QString("ping-%1").arg(QDateTime::currentMSecsSinceEpoch()).toStdString());
    iq.setAttr("type", "get");
    iq.setAttr("to", "s.whatsapp.net");
    iq.setAttr("xmlns", "urn:xmpp:ping");
    sendNode(iq);
}

// ─── Stanza plumbing ───────────────────────────────────────────────────────

void WhatsAppDirect::onReconnectTimeout() {
    if (m_manualDisconnect) return;
    ++m_reconnectAttempts;
    emit connectionUpdate("connecting", QString("reconnect #%1").arg(m_reconnectAttempts));
    connectToWhatsApp();
}

class WhatsAppDirect::FrameHandler {
public:
    explicit FrameHandler(WhatsAppDirect *owner) : owner_(owner) {}
    void operator()(const Bytes &frame) { owner_->onNoiseFrame(frame); }
private:
    WhatsAppDirect *owner_;
};

void WhatsAppDirect::onNoiseFrame(const Bytes &frame) {
    if (m_manualDisconnect) return;
    if (!m_handshakeDone) {
        if (!handleServerHello(toQ(frame))) {
            // A transport failure while sending ClientFinish is retryable;
            // an authenticated-handshake failure on an open socket is not.
            if (!m_socket.isConnected() && !m_manualDisconnect) {
                if (m_connected) onDisconnected();
                return;
            }
            // Never continue with a partially mixed or unauthenticated handshake.
            m_manualDisconnect = true;
            emit connectionUpdate("error", "Noise handshake failed");
            m_socket.abort();
        }
        return;
    }
    if (frame.empty()) {
        emit streamError("decrypt", "frame authentication failed");
        m_manualDisconnect = true;
        emit connectionUpdate("error", "Noise frame authentication failed");
        m_socket.abort();
        return;
    }
    wa::binary::DecodeResult res = wa::binary::decode(frame);
    if (!res.ok) {
        DLOG(this, "failed to decode frame: " + QString::fromStdString(res.error));
        return;
    }
    handleNode(res.node);
}

void WhatsAppDirect::onBinaryMessage(const QByteArray &data) {
    if (!m_noise) return;

    // WebSocket message boundaries need not coincide with Noise frame boundaries.
    // The same decoder buffers both the initial hello and transport frames.
    m_noise->decodeFrames(toStd(data), FrameHandler(this));
}

bool WhatsAppDirect::sendNode(const BinaryNode &node) {
    // Application nodes must never be sent in the unencrypted Noise handshake.
    if (!m_noise || !m_connected || !m_handshakeDone || !m_socket.isConnected()) return false;
    try {
        const Bytes encoded = wa::binary::encode(node);
        const Bytes frame = m_noise->encodeFrame(encoded);
        if (m_socket.sendBinaryMessage(toQ(frame))) return true;
    } catch (const std::exception &e) {
        emit streamError("transport", QString::fromUtf8(e.what()));
    }
    // A frame may already have advanced the Noise nonce: discard this
    // connection rather than continuing after an uncertain send.
    m_socket.abort();
    return false;
}

void WhatsAppDirect::handleNode(const BinaryNode &node) {
    const QString tag = QString::fromStdString(node.tag);

    QVariantMap attrs;
    for (size_t i = 0; i < node.attrs.size(); ++i) {
        attrs[QString::fromStdString(node.attrs[i].first)] = QString::fromStdString(node.attrs[i].second);
    }
    emit nodeReceived(tag, attrs);

    if (tag == "success") { handleSuccess(node); return; }
    if (tag == "failure") {
        const QString reason = attrs.value("reason").toString();
        if (reason == "401" || attrs.value("status").toString() == "401") {
            logout();
        } else {
            emit connectionUpdate("close", "failure: " + reason);
        }
        return;
    }
    if (tag == "stream:error") {
        const BinaryNode *code = node.child("code");
        emit streamError(code ? QString::fromStdString(code->text) : "unknown",
                         QString::fromStdString(node.attrOr("reason")));
        return;
    }
    if (tag == "iq") {
        // Answers to our <iq xmlns=encrypt><key/></iq> key requests.
        const QString iqId = QString::fromStdString(node.attrOr("id"));
        const QString iqType = attrs.value("type").toString();
        if (!m_pendingPreKeyUploadId.isEmpty() && iqId == m_pendingPreKeyUploadId &&
            (iqType == "result" || iqType == "error")) {
            const quint32 acknowledged = m_pendingPreKeyUploadLast;
            m_preKeyUploadTimer.stop();
            m_pendingPreKeyUploadId.clear();
            m_pendingPreKeyUploadLast = 0;
            if (iqType == "error") {
                DLOG(this, "pre-key upload rejected by server");
                m_manualDisconnect = true;
                emit streamError("prekeys", "server rejected pre-key upload");
                m_socket.abort();
                return;
            }
            const quint32 oldLast = m_lastUploadedPreKeyId;
            const bool oldUploaded = m_preKeysUploaded;
            m_lastUploadedPreKeyId = qMax(m_lastUploadedPreKeyId, acknowledged);
            m_preKeysUploaded = true;
            if (!saveCredentials()) {
                m_lastUploadedPreKeyId = oldLast;
                m_preKeysUploaded = oldUploaded;
                emit streamError("prekeys", "could not save pre-key upload acknowledgement");
                m_manualDisconnect = true; m_socket.abort(); return;
            }
            DLOG(this, QString("server acknowledged pre-keys through %1").arg(acknowledged));
            return;
        }
        // Answers to group administration IQs (create/join/leave/participants/
        // subject/description/invite).
        if (m_pendingGroupOps.contains(iqId)) {
            handleGroupOpResult(iqId, node);
            return;
        }
        if (m_pendingSends.contains(iqId) && (iqType == "result" || iqType == "error")) {
            finishSend(iqId, node);
            return;
        }
        // Answers to <iq xmlns=w:m><media_conn/></iq>.
        if (m_waitingForMediaConn.contains(iqId) &&
            (iqType == "error" || (iqType == "result" && node.child("media_conn")))) {
            wa::media::MediaConn conn;
            std::string mediaError;
            if (!wa::media::parseMediaConn(node, conn, mediaError)) {
                DLOG(this, "media_conn failed: " + QString::fromStdString(mediaError));
                if (m_waitingForMediaConn.contains(iqId)) {
                    const PendingSend waiting = m_waitingForMediaConn.take(iqId);
                    if (m_pendingUploads.contains(waiting.msgId)) {
                        m_pendingUploads.remove(waiting.msgId);
                        emit sendResult(waiting.msgId, false,
                                        QString::fromStdString(mediaError));
                    }
                }
                return;
            }
            conn.fetchedAt = qt_now_secs();
            m_mediaConn = conn;
            // Detach the entire wait list before any log/progress callbacks can
            // disconnect and clear the original hash. Pending uploads remain
            // tracked until completion or cancellation.
            const QHash<QString, PendingSend> waiting = m_waitingForMediaConn;
            m_waitingForMediaConn.clear();
            const quint64 epoch = m_connectionEpoch;
            DLOG(this, QString("media connection ready (host %1, ttl %2s)")
                           .arg(QString::fromStdString(conn.hostname))
                           .arg(conn.ttlSeconds));
            for (QHash<QString, PendingSend>::const_iterator it = waiting.constBegin();
                 it != waiting.constEnd() && epoch == m_connectionEpoch; ++it)
                startMediaUpload(it.value());
            return;
        }
        // Answers to our <iq xmlns=w:g2><query/></iq> group metadata requests.
        if (m_pendingGroupMeta.contains(iqId) && (iqType == "result" || iqType == "error")) {
            const PendingSend pending = m_pendingGroupMeta.take(iqId);
            wa::messaging::GroupInfo info;
            std::string error;
            if (!wa::messaging::parseGroupMetadata(node, info, error)) {
                emit sendResult(pending.msgId, false, QString::fromStdString(error));
                DLOG(this, "group metadata failed for " + pending.jid + ": " +
                               QString::fromStdString(error));
                return;
            }
            if (info.subject.empty())
                info.subject = pending.jid.toStdString();
            m_groupCache.insert(pending.jid, info);
            Chat chat = chatModelFor(info.jid);
            chat.name = QString::fromStdString(info.subject);
            chat.isGroup = true;
            emit chatUpdated(chat);
            fetchGroupBundles(pending, info);
            return;
        }
        // <pair-device> arrives as an iq with type=set.
        if (node.child("pair-device")) {
            handlePairDevice(node);
        } else if (node.child("pair-success")) {
            handlePairSuccess(node);
        } else if (attrs.value("type").toString() == "get" &&
                   !attrs.value("xmlns").toString().isEmpty()) {
            replyToIq(node, "result");   // ack unknown server queries
        }
        return;
    }
    if (tag == "message") { handleEncryptedMessage(node); return; }
    if (tag == "receipt") { handleReceipt(node); return; }
    if (tag == "presence" || tag == "chatstate" || tag == "presence-update") {
        handlePresence(node);
        return;
    }
    if (tag == "notification") {
        const QString noteType = attrs.value("type").toString();
        // Group changes arrive as <notification type="w:gp2" from=group>.
        if (noteType == "w:gp2") handleGroupNotification(node);
        // The server asks for more one-time pre-keys when it is running low.
        else if (noteType == "encrypt") {
            const wa::BinaryNode *count = node.child("count");
            const int left = count ? std::atoi(count->attrOr("value", "0").c_str()) : 0;
            DLOG(this, QString("server wants more pre-keys (%1 left)").arg(left));
            if (m_meJid.size()) uploadPreKeys();
        }
        return;
    }
    if (tag == "ib") {
        // This stanza is not a HistorySync chunk and carries no progress.
        return;
    }
    if (tag == "ack") { return; }
    if (tag == "xmlstreamend") {
        emit connectionUpdate("close", "server closed the stream");
        return;
    }
}

void WhatsAppDirect::handlePairDevice(const BinaryNode &iq) {
    if (m_hasMe || iq.attrOr("type") != "set" || iq.attrOr("id").empty()) {
        emit streamError("pairing", "unexpected pair-device request");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    const std::vector<const BinaryNode *> pairs = iq.childrenNamed("pair-device");
    if (pairs.size() != 1) {
        emit streamError("pairing", "invalid pair-device request");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    const std::vector<const BinaryNode *> refs = pairs[0]->childrenNamed("ref");
    QStringList pending;
    for (size_t i = 0; i < refs.size(); ++i) {
        const BinaryNode *ref = refs[i];
        QString value;
        if (ref->contentType == BinaryNode::Content::Bytes) value = QString::fromUtf8(toQ(ref->bytes));
        else if (ref->contentType == BinaryNode::Content::Text) value = QString::fromStdString(ref->text);
        if (value.isEmpty() || value.contains(',') || value.contains(QChar(0))) {
            emit streamError("pairing", "invalid pairing reference");
            m_manualDisconnect = true; m_socket.abort(); return;
        }
        pending.append(value);
    }
    if (pending.isEmpty()) {
        emit streamError("pairing", "pair-device contains no references");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    if (!replyToIq(iq, "iq")) {
        emit streamError("pairing", "could not acknowledge pair-device");
        m_socket.abort(); return;
    }
    m_pairingTimer.stop();
    m_currentPairingQr.clear();
    m_pairingRefs = pending;
    m_pairingActive = true;
    advancePairingQr();
}

void WhatsAppDirect::advancePairingQr() {
    if (!m_pairingActive || !m_socket.isConnected()) return;
    if (m_pairingRefs.isEmpty()) {
        m_pairingActive = false; m_currentPairingQr.clear();
        emit connectionUpdate("error", "Pairing QR expired");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    const bool first = m_currentPairingQr.isEmpty();
    const QString ref = m_pairingRefs.takeFirst();
    m_currentPairingQr = ref + "," + b64(m_noisePub) + "," + b64(m_identityPub) + "," + b64(m_advSecretKey);
    emit qrCode(m_currentPairingQr);
    if (m_pairingActive) m_pairingTimer.start(first ? 60000 : 20000);
}

void WhatsAppDirect::handlePairSuccess(const BinaryNode &iq) {
    if (!m_pairingActive || m_hasMe) {
        emit streamError("pairing", "unexpected pair-success");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    wa::pairing::Result result;
    std::string error;
    try {
        if (!wa::pairing::configure(iq, toStd(m_advSecretKey), toStd(m_identityPriv),
                                     toStd(m_identityPub), result, error)) {
            emit streamError("pairing", QString::fromStdString(error));
            m_manualDisconnect = true; m_socket.abort(); return;
        }
    } catch (const std::exception &e) {
        emit streamError("pairing", QString::fromUtf8(e.what()));
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    // Persist the verified account before acknowledging pairing. If persistence
    // fails, do not tell the server the device was successfully paired.
    m_meJid = QString::fromStdString(result.jid);
    m_accountIdentity = toQ(result.account);
    m_hasMe = true;
    if (!saveCredentials()) {
        m_meJid.clear(); m_accountIdentity.clear(); m_hasMe = false;
        emit streamError("pairing", "could not save paired credentials");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    m_pairingTimer.stop(); m_pairingRefs.clear(); m_currentPairingQr.clear(); m_pairingActive = false;
    if (!sendNode(result.reply)) {
        emit connectionUpdate("error", "Pairing reply could not be sent; credentials were saved");
        return;
    }
    emit paired(m_meJid);
    emit connectionUpdate("connecting", "paired; waiting for server reconnect");
}

void WhatsAppDirect::handleSuccess(const BinaryNode &success) {
    Q_UNUSED(success)
    // A success stanza alone must never create or replace the paired identity.
    if (!m_hasMe || m_accountIdentity.isEmpty()) {
        emit streamError("pairing", "login success without an authenticated device identity");
        m_manualDisconnect = true; m_socket.abort(); return;
    }
    emit connectionUpdate("open", "logged in");
    DLOG(this, "connection established as " + m_meJid);

    // Publish one-time pre-keys so peers can open sessions with this device.
    uploadPreKeys();
}

bool WhatsAppDirect::replyToIq(const BinaryNode &iq, const QString &resultTag) {
    BinaryNode reply(resultTag.toStdString());
    reply.setAttr("id", iq.attrOr("id"));
    reply.setAttr("type", "result");
    reply.setAttr("to", iq.attrOr("from", "s.whatsapp.net"));
    return sendNode(reply);
}

// ─── Message decryption (Signal + WAProto) ─────────────────────────────────

void WhatsAppDirect::handleEncryptedMessage(const BinaryNode &node) {
    const std::string meJid = m_meJid.toStdString();
    wa::messaging::IncomingMessage msg;
    std::string error;

    if (!wa::messaging::decryptMessageNode(*m_store, m_senderKeys, node, meJid, msg,
                                          error)) {
        // Baileys sends a retry receipt so the sender re-encrypts with a fresh
        // pre-key message; we log instead (see QT_PORT.md §6).
        DLOG(this, "undecryptable message " + QString::fromStdString(msg.id) + ": " +
                       QString::fromStdString(error));
        emit messageStatus(QString::fromStdString(msg.chatJid),
                           QString::fromStdString(msg.id), "undecryptable");
        return;
    }

    DLOG(this, "decrypted message " + QString::fromStdString(msg.id) + " in " +
                   QString::fromStdString(msg.chatJid));
    emit messageStatus(QString::fromStdString(msg.chatJid),
                       QString::fromStdString(msg.id), "received");
    if (!msg.fromMe) sendReceipt(node);   // our own echoes are not acknowledged

    if (msg.hasHistorySync) {
        downloadHistory(msg.historySync);
        return;   // protocol messages are not shown in the chat
    }

    // Keep the CDN metadata of received media so downloadMedia() can fetch it
    // when the user asks (the message itself only carries the keys).
    wa::media::Type mediaType = wa::media::MediaImage;
    wa::waproto::MediaInfo mediaInfo;
    if (wa::media::mediaInfoOf(msg.message, mediaType, mediaInfo))
        registerMedia(QString::fromStdString(msg.chatJid), QString::fromStdString(msg.id), mediaType, mediaInfo);

    const Message model = messageModelFor(msg);
    if (!msg.message.hasProtocolMessage && (!model.text.isEmpty() || model.hasMedia)) {
        wa::waproto::WebMessageInfo entry;
        entry.hasMessage = true; entry.message = msg.message;
        entry.key.remoteJid = msg.chatJid; entry.key.id = msg.id;
        entry.key.fromMe = msg.fromMe; entry.key.participant = msg.participant;
        entry.participant = msg.senderJid; entry.pushName = msg.pushName;
        entry.messageTimestamp = msg.timestamp;
        const quint64 epoch = m_connectionEpoch;
        cacheMessage(entry, msg.chatJid);
        if (epoch != m_connectionEpoch) return;
    }
    emit messageAdded(model);

    QJsonObject json;
    json["id"] = model.id;
    json["chatJid"] = model.chatJid;
    json["fromMe"] = model.fromMe;
    json["senderJid"] = model.senderJid;
    json["pushName"] = QString::fromStdString(msg.pushName);
    json["text"] = model.text;
    json["timestamp"] = model.timestamp;
    json["isGroup"] = msg.isGroup;
    emit incomingMessage(json);
}

void WhatsAppDirect::sendReceipt(const BinaryNode &node) {
    const std::string id = node.attrOr("id");
    const std::string from = node.attrOr("from");
    if (id.empty() || from.empty()) return;

    BinaryNode receipt("receipt");
    receipt.setAttr("id", id);
    receipt.setAttr("to", from);
    const std::string participant = node.attrOr("participant");
    if (!participant.empty()) receipt.setAttr("participant", participant);
    sendNode(receipt);
}

Chat WhatsAppDirect::chatModelFor(const std::string &jid) const {
    Chat chat;
    chat.jid = QString::fromStdString(jid);
    chat.id = chat.jid;
    chat.isGroup = wa::isJidGroup(jid);
    for (size_t i = 0; i < m_history.chats.size(); ++i) {
        const wa::history::Chat &c = m_history.chats[i];
        if (c.jid != jid) continue;
        chat.name = QString::fromStdString(c.name);
        chat.unreadCount = int(c.unreadCount);
        chat.lastMessageTs = qint64(c.lastMessageTimestamp);
        const wa::waproto::WebMessageInfo *latest = 0;
        for (size_t j = 0; j < c.messages.size(); ++j)
            if (!latest || c.messages[j].messageTimestamp > latest->messageTimestamp) latest = &c.messages[j];
        if (latest) {
            chat.lastMessage = QString::fromStdString(latest->message.text());
            if (chat.lastMessage.isEmpty() && !latest->message.mediaType().empty())
                chat.lastMessage = QString::fromStdString("[" + latest->message.mediaType() + "]");
            if (qint64(latest->messageTimestamp) > chat.lastMessageTs) chat.lastMessageTs = qint64(latest->messageTimestamp);
        }
        break;
    }
    return chat;
}

Message WhatsAppDirect::messageModelFor(const wa::messaging::IncomingMessage &in) const {
    Message m;
    m.id = QString::fromStdString(in.id);
    m.chatJid = QString::fromStdString(in.chatJid);
    m.fromMe = in.fromMe;
    m.senderJid = QString::fromStdString(in.senderJid);
    m.senderName = QString::fromStdString(in.pushName);
    m.timestamp = qint64(in.timestamp);
    m.text = QString::fromStdString(in.text);
    m.mediaType = QString::fromStdString(in.message.mediaType());
    m.hasMedia = !m.mediaType.isEmpty();
    m.status = in.fromMe ? QStringLiteral("sent") : QStringLiteral("received");
    return m;
}

// ─── History sync ──────────────────────────────────────────────────────────

void WhatsAppDirect::downloadHistory(const wa::waproto::HistorySyncNotification &note) {
    if (!note.inlinePayload.empty()) {
        Bytes unpacked;
        wa::history::SyncData sync;
        std::string error;
        if (!wa::binary::inflateZlib(note.inlinePayload, unpacked) ||
            !wa::history::parse(unpacked, sync, error)) {
            emit streamError("history", "Cannot decode inline history sync");
            return;
        }
        applyHistorySync(sync, note.chunkOrder, note.progress);
        return;
    }
    const QString url =
        QString::fromStdString(wa::media::urlFromDirectPath(note.directPath));
    if (url.isEmpty() || note.mediaKey.size() != 32) {
        emit streamError("history", "History notification has no usable direct path or key");
        return;
    }
    const quint64 epoch = m_connectionEpoch;
    DLOG(this, QString("downloading history chunk %1 (%2%%)")
                   .arg(note.chunkOrder)
                   .arg(note.progress));
    if (epoch != m_connectionEpoch) return;

    QNetworkRequest req((QUrl(url)));
    req.setRawHeader("Origin", "https://web.whatsapp.net");
    QNetworkReply *reply = m_net->get(req);
    m_networkReplies.insert(reply);
    reply->setProperty("openknotHistoryKey", toQ(note.mediaKey));
    reply->setProperty("openknotHistoryChunk", QVariant(uint(note.chunkOrder)));
    reply->setProperty("openknotHistoryProgress", QVariant(uint(note.progress)));
    connect(reply, SIGNAL(finished()), this, SLOT(onHistoryDownloadFinished()));
}

void WhatsAppDirect::onHistoryDownloadFinished() {
    QNetworkReply *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || !m_networkReplies.remove(reply)) return;
    const quint64 epoch = m_connectionEpoch;
    const QByteArray data = reply->readAll();
    const Bytes key = toStd(reply->property("openknotHistoryKey").toByteArray());
    const uint chunk = reply->property("openknotHistoryChunk").toUInt();
    const uint progress = reply->property("openknotHistoryProgress").toUInt();
    const QString netError = reply->error() == QNetworkReply::NoError
                                 ? QString() : reply->errorString();
    reply->deleteLater();
    if (!netError.isEmpty()) {
        emit streamError("history", "History download failed: " + netError);
        return;
    }
    wa::history::SyncData sync;
    std::string error;
    if (!wa::history::decode(toStd(data), key, sync, error)) {
        emit streamError("history", "History decode failed: " + QString::fromStdString(error));
        return;
    }
    if (epoch == m_connectionEpoch) applyHistorySync(sync, chunk, progress);
}

// Cache is account-specific and deliberately separate from credentials. It is
// NOT encrypted. The checksum detects accidental damage, not malicious edits.
static const qint64 kMaxHistoryCacheBytes = 16 * 1024 * 1024;
static const QByteArray kHistoryCacheMagic("WA2HIST1", 8);

QString WhatsAppDirect::historyCachePath() const {
    if (m_identityPub.size() != 32) return QString();
    const QByteArray fingerprint = toQ(wa::crypto::sha256(toStd(m_identityPub))).toHex();
    return m_credsPath + ".history-" + QString::fromLatin1(fingerprint.left(24));
}

static bool readHistorySnapshot(const QString &path, const QByteArray &identity,
                                wa::history::SyncData &out) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() < 72 ||
        file.size() > kMaxHistoryCacheBytes) return false;
    const QByteArray data = file.readAll();
    if (data.size() != file.size() || data.left(8) != kHistoryCacheMagic ||
        data.mid(8, 32) != identity) return false;
    const QByteArray payload = data.mid(72);
    if (toQ(wa::crypto::sha256(toStd(payload))) != data.mid(40, 32)) return false;
    std::string error;
    return wa::history::parse(toStd(payload), out, error);
}

void WhatsAppDirect::restoreHistoryCache() {
    if (m_historyLoaded || !m_hasMe) return;
    m_historyLoaded = true;
    const quint64 epoch = m_connectionEpoch;
    const QString path = historyCachePath();
    if (path.isEmpty()) { m_historyCacheWritable = false; return; }
    const bool primaryExists = QFile::exists(path), backupExists = QFile::exists(path + ".bak");
    if (!primaryExists && !backupExists) return;
    wa::history::SyncData snapshot;
    bool readPrimary = primaryExists && readHistorySnapshot(path, m_identityPub, snapshot);
    if (!readPrimary && backupExists && readHistorySnapshot(path + ".bak", m_identityPub, snapshot)) {
        // Preserve both files for recovery instead of overwriting an invalid primary.
        m_historyCacheWritable = false;
        emit streamError("history cache", "Recovered backup; cache writes disabled to preserve files");
    } else if (!readPrimary) {
        m_historyCacheWritable = false;
        emit streamError("history cache", "Cannot read cache; files preserved and writes disabled");
        return;
    }
    if (epoch != m_connectionEpoch || !m_hasMe) return;
    m_restoringHistory = true;
    applyHistorySync(snapshot, snapshot.chunkOrder, snapshot.progress);
    m_restoringHistory = false;
    if (epoch == m_connectionEpoch)
        emit historyCacheRestored(int(m_history.chats.size()), int(m_history.messageCount()));
}

void WhatsAppDirect::scheduleHistorySave() {
    if (m_hasMe && m_historyLoaded && m_historyCacheWritable && !m_restoringHistory)
        m_historySaveTimer.start();
}

void WhatsAppDirect::saveHistoryCache() {
    m_historySaveTimer.stop();
    if (!m_hasMe || !m_historyLoaded || !m_historyCacheWritable) return;
    const QString path = historyCachePath();
    const QByteArray payload = toQ(wa::history::encodeSnapshot(m_history));
    if (path.isEmpty() || payload.size() > kMaxHistoryCacheBytes - 72 ||
        !QDir().mkpath(QFileInfo(path).absolutePath())) {
        emit streamError("history cache", "Cache is too large or directory is unavailable; history not saved");
        return;
    }
    const QByteArray data = kHistoryCacheMagic + m_identityPub + toQ(wa::crypto::sha256(toStd(payload))) + payload;
    const QString temp = path + ".tmp", backup = path + ".bak";
    QFile::remove(temp);
    QFile file(temp);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(data) != data.size() || !file.flush()) {
        file.close(); QFile::remove(temp);
        emit streamError("history cache", "Cannot write history cache"); return;
    }
    file.close();
    if (file.error() != QFile::NoError) {
        QFile::remove(temp); emit streamError("history cache", "Cannot close history cache"); return;
    }
    const bool hadOriginal = QFile::exists(path);
    if ((hadOriginal && QFile::exists(backup) && !QFile::remove(backup)) ||
        (hadOriginal && !QFile::rename(path, backup))) {
        QFile::remove(temp); emit streamError("history cache", "Cannot replace history cache"); return;
    }
    if (!QFile::rename(temp, path)) {
        if (hadOriginal) QFile::rename(backup, path);
        QFile::remove(temp); emit streamError("history cache", "Cannot install history cache"); return;
    }
    if (hadOriginal) QFile::remove(backup);
}

void WhatsAppDirect::cacheMessage(const wa::waproto::WebMessageInfo &message,
                                  const std::string &jid) {
    if (jid.empty() || message.key.id.empty()) return;
    const quint64 epoch = m_connectionEpoch;
    if (!m_historyLoaded && m_hasMe) restoreHistoryCache();
    if (epoch != m_connectionEpoch) return;
    wa::history::SyncData update;
    wa::history::Chat chat; chat.jid = jid; chat.lastMessageTimestamp = message.messageTimestamp;
    chat.messages.push_back(message); update.chats.push_back(chat);
    m_history.merge(update);
    scheduleHistorySave();
}

void WhatsAppDirect::applyHistorySync(const wa::history::SyncData &sync, uint chunk, uint progress) {
    const quint64 epoch = m_connectionEpoch;
    if (!m_historyLoaded && m_hasMe) restoreHistoryCache();
    if (epoch != m_connectionEpoch) return;
    // Deduplicate against previously merged history and within this chunk.
    // Include the chat in the key: message ids are not globally unique.
    QSet<QString> seen;
    for (size_t i = 0; i < m_history.chats.size(); ++i) {
        const wa::history::Chat &chat = m_history.chats[i];
        for (size_t j = 0; j < chat.messages.size(); ++j)
            seen.insert(QString::fromStdString(chat.jid) + QChar(0) + QString::fromStdString(chat.messages[j].key.id));
    }
    // Copy just this chunk, not the entire accumulated message history.
    const wa::history::SyncData incoming = sync;
    m_history.merge(incoming);
    if (!m_restoringHistory) scheduleHistorySave();
    std::vector<std::string> chatIds;
    for (size_t i = 0; i < m_history.chats.size(); ++i) chatIds.push_back(m_history.chats[i].jid);
    for (size_t i = 0; i < chatIds.size(); ++i) {
        emit chatUpdated(chatModelFor(chatIds[i]));
        if (epoch != m_connectionEpoch) return;
    }
    for (size_t i = 0; i < incoming.chats.size(); ++i) {
        const wa::history::Chat &chat = incoming.chats[i];
        for (size_t j = 0; j < chat.messages.size(); ++j) {
            const wa::waproto::WebMessageInfo &entry = chat.messages[j];
            if (!entry.hasMessage || entry.key.id.empty() || entry.message.hasProtocolMessage) continue;
            const QString key = QString::fromStdString(chat.jid) + QChar(0) + QString::fromStdString(entry.key.id);
            if (seen.contains(key)) continue;
            seen.insert(key);
            Message message;
            message.id = QString::fromStdString(entry.key.id);
            message.chatJid = QString::fromStdString(chat.jid);
            message.fromMe = entry.key.fromMe;
            message.senderJid = QString::fromStdString(entry.key.participant.empty() ?
                                (entry.participant.empty() ? chat.jid : entry.participant) : entry.key.participant);
            message.senderName = QString::fromStdString(entry.pushName);
            message.timestamp = qint64(entry.messageTimestamp);
            message.text = QString::fromStdString(entry.message.text());
            message.mediaType = QString::fromStdString(entry.message.mediaType());
            message.hasMedia = !message.mediaType.isEmpty();
            message.status = message.fromMe ? "historical" : "received";
            wa::media::Type mediaType = wa::media::MediaImage;
            wa::waproto::MediaInfo info;
            if (wa::media::mediaInfoOf(entry.message, mediaType, info)) {
                registerMedia(message.chatJid, message.id, mediaType, info);
                message.fileName = QString::fromStdString(info.fileName);
            }
            emit messageAdded(message);
            if (epoch != m_connectionEpoch) return;
        }
    }
    const int chats = int(m_history.chats.size());
    const int messages = int(m_history.messageCount());
    DLOG(this, QString("history chunk %1 applied: %2 chats, %3 messages")
                   .arg(chunk).arg(chats).arg(messages));
    if (epoch == m_connectionEpoch && !m_restoringHistory) emit historySyncReceived(int(progress), chats, messages);
}

void WhatsAppDirect::handleReceipt(const BinaryNode &node) {
    const QString chat = QString::fromStdString(node.attrOr("from"));
    const std::vector<const BinaryNode *> ids = node.childrenNamed("message");
    for (size_t i = 0; i < ids.size(); ++i) {
        const BinaryNode *m = ids[i];
        const QString msgId = QString::fromStdString(m->attrOr("id"));
        emit messageStatus(chat, msgId, QString::fromStdString(node.attrOr("type", "delivered")));
    }
    if (ids.empty()) {
        const QString msgId = QString::fromStdString(node.attrOr("id"));
        if (!msgId.isEmpty())
            emit messageStatus(chat, msgId, QString::fromStdString(node.attrOr("type", "delivered")));
    }
}

void WhatsAppDirect::handlePresence(const BinaryNode &node) {
    const QString jid = QString::fromStdString(node.attrOr("from"));
    QString presence = QString::fromStdString(node.attrOr("type"));
    if (presence.isEmpty()) {
        if (node.child("composing")) presence = "composing";
        else if (node.child("paused")) presence = "paused";
    }
    if (!jid.isEmpty() && !presence.isEmpty()) emit presenceUpdate(jid, presence);
}

// ─── Sending ───────────────────────────────────────────────────────────────

void WhatsAppDirect::sendText(const QString &jid, const QString &text) {
    if (!m_connected || !m_handshakeDone || m_meJid.isEmpty()) {
        emit sendResult(QString(), false, "not connected to WhatsApp");
        return;
    }
    if (jid.isEmpty()) {
        emit sendResult(QString(), false, "no chat selected");
        return;
    }
    PendingSend pending;
    pending.jid = jid;
    pending.text = text;
    pending.msgId = QString::fromStdString(wa::messaging::generateMessageId());
    enqueueSend(pending);
}

// Groups need metadata, 1:1 needs device bundles; both are cached, so this is
// where a send actually starts (text and media share it).
void WhatsAppDirect::enqueueSend(const PendingSend &incoming) {
    PendingSend pending = incoming;
    pending.isGroup = wa::isJidGroup(pending.jid.toStdString());

    if (pending.isGroup) {
        const QHash<QString, wa::messaging::GroupInfo>::const_iterator cached = m_groupCache.constFind(pending.jid);
        if (cached != m_groupCache.constEnd() && !cached->participants.empty()) {
            fetchGroupBundles(pending, *cached);
        } else {
            requestGroupMetadata(pending);
        }
        return;
    }

    // Device bundles are cached for a few minutes (Baileys' USER_DEVICES TTL).
    const QString userJid =
        QString::fromStdString(wa::jidNormalizedUser(pending.jid.toStdString()));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QHash<QString, CachedBundles>::const_iterator cached = m_bundleCache.constFind(userJid);
    if (cached != m_bundleCache.constEnd() && now - cached->fetchedAt < 5 * 60 * 1000 &&
        !cached->devices.empty()) {
        sendWithBundles(pending, cached->devices);
        return;
    }

    const QString iqId = QString::fromStdString(wa::messaging::generateMessageId());
    m_pendingSends.insert(iqId, pending);

    std::vector<std::string> request;
    request.push_back(pending.jid.toStdString());
    request.push_back(m_meJid.toStdString());
    DLOG(this, "fetching device bundles for " + pending.jid + "/" + m_meJid);
    if (!sendNode(wa::messaging::buildKeyRequest(iqId.toStdString(), request))) {
        if (m_pendingSends.remove(iqId))
            emit sendResult(pending.msgId, false, "could not request device bundles");
    }
}

// ─── Media (CDN upload/download) ───────────────────────────────────────────

void WhatsAppDirect::registerMedia(const QString &chatJid, const QString &msgId, wa::media::Type type,
                                   const wa::waproto::MediaInfo &info) {
    m_mediaIndex.insert(chatJid + QChar(0) + msgId, qMakePair(int(type), info));
}

void WhatsAppDirect::sendMedia(const QString &jid, const QString &filePath,
                               const QString &caption, bool voiceNote) {
    if (!m_connected || !m_handshakeDone || m_meJid.isEmpty()) {
        emit sendResult(QString(), false, "not connected to WhatsApp");
        return;
    }
    if (jid.isEmpty()) {
        emit sendResult(QString(), false, "no chat selected");
        return;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        emit sendResult(QString(), false, "cannot read " + filePath);
        return;
    }
    const QByteArray raw = file.readAll();
    file.close();
    if (raw.isEmpty()) {
        emit sendResult(QString(), false, "file is empty: " + filePath);
        return;
    }

    const QFileInfo info(filePath);
    const std::string fileName = info.fileName().toStdString();
    PendingUpload upload;
    upload.send.jid = jid;
    upload.send.msgId = QString::fromStdString(wa::messaging::generateMessageId());
    upload.meta.fileName = fileName;
    upload.meta.mimetype = wa::media::mimeForFileName(fileName);
    upload.meta.caption = caption.toStdString();
    upload.meta.title = fileName;
    upload.type = wa::media::typeForMime(upload.meta.mimetype, fileName);

    if (voiceNote) {
        if (upload.type != wa::media::MediaAudio) {
            emit sendResult(upload.send.msgId, false,
                            "voice notes must be audio (ogg/opus)");
            return;
        }
        upload.meta.ptt = true;
        int seconds = 0;
        if (wa::media::oggOpusDuration(wa::media::Bytes(raw.begin(), raw.end()), seconds))
            upload.meta.seconds = seconds;
        // WhatsApp tags voice notes as opus/ogg regardless of container.
        upload.meta.mimetype = "audio/ogg; codecs=opus";
    }

    // A fresh media key per file, exactly like Baileys' encryptedStream().
    const QByteArray mediaKey = randomBytes32();
    const wa::media::Bytes key(mediaKey.begin(), mediaKey.end());
    std::string error;
    if (!wa::media::prepareUpload(toStd(raw), upload.type, key,
                                  qt_now_secs(), upload.uploaded,
                                  error)) {
        emit sendResult(upload.send.msgId, false, QString::fromStdString(error));
        return;
    }

    const QString uploadId = upload.send.msgId;
    m_pendingUploads.insert(uploadId, upload);
    const quint64 epoch = m_connectionEpoch;
    emit mediaProgress(uploadId, "encrypted");
    if (epoch != m_connectionEpoch || !m_pendingUploads.contains(uploadId)) return;
    DLOG(this, QString("prepared %1 for upload (%2 bytes encrypted)")
                   .arg(QString::fromStdString(fileName))
                   .arg(int(upload.uploaded.blob.size())));
    if (epoch != m_connectionEpoch || !m_pendingUploads.contains(uploadId)) return;

    if (m_mediaConn.usable(qt_now_secs())) {
        PendingSend ready;
        ready.jid = jid;
        ready.msgId = uploadId;
        startMediaUpload(ready);
        return;
    }

    // Ask the server where to upload; the reply restarts the upload.
    const QString iqId = QString::fromStdString(wa::messaging::generateMessageId());
    PendingSend waiting;
    waiting.jid = jid;
    waiting.msgId = uploadId;
    waiting.isMedia = true;
    m_waitingForMediaConn.insert(iqId, waiting);
    DLOG(this, "requesting media connection");
    if (epoch != m_connectionEpoch || !m_pendingUploads.contains(uploadId)) return;
    if (!sendNode(wa::media::buildMediaConnRequest(iqId.toStdString()))) {
        if (m_waitingForMediaConn.remove(iqId)) {
            m_pendingUploads.remove(uploadId);
            emit sendResult(uploadId, false, "could not request media connection");
        }
    }
}

void WhatsAppDirect::startMediaUpload(const PendingSend &pending) {
    if (!m_pendingUploads.contains(pending.msgId)) return;
    const PendingUpload &upload = m_pendingUploads[pending.msgId];

    QNetworkRequest request(
        QUrl(QString::fromStdString(wa::media::uploadUrl(
            m_mediaConn, upload.type, upload.uploaded.fileEncSha256))));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/octet-stream");
    request.setRawHeader("Origin", kOrigin);

    const QString uploadId = pending.msgId;
    QNetworkReply *reply = m_net->post(
        request, QByteArray(reinterpret_cast<const char *>(wa::compat::dataOf(upload.uploaded.blob)),
                            int(upload.uploaded.blob.size())));
    const quint64 epoch = m_connectionEpoch;
    m_networkReplies.insert(reply);
    reply->setProperty("openknotUploadId", uploadId);
    connect(reply, SIGNAL(finished()), this, SLOT(onMediaUploadFinished()));
    DLOG(this, QString("uploading %1 (%2 encrypted bytes) to the CDN")
                   .arg(uploadId)
                   .arg(int(upload.uploaded.blob.size())));
    if (epoch == m_connectionEpoch && m_networkReplies.contains(reply))
        emit mediaProgress(uploadId, "uploading");
}

void WhatsAppDirect::onMediaUploadFinished() {
    QNetworkReply *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || !m_networkReplies.remove(reply)) return;
    const QString uploadId = reply->property("openknotUploadId").toString();
    const QByteArray body = reply->readAll();
    const QString errorText = reply->error() == QNetworkReply::NoError
                                  ? QString() : reply->errorString();
    reply->deleteLater();
    finishMediaUpload(uploadId, body, errorText);
}

void WhatsAppDirect::finishMediaUpload(const QString &uploadId, const QByteArray &body,
                                       const QString &errorText) {
    if (!m_pendingUploads.contains(uploadId)) return;

    if (!errorText.isEmpty()) {
        const PendingUpload failed = m_pendingUploads.take(uploadId);
        const QString reason = errorText + " " + QString::fromUtf8(body.left(200));
        m_mediaConn.fetchedAt = 0;   // force a fresh media_conn next time
        emit sendResult(failed.send.msgId, false, "upload failed: " + reason);
        DLOG(this, "media upload failed: " + reason);
        return;
    }

    const QJsonObject result = QJsonDocument::fromJson(body).object();
    const QString url = result.value("url").toString();
    const QString directPath = result.value("direct_path").toString();
    if (url.isEmpty() && directPath.isEmpty()) {
        const PendingUpload failed = m_pendingUploads.take(uploadId);
        emit sendResult(failed.send.msgId, false,
                        "upload response had no url: " + QString::fromUtf8(body.left(200)));
        DLOG(this, "media upload returned no url: " + QString::fromUtf8(body.left(200)));
        return;
    }

    PendingUpload upload = m_pendingUploads.take(uploadId);
    upload.uploaded.url = url.toStdString();
    upload.uploaded.directPath = directPath.toStdString();
    wa::media::fillMediaMessage(upload.type, upload.uploaded, upload.meta,
                                upload.send.payload);
    upload.send.isMedia = true;
    upload.send.text = QString::fromStdString(upload.send.payload.text());

    // Remember the CDN metadata so the sent bubble can be re-downloaded.
    wa::media::Type kind = upload.type;
    wa::waproto::MediaInfo mediaInfo;
    if (wa::media::mediaInfoOf(upload.send.payload, kind, mediaInfo))
        registerMedia(upload.send.jid, upload.send.msgId, kind, mediaInfo);

    const quint64 epoch = m_connectionEpoch;
    emit mediaProgress(upload.send.msgId, "uploaded");
    if (epoch != m_connectionEpoch || !m_connected || !m_handshakeDone || m_meJid.isEmpty()) {
        emit sendResult(upload.send.msgId, false, "connection lost after media upload");
        return;
    }
    DLOG(this, "media uploaded to " + (url.isEmpty() ? QString() : url));
    if (epoch != m_connectionEpoch || !m_connected || !m_handshakeDone || m_meJid.isEmpty()) {
        emit sendResult(upload.send.msgId, false, "connection lost after media upload");
        return;
    }
    enqueueSend(upload.send);
}

bool WhatsAppDirect::downloadMedia(const QString &chatJid, const QString &msgId,
                                   const QString &savePath) {
    const QString mediaIndexKey = chatJid + QChar(0) + msgId;
    if (!m_mediaIndex.contains(mediaIndexKey)) {
        emit mediaFailed(chatJid, msgId, "no media recorded for this message");
        return false;
    }
    const QPair<int, wa::waproto::MediaInfo> entry = m_mediaIndex.value(mediaIndexKey);
    const wa::media::Bytes mediaKey = entry.second.mediaKey;
    const std::string url =
        wa::media::downloadUrl(entry.second.url, entry.second.directPath);
    if (url.empty()) {
        emit mediaFailed(chatJid, msgId, "message has no CDN url or directPath");
        return false;
    }

    QNetworkRequest request(QUrl(QString::fromStdString(url)));
    request.setRawHeader("Origin", kOrigin);
    QNetworkReply *reply = m_net->get(request);
    m_networkReplies.insert(reply);
    reply->setProperty("openknotRequestKind", "download");
    reply->setProperty("openknotChatJid", chatJid);
    reply->setProperty("openknotMessageId", msgId);
    reply->setProperty("openknotSavePath", savePath);
    reply->setProperty("openknotMediaKey", toQ(mediaKey));
    reply->setProperty("openknotMediaKind", entry.first);
    connect(reply, SIGNAL(finished()), this, SLOT(onMediaDownloadFinished()));
    emit mediaProgress(msgId, "downloading");
    return m_networkReplies.contains(reply);
}

void WhatsAppDirect::onMediaDownloadFinished() {
    QNetworkReply *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || !m_networkReplies.remove(reply)) return;
    const QString chatJid = reply->property("openknotChatJid").toString();
    const QString msgId = reply->property("openknotMessageId").toString();
    const QString savePath = reply->property("openknotSavePath").toString();
    const Bytes mediaKey = toStd(reply->property("openknotMediaKey").toByteArray());
    const int kind = reply->property("openknotMediaKind").toInt();
    const QByteArray body = reply->readAll();
    const QString errorText = reply->error() == QNetworkReply::NoError
                                  ? QString() : reply->errorString();
    reply->deleteLater();
    if (!errorText.isEmpty()) {
        emit mediaFailed(chatJid, msgId, errorText);
        return;
    }
    wa::media::Bytes plaintext;
    std::string error;
    if (!wa::media::decryptDownload(toStd(body), mediaKey, wa::media::Type(kind),
                                    plaintext, error)) {
        emit mediaFailed(chatJid, msgId, QString::fromStdString(error));
        return;
    }
    QFile out(savePath);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit mediaFailed(chatJid, msgId, "cannot write " + savePath);
        return;
    }
    const QByteArray output = toQ(plaintext);
    if (out.write(output) != output.size()) {
        out.close();
        emit mediaFailed(chatJid, msgId, "cannot write " + savePath);
        return;
    }
    out.close();
    emit mediaSaved(chatJid, msgId, savePath);
}

// Server-side group change: <notification type="w:gp2" from=groupJid
// participant=…><subject subject="New"/></notification>. Keeps the chat list
// and the cached metadata in step with what other members do.
void WhatsAppDirect::handleGroupNotification(const wa::BinaryNode &node) {
    const std::string groupJid = node.attrOr("from");
    if (groupJid.empty() || !wa::isJidGroup(groupJid) || node.children.empty()) return;
    const wa::BinaryNode &child = node.children.front();
    const QString jid = QString::fromStdString(groupJid);
    const QString kind = QString::fromStdString(child.tag);
    QString detail;


    if (child.tag == "subject" || child.tag == "create") {
        detail = QString::fromStdString(child.attrOr("subject"));
        if (m_groupCache.contains(jid)) {
            wa::messaging::GroupInfo info = m_groupCache.value(jid);
            if (!detail.isEmpty()) info.subject = detail.toStdString();
            m_groupCache.insert(jid, info);
        }
        if (!detail.isEmpty()) {
            Chat chat = chatModelFor(groupJid);
            chat.name = detail;
            chat.isGroup = true;
            emit chatUpdated(chat);
        }
    } else if (child.tag == "description") {
        if (const wa::BinaryNode *body = child.child("body")) detail = QString::fromStdString(body->text);
        if (m_groupCache.contains(jid)) {
            wa::messaging::GroupInfo info = m_groupCache.value(jid);
            info.descId = child.attrOr("id");
            info.description = detail.toStdString();
            m_groupCache.insert(jid, info);
        }
    } else if (child.tag == "add" || child.tag == "remove" || child.tag == "promote" ||
               child.tag == "demote" || child.tag == "modify" || child.tag == "leave") {
        // Membership changed: the cached participant list is stale.
        m_groupCache.remove(jid);
        QStringList who;
        const std::vector<const wa::BinaryNode *> participants = child.childrenNamed("participant");
        for (size_t i = 0; i < participants.size(); ++i)
            who << QString::fromStdString(participants[i]->attrOr("jid"));
        detail = who.join(", ");
        if (child.tag == "remove" && who.size() == 1 &&
            wa::areJidsSameUser(who.first().toStdString(),
                                QString::fromStdString(node.attrOr("participant")).toStdString())) {
            detail += " (left)";
        }
    }
    if (detail.isEmpty()) detail = QString::fromStdString(child.tag);
    DLOG(this, "group " + jid + " " + kind + ": " + detail);
    emit groupNotification(jid, kind, detail);
}

// ─── Group administration ──────────────────────────────────────────────────
//
// Every call sends one <iq xmlns=w:g2> stanza and parks a PendingGroupOp under
// its id; handleGroupOpResult() turns the reply into the group* signals. The
// node shapes come from wa_message.h (Baileys groups.js).

void WhatsAppDirect::sendGroupOp(const PendingGroupOp &op, const wa::BinaryNode &node) {
    if (!m_connected) {
        emit groupActionResult(op.kind, op.jid, false, "not connected");
        return;
    }
    const QString id = QString::fromStdString(node.attrOr("id"));
    m_pendingGroupOps.insert(id, op);
    if (!sendNode(node)) {
        if (m_pendingGroupOps.remove(id))
            emit groupActionResult(op.kind, op.jid, false, "could not send group request");
    }
}

void WhatsAppDirect::createGroup(const QString &subject, const QStringList &participants) {
    std::vector<std::string> jids;
    for (int i = 0; i < participants.size(); ++i) {
        const QString &jid = participants.at(i);
        if (jid.trimmed().isEmpty()) continue;
        jids.push_back(jid.trimmed().toStdString());
    }
    if (subject.trimmed().isEmpty() || jids.empty()) {
        emit groupActionResult("create", QString(), false,
                               "a group needs a subject and at least one participant");
        return;
    }
    // Baileys sends a fresh key with <create>; it only has to be unique.
    const std::string id = wa::messaging::generateMessageId();
    PendingGroupOp op;
    op.kind = "create";
    op.detail = subject;
    sendGroupOp(op, wa::messaging::buildGroupCreateRequest(
                        id, subject.trimmed().toStdString(), jids, id));
    DLOG(this, QString("creating group \"%1\" with %2 participants")
                   .arg(subject.trimmed())
                   .arg(jids.size()));
}

void WhatsAppDirect::joinGroup(const QString &inviteCode) {
    QString code = inviteCode.trimmed();
    // Accept either a bare code or a https://chat.whatsapp.com/<code> link.
    const int slash = code.lastIndexOf('/');
    if (slash >= 0 && code.contains("chat.whatsapp.com")) code = code.mid(slash + 1);
    if (code.isEmpty()) {
        emit groupActionResult("join", QString(), false, "no invite code given");
        return;
    }
    PendingGroupOp op;
    op.kind = "join";
    op.detail = code;
    sendGroupOp(op, wa::messaging::buildGroupAcceptInviteRequest(
                        wa::messaging::generateMessageId(), code.toStdString()));
    DLOG(this, "joining group with invite code " + code);
}

void WhatsAppDirect::leaveGroup(const QString &groupJid) {
    if (groupJid.isEmpty()) return;
    PendingGroupOp op;
    op.kind = "leave";
    op.jid = groupJid;
    sendGroupOp(op, wa::messaging::buildGroupLeaveRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString()));
    DLOG(this, "leaving group " + groupJid);
}

void WhatsAppDirect::setGroupSubject(const QString &groupJid, const QString &subject) {
    if (groupJid.isEmpty() || subject.trimmed().isEmpty()) return;
    PendingGroupOp op;
    op.kind = "subject";
    op.jid = groupJid;
    op.detail = subject.trimmed();
    sendGroupOp(op, wa::messaging::buildGroupSubjectRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString(),
                        subject.trimmed().toStdString()));
    DLOG(this, "renaming group " + groupJid + " to " + subject.trimmed());
}

void WhatsAppDirect::setGroupDescription(const QString &groupJid, const QString &description) {
    if (groupJid.isEmpty()) return;
    // The server wants the *previous* description id to avoid clobbering a
    // concurrent edit; fetch metadata first when we have no cached copy.
    const QString iqId = QString::fromStdString(wa::messaging::generateMessageId());
    PendingGroupOp op;
    op.kind = "description";
    op.jid = groupJid;
    op.detail = description;
    if (!m_groupCache.contains(groupJid)) {
        // The server wants the previous description id, so fetch metadata first;
        // the reply ("description-meta") restarts this edit.
        PendingGroupOp meta;
        meta.kind = "description-meta";
        meta.jid = groupJid;
        meta.detail = description;
        sendGroupOp(meta, wa::messaging::buildGroupMetadataRequest(
                               iqId.toStdString(), groupJid.toStdString()));
        DLOG(this, "fetching group metadata before editing the description");
        return;
    }
    const wa::messaging::GroupInfo info = m_groupCache.value(groupJid);
    sendGroupOp(op, wa::messaging::buildGroupDescriptionRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString(),
                        description.toStdString(), info.descId,
                        description.isEmpty() ? std::string()
                                              : wa::messaging::generateMessageId()));
    DLOG(this, "updating the group description of " + groupJid);
}

void WhatsAppDirect::updateGroupParticipants(const QString &groupJid,
                                             const QStringList &participants,
                                             const QString &action) {
    wa::messaging::GroupAction parsed;
    if (!wa::messaging::parseGroupAction(action.toStdString(), parsed)) {
        emit groupActionResult(action, groupJid, false,
                               "unknown action (add/remove/promote/demote)");
        return;
    }
    std::vector<std::string> jids;
    for (int i = 0; i < participants.size(); ++i) {
        const QString &jid = participants.at(i);
        if (jid.trimmed().isEmpty()) continue;
        jids.push_back(jid.trimmed().toStdString());
    }
    if (jids.empty()) {
        emit groupActionResult(action, groupJid, false, "no participants given");
        return;
    }
    PendingGroupOp op;
    op.kind = action;
    op.jid = groupJid;
    op.detail = QString::number(jids.size());
    sendGroupOp(op, wa::messaging::buildGroupParticipantsRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString(),
                        parsed, jids));
    DLOG(this, QString("group %1: %2 %3 participant(s)")
                   .arg(groupJid)
                   .arg(action)
                   .arg(jids.size()));
}

void WhatsAppDirect::requestGroupInfo(const QString &groupJid) {
    if (groupJid.isEmpty()) return;
    PendingGroupOp op;
    op.kind = "info";
    op.jid = groupJid;
    sendGroupOp(op, wa::messaging::buildGroupMetadataRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString()));
}

void WhatsAppDirect::requestGroupInvite(const QString &groupJid) {
    PendingGroupOp op;
    op.kind = "invite";
    op.jid = groupJid;
    sendGroupOp(op, wa::messaging::buildGroupInviteRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString(), false));
}

void WhatsAppDirect::revokeGroupInvite(const QString &groupJid) {
    PendingGroupOp op;
    op.kind = "revoke";
    op.jid = groupJid;
    sendGroupOp(op, wa::messaging::buildGroupInviteRequest(
                        wa::messaging::generateMessageId(), groupJid.toStdString(), true));
}

// Turns a group IQ reply into signals. Errors are reported per operation, and
// cached metadata is dropped when the reply makes it stale.
void WhatsAppDirect::handleGroupOpResult(const QString &iqId, const wa::BinaryNode &node) {
    const PendingGroupOp op = m_pendingGroupOps.take(iqId);
    const bool isError = node.attrOr("type") == "error";
    const std::string kind = op.kind.toStdString();
    std::string error;

    if (op.kind == "create") {
        wa::messaging::GroupInfo info;
        if (isError || !wa::messaging::parseGroupCreated(node, info, error)) {
            if (error.empty()) error = "group create failed";
            DLOG(this, "group create failed: " + QString::fromStdString(error));
            emit groupActionResult(op.kind, QString(), false,
                                   QString::fromStdString(error));
            return;
        }
        const QString jid = QString::fromStdString(info.jid);
        if (info.subject.empty()) info.subject = op.detail.toStdString();
        m_groupCache.insert(jid, info);
        Chat chat = chatModelFor(info.jid);
        chat.name = QString::fromStdString(info.subject);
        chat.isGroup = true;
        emit chatUpdated(chat);
        emit groupCreated(jid, chat.name);
        emit groupActionResult(op.kind, jid, true, QString());
        DLOG(this, "group created: " + jid + " (" + chat.name + ")");
        return;
    }

    if (op.kind == "join") {
        std::string joined;
        if (isError || !wa::messaging::parseGroupAcceptInvite(node, joined, error)) {
            if (error.empty()) error = "join failed";
            emit groupActionResult(op.kind, QString(), false,
                                   QString::fromStdString(error));
            return;
        }
        const QString jid = QString::fromStdString(joined);
        // New member: fetch the metadata so the chat list shows the subject.
        m_groupCache.remove(jid);
        Chat chat = chatModelFor(joined);
        chat.isGroup = true;
        emit groupCreated(jid, chat.name);
        emit groupActionResult(op.kind, jid, true, QString());
        PendingGroupOp refresh;
        refresh.kind = "metadata";
        refresh.jid = jid;
        sendGroupOp(refresh, wa::messaging::buildGroupMetadataRequest(
                                 wa::messaging::generateMessageId(), joined));
        DLOG(this, "joined group " + jid);
        return;
    }

    if (op.kind == "info") {
        wa::messaging::GroupInfo meta;
        if (isError || !wa::messaging::parseGroupMetadata(node, meta, error)) {
            if (error.empty()) error = "group metadata failed";
            emit groupActionResult("info", op.jid, false,
                                   QString::fromStdString(error));
            return;
        }
        m_groupCache.insert(op.jid, meta);
        GroupInfo group;
        group.jid = QString::fromStdString(meta.jid);
        group.subject = QString::fromStdString(meta.subject);
        group.description = QString::fromStdString(meta.description);
        group.owner = QString::fromStdString(meta.owner);
        const std::string me = m_meJid.toStdString();
        for (size_t i = 0; i < meta.members.size(); ++i) {
            const wa::messaging::GroupMember &member = meta.members[i];
            GroupParticipant participant;
            participant.jid = QString::fromStdString(member.jid);
            const std::string user =
                wa::jidDecode(member.jid).user;
            participant.phoneNumber = QString::fromStdString(user);
            if (member.superAdmin) participant.admin = "superadmin";
            else if (member.admin) participant.admin = "admin";
            participant.isAdmin = member.admin;
            participant.isSuperAdmin = member.superAdmin;
            if (wa::areJidsSameUser(member.jid, me)) participant.name = "you";
            group.participants.append(participant);
        }
        group.size = int(meta.members.size());
        emit groupReady(group);
        emit groupActionResult("info", op.jid, true, QString());
        return;
    }

    if (op.kind == "metadata") {
        wa::messaging::GroupInfo info;
        if (isError || !wa::messaging::parseGroupMetadata(node, info, error)) {
            DLOG(this, "group metadata refresh failed for " + op.jid +
                           ": " + QString::fromStdString(error));
            return;
        }
        if (info.subject.empty()) info.subject = op.jid.toStdString();
        m_groupCache.insert(op.jid, info);
        Chat chat = chatModelFor(info.jid);
        chat.name = QString::fromStdString(info.subject);
        chat.isGroup = true;
        emit chatUpdated(chat);
        return;
    }

    if (op.kind == "description-meta") {
        wa::messaging::GroupInfo info;
        if (isError || !wa::messaging::parseGroupMetadata(node, info, error)) {
            if (error.empty()) error = "group metadata failed";
            emit groupActionResult("description", op.jid, false,
                                   QString::fromStdString(error));
            return;
        }
        m_groupCache.insert(op.jid, info);
        PendingGroupOp edit;
        edit.kind = "description";
        edit.jid = op.jid;
        edit.detail = op.detail;
        sendGroupOp(edit,
                    wa::messaging::buildGroupDescriptionRequest(
                        wa::messaging::generateMessageId(), op.jid.toStdString(),
                        op.detail.toStdString(), info.descId,
                        op.detail.isEmpty() ? std::string()
                                            : wa::messaging::generateMessageId()));
        return;
    }

    if (op.kind == "invite" || op.kind == "revoke") {
        std::string code;
        if (isError || !wa::messaging::parseGroupInviteCode(node, code, error)) {
            if (error.empty()) error = "invite failed";
            emit groupActionResult(op.kind, op.jid, false,
                                   QString::fromStdString(error));
            return;
        }
        emit groupInviteCode(op.jid, QString::fromStdString(code));
        emit groupActionResult(op.kind, op.jid, true, QString());
        DLOG(this, "group invite code for " + op.jid + ": " +
                       QString::fromStdString(code));
        return;
    }

    const bool isParticipants = op.kind == "add" || op.kind == "remove" ||
                                op.kind == "promote" || op.kind == "demote";
    if (isParticipants) {
        wa::messaging::GroupAction action = wa::messaging::GroupAdd;
        wa::messaging::parseGroupAction(kind, action);
        std::vector<wa::messaging::ParticipantChange> changes;
        if (isError ||
            !wa::messaging::parseGroupParticipantsResult(node, action, changes, error)) {
            if (error.empty()) error = "participant update failed";
            emit groupActionResult(op.kind, op.jid, false,
                                   QString::fromStdString(error));
            return;
        }
        QStringList failed;
        for (size_t i = 0; i < changes.size(); ++i) {
            const wa::messaging::ParticipantChange &change = changes[i];
            if (change.ok()) continue;
            failed << QString::fromStdString(change.jid + " (" + change.status + ")");
        }
        m_groupCache.remove(op.jid);   // membership changed
        if (failed.isEmpty()) {
            emit groupActionResult(op.kind, op.jid, true, QString());
            DLOG(this, QString("group %1: %2 ok for %3 participant(s)")
                           .arg(op.jid)
                           .arg(op.kind)
                           .arg(changes.size()));
        } else {
            const QString reason = "failed for " + failed.join(", ");
            emit groupActionResult(op.kind, op.jid, false, reason);
            DLOG(this, "group " + op.jid + ": " + op.kind + " " + reason);
        }
        return;
    }

    // leave / subject / description: an iq result is all the server sends.
    if (isError) {
        const wa::BinaryNode *err = node.child("error");
        std::string text = err ? err->attrOr("text", err->attrOr("code", "?")) : "?";
        emit groupActionResult(op.kind, op.jid, false, QString::fromStdString(text));
        DLOG(this, "group " + op.kind + " failed: " + QString::fromStdString(text));
        return;
    }
    if (op.kind == "leave") m_groupCache.remove(op.jid);
    if (op.kind == "subject" || op.kind == "description") {
        if (m_groupCache.contains(op.jid)) {
            wa::messaging::GroupInfo info = m_groupCache.value(op.jid);
            if (op.kind == "subject") info.subject = op.detail.toStdString();
            else if (!op.detail.isEmpty())
                info.descId = op.detail.toStdString();
            m_groupCache.insert(op.jid, info);
            Chat chat = chatModelFor(info.jid);
            chat.name = QString::fromStdString(info.subject);
            chat.isGroup = true;
            emit chatUpdated(chat);
        } else {
            m_groupCache.remove(op.jid);
        }
    }
    emit groupActionResult(op.kind, op.jid, true, QString());
    DLOG(this, "group " + op.kind + " done for " + op.jid);
}

// ─── Key bundles, pre-key upload ───────────────────────────────────────────

void WhatsAppDirect::ensurePreKeys(int count) {
    while (m_preKeys.size() < count) {
        if (m_nextPreKeyId == 0 || m_nextPreKeyId > 0xffffffu)
            throw std::runtime_error("one-time pre-key id space exhausted");
        const wa::signal::KeyPair kp = wa::signal::generateKeyPair();
        QJsonObject o;
        o["id"] = int(m_nextPreKeyId++);
        // Store the raw 32-byte halves; the Signal layer adds the 0x05 prefix.
        o["priv"] = b64(toQ(kp.priv));
        o["pub"] = b64(QByteArray(reinterpret_cast<const char *>(wa::compat::dataOf(kp.pub)) + 1, 32));
        m_preKeys.append(o);
    }
}

void WhatsAppDirect::uploadPreKeys() {
    if (m_meJid.isEmpty() || !m_connected || !m_handshakeDone || !m_pendingPreKeyUploadId.isEmpty()) return;
    const QJsonArray oldPreKeys = m_preKeys;
    const quint32 oldNext = m_nextPreKeyId;
    QString requestId;
    try {
        ensurePreKeys(30);
        requestId = QString::fromStdString(wa::messaging::generateMessageId());
    } catch (const std::exception &e) {
        m_preKeys = oldPreKeys; m_nextPreKeyId = oldNext;
        m_manualDisconnect = true;
        emit streamError("prekeys", QString::fromUtf8(e.what()));
        m_socket.abort();
        return;
    }
    if (m_preKeys.isEmpty()) return;
    // Persist newly generated private keys before ever uploading public keys.
    if (!saveCredentials()) {
        m_preKeys = oldPreKeys; m_nextPreKeyId = oldNext;
        m_manualDisconnect = true;
        emit streamError("prekeys", "cannot save generated pre-keys");
        m_socket.abort();
        return;
    }

    BinaryNode iq("iq");
    iq.setAttr("id", requestId.toStdString());
    iq.setAttr("type", "set");
    iq.setAttr("xmlns", "encrypt");
    iq.setAttr("to", "s.whatsapp.net");

    // <registration> is big-endian uint32, <type> is the 0x05 key bundle type.
    Bytes reg(4);
    reg[0] = uint8_t(m_registrationId >> 24);
    reg[1] = uint8_t(m_registrationId >> 16);
    reg[2] = uint8_t(m_registrationId >> 8);
    reg[3] = uint8_t(m_registrationId);
    iq.addChild(BinaryNode("registration").setBytes(reg));
    iq.addChild(BinaryNode("type").setBytes(wa::compat::bytes(0x05)));
    iq.addChild(BinaryNode("identity").setBytes(toStd(m_identityPub)));

    BinaryNode list("list");
    quint32 uploaded = m_lastUploadedPreKeyId;
    for (int i = 0; i < m_preKeys.size(); ++i) {
        const QJsonValue v = m_preKeys.at(i);
        const QJsonObject o = v.toObject();
        const quint32 id = quint32(o.value("id").toInt());
        if (id <= m_lastUploadedPreKeyId) continue;   // already on the server
        BinaryNode key("key");
        key.addChild(BinaryNode("id").setBytes(wa::compat::bytes(uint8_t(id >> 16), uint8_t(id >> 8), uint8_t(id))));
        key.addChild(BinaryNode("value").setBytes(toStd(fromB64(o.value("pub").toString()))));
        list.addChild(key);
        uploaded = qMax(uploaded, id);
    }
    if (!list.hasContent()) return;   // nothing new to publish
    iq.addChild(list);

    quint32 skId = m_signedPreKeyId;
    BinaryNode skey("skey");
    skey.addChild(BinaryNode("id").setBytes(wa::compat::bytes(uint8_t(skId >> 16), uint8_t(skId >> 8), uint8_t(skId))));
    skey.addChild(BinaryNode("value").setBytes(toStd(m_signedPreKeyPub)));
    skey.addChild(BinaryNode("signature").setBytes(toStd(m_signedPreKeySig)));
    iq.addChild(skey);

    m_pendingPreKeyUploadId = requestId;
    m_pendingPreKeyUploadLast = uploaded;
    if (!sendNode(iq)) {
        m_pendingPreKeyUploadId.clear(); m_pendingPreKeyUploadLast = 0;
        m_preKeyUploadTimer.stop();
        emit streamError("prekeys", "could not send pre-key upload");
        return;
    }
    // A synchronous socket error may have disconnected during the write.
    if (m_pendingPreKeyUploadId != requestId || !m_connected) return;
    m_preKeyUploadTimer.start();
    DLOG(this, QString("sent one-time pre-keys up to id %1 (%2 held); awaiting acknowledgement")
                   .arg(uploaded)
                   .arg(m_preKeys.size()));
}

void WhatsAppDirect::onPreKeyUploadTimeout() {
    if (m_pendingPreKeyUploadId.isEmpty()) return;
    m_preKeyUploadTimer.stop();
    m_pendingPreKeyUploadId.clear();
    m_pendingPreKeyUploadLast = 0;
    emit streamError("prekeys", "pre-key upload acknowledgement timed out");
    // Reconnect with the same persisted keys; do not advance upload progress
    // or assume the server accepted the request.
    m_socket.abort();
    if (m_connected) onDisconnected();
}

void WhatsAppDirect::requestGroupMetadata(const PendingSend &pending) {
    const QString iqId = QString::fromStdString(wa::messaging::generateMessageId());
    m_pendingGroupMeta.insert(iqId, pending);
    DLOG(this, "fetching group metadata for " + pending.jid);
    if (!sendNode(wa::messaging::buildGroupMetadataRequest(iqId.toStdString(),
                                                           pending.jid.toStdString()))) {
        if (m_pendingGroupMeta.remove(iqId))
            emit sendResult(pending.msgId, false, "could not request group metadata");
    }
}

void WhatsAppDirect::fetchGroupBundles(const PendingSend &pending,
                                       const wa::messaging::GroupInfo &info) {
    // One <iq xmlns=encrypt> for every participant plus ourselves (our other
    // devices need the distribution message too, and our own session must be
    // ready for the echo of our own group message).
    std::vector<std::string> users;
    users.push_back(m_meJid.toStdString());
    for (size_t i = 0; i < info.participants.size(); ++i) {
        const std::string &p = info.participants[i];
        if (wa::messaging::sameUser(p, m_meJid.toStdString())) continue;
        users.push_back(p);
    }

    const QString iqId = QString::fromStdString(wa::messaging::generateMessageId());
    m_pendingSends.insert(iqId, pending);
    DLOG(this, QString("fetching device bundles for %1 participant(s) of %2")
                   .arg(int(users.size()))
                   .arg(pending.jid));
    if (!sendNode(wa::messaging::buildKeyRequest(iqId.toStdString(), users))) {
        if (m_pendingSends.remove(iqId))
            emit sendResult(pending.msgId, false, "could not request group device bundles");
    }
}

void WhatsAppDirect::sendGroupWithBundles(const PendingSend &pending,
                                          const wa::messaging::GroupInfo &info,
                                          std::vector<wa::messaging::DeviceBundle> devices) {
    Q_UNUSED(info)
    // Drop this very device; the server echoes our own message back.
    std::vector<wa::messaging::DeviceBundle> filtered;
    for (size_t i = 0; i < devices.size(); ++i) {
        const wa::messaging::DeviceBundle &d = devices[i];
        if (QString::fromStdString(d.jid) == m_meJid) continue;
        filtered.push_back(d);
    }
    if (filtered.empty()) {
        emit sendResult(pending.msgId, false,
                        "no reachable devices in " + pending.jid);
        return;
    }

    // A locally queued stanza is not proof the server delivered a sender-key
    // distribution. Until message acknowledgements are tracked, distribute on
    // every group send rather than suppressing a potentially lost key.
    const std::set<std::string> already;

    wa::messaging::GroupSendPlan plan;
    std::string error;
    const bool built =
        pending.isMedia
            ? wa::messaging::buildGroupMessageStanza(*m_store, *m_senderKeys,
                                                    m_meJid.toStdString(),
                                                    pending.jid.toStdString(),
                                                    pending.payload,
                                                    pending.msgId.toStdString(), filtered,
                                                    already, plan, error)
            : wa::messaging::buildGroupTextStanza(*m_store, *m_senderKeys,
                                                 m_meJid.toStdString(),
                                                 pending.jid.toStdString(),
                                                 pending.text.toStdString(),
                                                 pending.msgId.toStdString(), filtered,
                                                 already, plan, error);
    if (!built) {
        emit sendResult(pending.msgId, false, QString::fromStdString(error));
        DLOG(this, "group encrypt failed for " + pending.jid + ": " +
                       QString::fromStdString(error));
        return;
    }

    if (plan.usedPreKey) {
        if (m_accountIdentity.isEmpty()) {
            emit sendResult(pending.msgId, false, "missing paired device identity");
            return;
        }
        plan.stanza.addChild(BinaryNode("device-identity").setBytes(toStd(m_accountIdentity)));
    }
    if (!sendNode(plan.stanza)) {
        emit sendResult(pending.msgId, false, "could not queue group message");
        return;
    }

    DLOG(this, QString("sent group %1 to %2 (%3 device bundle(s), %4 distribution message(s))")
                   .arg(pending.msgId)
                   .arg(pending.jid)
                   .arg(int(filtered.size()))
                   .arg(int(plan.distributedTo.size())));
    const quint64 epoch = m_connectionEpoch;
    emit sendResult(pending.msgId, true, QString());
    if (epoch == m_connectionEpoch) showQueuedMessage(pending);
}

void WhatsAppDirect::showQueuedMessage(const PendingSend &pending) {
    wa::waproto::WebMessageInfo entry;
    entry.hasMessage = true;
    entry.key.remoteJid = pending.jid.toStdString();
    entry.key.id = pending.msgId.toStdString();
    entry.key.fromMe = true;
    entry.messageTimestamp = uint64_t(qt_now_secs());
    if (pending.isMedia) entry.message = pending.payload;
    else entry.message.conversation = pending.text.toStdString();
    const quint64 epoch = m_connectionEpoch;
    cacheMessage(entry, entry.key.remoteJid);
    if (epoch != m_connectionEpoch) return;
    Message echo;
    echo.id = pending.msgId; echo.chatJid = pending.jid; echo.fromMe = true;
    echo.senderJid = m_meJid; echo.text = pending.text;
    echo.timestamp = qint64(entry.messageTimestamp); echo.status = "queued";
    echo.mediaType = QString::fromStdString(entry.message.mediaType());
    echo.hasMedia = !echo.mediaType.isEmpty();
    wa::media::Type type = wa::media::MediaImage;
    wa::waproto::MediaInfo info;
    if (wa::media::mediaInfoOf(entry.message, type, info))
        echo.fileName = QString::fromStdString(info.fileName);
    emit messageAdded(echo);
}

void WhatsAppDirect::finishSend(const QString &iqId, const wa::BinaryNode &iqNode) {
    if (!m_pendingSends.contains(iqId)) return;
    const PendingSend pending = m_pendingSends.take(iqId);

    std::vector<wa::messaging::DeviceBundle> devices;
    std::string error;
    const QString userJid =
        QString::fromStdString(wa::jidNormalizedUser(pending.jid.toStdString()));

    if (!wa::messaging::parseKeyResponse(iqNode, devices, error)) {
        emit sendResult(pending.msgId, false, QString("key response contained no real devices: ") +
                                              QString::fromStdString(error));
        DLOG(this, "key fetch failed for " + pending.jid + ": " +
                       QString::fromStdString(error));
        return;
    } else if (pending.isGroup) {
        // Group bundles are cached per participant jid; the message is
        // encrypted once, so the participant list (not the cache) drives it.
        wa::messaging::GroupInfo info = m_groupCache.value(pending.jid);
        sendGroupWithBundles(pending, info, devices);
        return;
    } else {
        // Never encrypt to this very device; the server echoes to others.
        std::vector<wa::messaging::DeviceBundle> filtered;
        for (size_t i = 0; i < devices.size(); ++i) {
            const wa::messaging::DeviceBundle &d = devices[i];
            if (QString::fromStdString(d.jid) == m_meJid) continue;
            filtered.push_back(d);
        }
        devices.swap(filtered);
        CachedBundles cached;
        cached.fetchedAt = QDateTime::currentMSecsSinceEpoch();
        cached.devices = devices;
        m_bundleCache.insert(userJid, cached);
    }

    sendWithBundles(pending, devices);
}

void WhatsAppDirect::sendWithBundles(const PendingSend &pending,
                                     std::vector<wa::messaging::DeviceBundle> devices) {
    std::string error;
    if (devices.empty()) {
        emit sendResult(pending.msgId, false, "no reachable devices for " + pending.jid);
        return;
    }

    wa::messaging::SendPlan plan;
    const bool built =
        pending.isMedia
            ? wa::messaging::buildMessageStanza(*m_store, m_meJid.toStdString(),
                                                pending.jid.toStdString(), pending.payload,
                                                pending.msgId.toStdString(), devices, plan,
                                                error)
            : wa::messaging::buildTextStanza(*m_store, m_meJid.toStdString(),
                                             pending.jid.toStdString(),
                                             pending.text.toStdString(),
                                             pending.msgId.toStdString(), devices, plan,
                                             error);
    if (!built) {
        emit sendResult(pending.msgId, false, QString::fromStdString(error));
        DLOG(this, "encrypt failed for " + pending.jid + ": " +
                       QString::fromStdString(error));
        return;
    }

    if (plan.usedPreKey) {
        if (m_accountIdentity.isEmpty()) {
            emit sendResult(pending.msgId, false, "missing paired device identity");
            return;
        }
        plan.stanza.addChild(BinaryNode("device-identity").setBytes(toStd(m_accountIdentity)));
    }
    if (!sendNode(plan.stanza)) {
        emit sendResult(pending.msgId, false, "could not queue message");
        return;
    }
    DLOG(this, QString("sent %1 to %2 device(s)%3")
                   .arg(pending.msgId)
                   .arg(plan.deviceCount)
                   .arg(plan.usedPreKey ? " (pre-key message)" : ""));
    const quint64 epoch = m_connectionEpoch;
    emit sendResult(pending.msgId, true, QString());
    if (epoch == m_connectionEpoch) showQueuedMessage(pending);
}
