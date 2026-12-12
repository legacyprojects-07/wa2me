#include "apiclient.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QVariant>
#include <QStringList>

#include "compat.h"

namespace {

QString trimUrl(QString url) {
    while (url.endsWith('/')) url.chop(1);
    return url;
}

QString field(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    if (value.isNull() || value.isUndefined()) return QString();
    return value.toString();
}

enum Action {
    ActUnknown = 0,
    ActHealth = 1,
    ActQr,
    ActQrImage,
    ActChats,
    ActMessages,
    ActSend,
    ActSync
};

void markRequest(QNetworkReply *reply, int action, const QString &jid,
                 qint64 since) {
    if (!reply) return;
    reply->setProperty("openknot_action", action);
    reply->setProperty("openknot_jid", jid);
    reply->setProperty("openknot_since", QVariant(since));
}

} // namespace

LegacyApiClient::LegacyApiClient(QObject *parent)
    : QObject(parent),
      m_nam(new QNetworkAccessManager(this)),
      m_baseUrl("http://127.0.0.1:3000") {
    connect(m_nam, SIGNAL(finished(QNetworkReply*)),
            this, SLOT(onFinished(QNetworkReply*)));
}

LegacyApiClient::~LegacyApiClient() {}

void LegacyApiClient::setBaseUrl(const QString &url) {
    if (!url.isEmpty()) m_baseUrl = trimUrl(url);
}

void LegacyApiClient::setApiKey(const QString &key) {
    m_apiKey = key;
}

void LegacyApiClient::addQuery(QUrl *url, const QString &key,
                               const QString &value) {
    if (!url || value.isEmpty()) return;
    url->addQueryItem(key, value);
}

QString LegacyApiClient::encodePathSegment(const QString &value) {
    // Qt 4.7.4 has QUrl::toPercentEncoding; QUrl::toPercentEncoding is not a
    // QString helper, so convert its QByteArray explicitly.
    return QString::fromLatin1(QUrl::toPercentEncoding(value).constData());
}

QUrl LegacyApiClient::makeUrl(const QString &path) const {
    QString full = m_baseUrl;
    if (!path.startsWith('/')) full.append('/');
    full.append(path);
    return QUrl(full);
}

void LegacyApiClient::setAuthHeader(QNetworkRequest &request) const {
    if (!m_apiKey.isEmpty()) request.setRawHeader("X-API-Key", m_apiKey.toUtf8());
    request.setRawHeader("Accept", "application/json");
}

QNetworkReply *LegacyApiClient::get(const QString &path,
                                    const QMap<QString, QString> &query,
                                    int action, const QString &jid,
                                    qint64 since) {
    QUrl url = makeUrl(path);
    QMap<QString, QString>::const_iterator it = query.constBegin();
    for (; it != query.constEnd(); ++it)
        addQuery(&url, it.key(), it.value());

    QNetworkRequest networkRequest(url);
    setAuthHeader(networkRequest);
    QNetworkReply *reply = m_nam->get(networkRequest);
    markRequest(reply, action, jid, since);
    return reply;
}

QNetworkReply *LegacyApiClient::postJson(const QString &path,
                                         const QJsonObject &body,
                                         int action, const QString &jid) {
    QUrl url = makeUrl(path);
    QNetworkRequest networkRequest(url);
    setAuthHeader(networkRequest);
    networkRequest.setRawHeader("Content-Type", "application/json");

    const QJsonDocument document(body);
    const QByteArray bytes = document.toJson(QJsonDocument::Compact);
    QNetworkReply *reply = m_nam->post(networkRequest, bytes);
    markRequest(reply, action, jid, 0);
    return reply;
}

void LegacyApiClient::getHealth() {
    get("/health", QMap<QString, QString>(), ActHealth, QString(), 0);
}

void LegacyApiClient::getQr() {
    get("/qr", QMap<QString, QString>(), ActQr, QString(), 0);
}

void LegacyApiClient::getQrImage() {
    get("/qr-image", QMap<QString, QString>(), ActQrImage, QString(), 0);
}

void LegacyApiClient::getChats(int limit) {
    QMap<QString, QString> query;
    query.insert("all", "1");
    if (limit > 0) query.insert("limit", QString::number(limit));
    get("/chats", query, ActChats, QString(), 0);
}

void LegacyApiClient::getMessages(const QString &jid, int limit) {
    QMap<QString, QString> query;
    if (limit > 0) query.insert("limit", QString::number(limit));
    query.insert("markRead", "false");
    get("/messages/" + encodePathSegment(jid), query,
        ActMessages, jid, 0);
}

void LegacyApiClient::sendText(const QString &jid, const QString &text) {
    QJsonObject body;
    body.insert("jid", jid);
    body.insert("text", text);
    postJson("/send", body, ActSend, jid);
}

void LegacyApiClient::sync(qint64 sinceMs, int limit) {
    QMap<QString, QString> query;
    query.insert("since", QString::number(sinceMs));
    if (limit > 0) query.insert("limit", QString::number(limit));
    get("/sync", query, ActSync, QString(), sinceMs);
}

qint64 LegacyApiClient::jsonInt64(const QJsonValue &value, qint64 fallback) {
    if (value.isNull() || value.isUndefined()) return fallback;
    // QJsonValue::toInteger is Qt 5.8+; toDouble works with the Qt4 shim and
    // every Qt 5 release. Unix milliseconds are well below 2^53.
    return static_cast<qint64>(value.toDouble(static_cast<double>(fallback)));
}

