#pragma once
#include <QObject>
#include <QString>
#include <QByteArray>
class DirectEvents : public QObject {
    Q_OBJECT
public:
    DirectEvents() : sent(0), failed(0), pairedCount(0), transportCount(0), errors(0), groupFailed(0), mediaFailures(0), loggedOutCount(0), connectionErrors(0) {}
    int sent, failed, pairedCount, transportCount, errors, groupFailed, mediaFailures, loggedOutCount, connectionErrors;
    QString lastError;
public slots:
    void sendResult(const QString &, bool ok, const QString &error) {
        if (ok) ++sent; else { ++failed; lastError = error; }
    }
    void groupResult(const QString &, const QString &, bool ok, const QString &) { if (!ok) ++groupFailed; }
    void paired(const QString &) { ++pairedCount; }
    void mediaFailed(const QString &, const QString &, const QString &) { ++mediaFailures; }
    void loggedOut() { ++loggedOutCount; }
    void connection(const QString &state, const QString &error) {
        if (state == "error") { ++connectionErrors; lastError = error; }
    }
    void transportReady() { ++transportCount; }
    void streamError(const QString &, const QString &message) { ++errors; lastError = message; }
};
#include "../src/models.h"
class HistoryEvents : public QObject {
    Q_OBJECT
public:
    HistoryEvents() : chats(0), messages(0), syncs(0), errors(0), restored(0) {}
    int chats, messages, syncs, errors, restored;
    QList<Message> received;
public slots:
    void chat(const Chat &) { ++chats; }
    void message(const Message &m) { ++messages; received.append(m); }
    void sync(int, int, int) { ++syncs; }
    void cache(int, int) { ++restored; }
    void error(const QString &, const QString &) { ++errors; }
};
class WhatsAppDirect;
class QEventLoop;
class DirectUploadEvents : public QObject {
    Q_OBJECT
public:
    DirectUploadEvents(WhatsAppDirect *client, QEventLoop *eventLoop);
    WhatsAppDirect *client;
    QEventLoop *loop;
    bool uploadQueued, acknowledged;
    QString errorText;
public slots:
    void connected();
    void binary(const QByteArray &data);
    void error(const QString &text);
};
class DirectPairEvents : public QObject {
    Q_OBJECT
public:
    DirectPairEvents(WhatsAppDirect *client, QEventLoop *eventLoop);
    WhatsAppDirect *client;
    QEventLoop *loop;
    int replies, pairedCount;
    QString errorText;
public slots:
    void connected();
    void binary(const QByteArray &data);
    void paired(const QString &) { ++pairedCount; }
    void error(const QString &text);
};

class ReentrantMediaEvents : public QObject {
    Q_OBJECT
public:
    ReentrantMediaEvents(WhatsAppDirect *w, const QString &stage) : client(w), trigger(stage), calls(0) {}
    WhatsAppDirect *client;
    QString trigger;
    int calls;
public slots:
    void progress(const QString &, const QString &stage);
};
class ReconnectDuringLogout : public QObject {
    Q_OBJECT
public:
    explicit ReconnectDuringLogout(WhatsAppDirect *w) : client(w), calls(0) {}
    WhatsAppDirect *client;
    int calls;
public slots:
    void failed(const QString &, const QString &, const QString &);
};
