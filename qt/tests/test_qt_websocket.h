#pragma once
#include <QObject>
#include <QByteArray>
#include <QString>
#include <QList>

class WebSocketEvents : public QObject {
    Q_OBJECT
public:
    WebSocketEvents() : connectedCount(0), disconnectedCount(0) {}
    int connectedCount, disconnectedCount;
    QList<QByteArray> messages;
    QString errorText;
public slots:
    void connected() { ++connectedCount; }
    void disconnected() { ++disconnectedCount; }
    void binary(const QByteArray &data) { messages.append(data); }
    void error(const QString &text) { errorText = text; }
};
void testQtWebSocket();

class QtWsSocket;
class QEventLoop;
class WebSocketNetworkEvents : public QObject {
    Q_OBJECT
public:
    WebSocketNetworkEvents(QtWsSocket *socket, QEventLoop *loop);
    QtWsSocket *socket;
    QEventLoop *loop;
    bool connectedFlag, disconnectedFlag;
    QByteArray message;
    QString failure;
public slots:
    void connected();
    void disconnected();
    void binary(const QByteArray &data);
    void error(const QString &text);
};
int testQtWebSocketNetwork(int port, const QString &caFile, bool trusted);