Chat LegacyApiClient::parseChat(const QJsonObject &object) {
    Chat chat;
    chat.jid = field(object, "jid");
    chat.id = field(object, "id");
    if (chat.id.isEmpty()) chat.id = chat.jid;
    chat.name = field(object, "name");
    chat.isGroup = object.value("isGroup").toBool(false);
    chat.unreadCount = object.value("unreadCount").toInt(0);
    chat.lastMessageTs = jsonInt64(object.value("lastMessageTs"), 0);
    chat.lastMessage = field(object, "lastMessage");
    chat.archived = object.value("archived").toBool(false);
    chat.pinned = object.value("pinned").toBool(false);
    chat.muted = object.value("muted").toBool(false);
    chat.muteUntil = jsonInt64(object.value("muteUntil"), 0);
    return chat;
}

Message LegacyApiClient::parseMessage(const QJsonObject &object) {
    Message message;
    message.id = field(object, "id");
    message.chatJid = field(object, "chatJid");
    message.fromMe = object.value("fromMe").toBool(false);
    message.senderJid = field(object, "senderJid");
    message.senderName = field(object, "senderName");
    message.timestamp = jsonInt64(object.value("timestamp"), 0);
    message.text = field(object, "text");
    message.mediaType = field(object, "mediaType");
    message.hasMedia = object.value("hasMedia").toBool(false);
    message.mediaUrl = field(object, "mediaUrl");
    message.mediaMime = field(object, "mediaMime");
    message.fileName = field(object, "fileName");
    message.mediaSeconds = object.value("mediaSeconds").toInt(0);
    message.isPtt = object.value("isPtt").toBool(false);
    message.status = field(object, "status");
    message.deleted = object.value("deleted").toBool(false);
    message.deletedAt = jsonInt64(object.value("deletedAt"), 0);
    message.edited = object.value("edited").toBool(false);
    message.quotedId = field(object, "quotedId");

    const QJsonObject quoted = object.value("quoted").toObject();
    if (!quoted.isEmpty()) {
        message.quoted.id = field(quoted, "id");
        message.quoted.fromMe = quoted.value("fromMe").toBool(false);
        message.quoted.senderName = field(quoted, "senderName");
        message.quoted.mediaType = field(quoted, "mediaType");
        message.quoted.deleted = quoted.value("deleted").toBool(false);
        message.quoted.text = field(quoted, "text");
    }

    const QJsonArray reactions = object.value("reactions").toArray();
    for (int i = 0; i < reactions.size(); ++i) {
        const QJsonObject reactionObject = reactions.at(i).toObject();
        Reaction reaction;
        reaction.senderJid = field(reactionObject, "senderJid");
        reaction.emoji = field(reactionObject, "emoji");
        reaction.fromMe = reactionObject.value("fromMe").toBool(false);
        message.reactions.append(reaction);
    }
    return message;
}

QList<Chat> LegacyApiClient::parseChatList(const QJsonArray &array) {
    QList<Chat> result;
    for (int i = 0; i < array.size(); ++i)
        result.append(parseChat(array.at(i).toObject()));
    return result;
}

QList<Message> LegacyApiClient::parseMessageList(const QJsonArray &array) {
    QList<Message> result;
    for (int i = 0; i < array.size(); ++i)
        result.append(parseMessage(array.at(i).toObject()));
    return result;
}

void LegacyApiClient::onFinished(QNetworkReply *reply) {
    if (!reply) return;

    const int action = reply->property("openknot_action").toInt();
    const QString jid = reply->property("openknot_jid").toString();
    const qint64 requestedSince =
        reply->property("openknot_since").toLongLong();
    const QByteArray bytes = reply->readAll();
    const int status =
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray errorBytes = reply->errorString().toUtf8();

    if (reply->error() != QNetworkReply::NoError || status >= 400) {
        const QJsonDocument errorDocument = QJsonDocument::fromJson(bytes);
        QString message = field(errorDocument.object(), "error");
        if (message.isEmpty()) message = QString::fromUtf8(errorBytes);
        const QString line = QString("HTTP %1: %2").arg(status).arg(message);
        emit errorOccurred(line);
        emit logLine(line);
        reply->deleteLater();
        return;
    }

    if (action == ActQrImage) {
        emit qrImageReady(bytes);
        reply->deleteLater();
        return;
    }

    const QJsonDocument document = QJsonDocument::fromJson(bytes);
    if (document.isNull()) {
        const QString line = "Backend returned invalid JSON";
        emit errorOccurred(line);
        emit logLine(line);
        reply->deleteLater();
        return;
    }

    const QJsonObject root = document.object();
    const QJsonArray rootArray = document.array();
    const QString statusText = field(root, "status");
    const QString errorMessage = field(root, "error");

    switch (action) {
    case ActHealth: {
        const QString line = errorMessage.isEmpty()
                                 ? QString("Backend ok: %1").arg(statusText)
                                 : QString("Backend: %1").arg(errorMessage);
        emit logLine(line);
        break;
    }
    case ActQr:
        emit qrReady(statusText, field(root, "qr"));
        break;
    case ActChats:
        emit chatsReady(parseChatList(rootArray));
        break;
    case ActMessages:
        emit messagesReady(jid, parseMessageList(rootArray));
        break;
    case ActSend: {
        const bool ok = root.value("ok").toBool(false);
        emit sendDone(ok, ok ? field(root, "id") : errorMessage);
        break;
    }
    case ActSync: {
        const qint64 nextSince =
            jsonInt64(root.value("nextSince"), requestedSince);
        emit syncReady(nextSince, parseChatList(root.value("chats").toArray()),
                       parseMessageList(root.value("messages").toArray()));
        break;
    }
    default:
        break;
    }

    reply->deleteLater();
}
