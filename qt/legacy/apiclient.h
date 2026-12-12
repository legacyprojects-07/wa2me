#pragma once
// Proxy-mode REST client for the bundled GCCE 4.4.1 / Qt 4.7.4 kit.
//
// This is deliberately C++98: no nullptr, lambdas, range-for, auto, enum class,
// member initialisers, alias templates or STLport-missing C++11 library types.
// It talks to the same OpenKnot backend as qt/src/api_client.cpp, but uses only
// QObject signal/slot connections (Qt 4.7 has no functor connect).

#include <QObject>
#include <QMap>
#include <QString>
#include <QByteArray>
#include <QList>

#include "models.h"
#include "qt4compat/json.h"

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;
class QUrl;

class LegacyApiClient : public QObject {
    Q_OBJECT
public:
    explicit LegacyApiClient(QObject *parent = 0);
    ~LegacyApiClient();

    void setBaseUrl(const QString &url);
    void setApiKey(const QString &key);
    QString baseUrl() const { return m_baseUrl; }
    QString apiKey() const { return m_apiKey; }

    void getHealth();
    void getQr();
    void getQrImage();
    void getChats(int limit = 200);
    void getMessages(const QString &jid, int limit = 100);
    void sendText(const QString &jid, const QString &text);
    void sync(qint64 sinceMs = 0, int limit = 200);

signals:
    void chatsReady(const QList<Chat> &chats);
    void messagesReady(const QString &jid, const QList<Message> &messages);
    void qrReady(const QString &status, const QString &qrDataUrl);
    void qrImageReady(const QByteArray &pngBytes);
    void sendDone(bool ok, const QString &message);
    void syncReady(qint64 nextSince, const QList<Chat> &chats,
                   const QList<Message> &messages);
    void errorOccurred(const QString &message);
    void logLine(const QString &line);

private slots:
    void onFinished(QNetworkReply *reply);

private:
    QNetworkReply *get(const QString &path,
                       const QMap<QString, QString> &query,
                       int action, const QString &jid, qint64 since);
    QNetworkReply *postJson(const QString &path, const QJsonObject &body,
                            int action, const QString &jid);
    void setAuthHeader(QNetworkRequest &request) const;
    QUrl makeUrl(const QString &path) const;

    static void addQuery(QUrl *url, const QString &key, const QString &value);
    static QString encodePathSegment(const QString &value);
    static qint64 jsonInt64(const QJsonValue &value, qint64 fallback = 0);
    static Chat parseChat(const QJsonObject &object);
    static Message parseMessage(const QJsonObject &object);
    static QList<Chat> parseChatList(const QJsonArray &array);
    static QList<Message> parseMessageList(const QJsonArray &array);

    QNetworkAccessManager *m_nam;
    QString m_baseUrl;
    QString m_apiKey;
};
