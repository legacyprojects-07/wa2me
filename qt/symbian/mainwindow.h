#pragma once
// QObject bridge for the Qt Quick 1 UI; no proxy or QWidget-based UI.
#include <QObject>
#include <QHash>
#include <QList>
#include <QVariantList>
#include <QImage>
#include <QTimer>
#include <QDeclarativeImageProvider>
#include "models.h"

class WhatsAppDirect;

class PairingImageProvider : public QDeclarativeImageProvider {
public:
    PairingImageProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize);
    void setPayload(const QString &payload);
    void clear();
private:
    QByteArray m_code;
};

class DirectWindow : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString currentJid READ currentJid NOTIFY currentChanged)
    Q_PROPERTY(QVariantList chats READ chats NOTIFY chatsChanged)
    Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
    Q_PROPERTY(int qrRevision READ qrRevision NOTIFY qrChanged)
    Q_PROPERTY(bool qrVisible READ qrVisible NOTIFY qrChanged)
public:
    explicit DirectWindow(PairingImageProvider *provider, QObject *parent = 0);
    void start(const QString &credentialsPath);
    QString status() const { return m_status; }
    QString currentJid() const { return m_currentJid; }
    QVariantList chats() const;
    QVariantList messages() const;
    int qrRevision() const { return m_qrRevision; }
    bool qrVisible() const { return m_qrVisible; }
public slots:
    void connectDirect();
    void writeLogToFile(const QString &line); // Symbilinklog.txt feature
public:
    Q_INVOKABLE void showQr();
    Q_INVOKABLE void hideQr();
    Q_INVOKABLE bool openChat(const QString &jid);
    Q_INVOKABLE void sendText(const QString &text);
    Q_INVOKABLE void sendMedia(const QString &path, const QString &caption);
    Q_INVOKABLE void downloadMedia(const QString &id, const QString &path);
    Q_INVOKABLE QVariantList messagesForJid(const QString &jid) const;
signals:
    void statusChanged();
    void currentChanged();
    void chatsChanged();
    void messagesChanged();
    void qrChanged();
private slots:
    void onConnection(const QString &state, const QString &reason);
    void onStreamError(const QString &code, const QString &reason);
    void onPairingRef(const QString &ref);
    void onPaired(const QString &jid);
    void onChat(const Chat &chat);
    void onMessage(const Message &message);
    void onMessageStatus(const QString &jid, const QString &id, const QString &status);
    void onSendResult(const QString &id, bool ok, const QString &error);
    void onMediaSaved(const QString &jid, const QString &id, const QString &path);
    void onMediaFailed(const QString &jid, const QString &id, const QString &error);
    void onHistory(int progress, int chats, int messages);
    void onHistoryRestored(int chats, int messages);
    void emitChatsChanged();
    void emitMessagesChanged();
private:
    void setStatus(const QString &status);
    WhatsAppDirect *m_direct;
    PairingImageProvider *m_qr;
    QString m_status, m_currentJid;
    int m_qrRevision;
    bool m_qrVisible;
    QList<Chat> m_chats;
    QHash<QString, QList<Message> > m_messages;
    QTimer m_chatsChangedTimer, m_messagesChangedTimer;
};
