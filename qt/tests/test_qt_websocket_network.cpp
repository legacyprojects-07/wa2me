#include "test_qt_websocket.h"
#include "qt4compat/websocket.h"
#include <cstdio>
#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>
#include <QSslCertificate>
#include <QSslSocket>
#include <QUrl>

WebSocketNetworkEvents::WebSocketNetworkEvents(QtWsSocket *s, QEventLoop *l)
    : socket(s), loop(l), connectedFlag(false), disconnectedFlag(false) {}
void WebSocketNetworkEvents::connected() { connectedFlag = true; socket->sendBinaryMessage("client payload"); }
void WebSocketNetworkEvents::disconnected() { disconnectedFlag = true; loop->quit(); }
void WebSocketNetworkEvents::binary(const QByteArray &data) { message = data; }
void WebSocketNetworkEvents::error(const QString &text) { failure = text; loop->quit(); }
int testQtWebSocketNetwork(int port, const QString &caFile, bool trusted) {
    if (!QSslSocket::supportsSsl()) { std::fprintf(stderr, "Qt SSL backend unavailable\n"); return 1; }
    if (trusted) {
        const QList<QSslCertificate> ca = QSslCertificate::fromPath(caFile);
        if (ca.isEmpty()) { std::fprintf(stderr, "missing TLS test certificate\n"); return 1; }
        QSslSocket::setDefaultCaCertificates(ca);
    }
    QtWsSocket socket;
    QEventLoop loop;
    WebSocketNetworkEvents events(&socket, &loop);
    QObject::connect(&socket, SIGNAL(connected()), &events, SLOT(connected()));
    QObject::connect(&socket, SIGNAL(disconnected()), &events, SLOT(disconnected()));
    QObject::connect(&socket, SIGNAL(binaryMessageReceived(QByteArray)), &events, SLOT(binary(QByteArray)));
    QObject::connect(&socket, SIGNAL(error(QString)), &events, SLOT(error(QString)));
    QTimer timer; timer.setSingleShot(true);
    QObject::connect(&timer, SIGNAL(timeout()), &loop, SLOT(quit()));
    timer.start(10000);
    socket.open(QUrl(QString("wss://127.0.0.1:%1/socket?test=1").arg(port)),
                "https://web.whatsapp.com", "OpenKnot test");
    loop.exec();
    const bool ok = trusted ? events.connectedFlag && events.disconnectedFlag &&
                                  events.message == "hello world" && events.failure.isEmpty()
                            : !events.connectedFlag && events.failure.contains("certificate", Qt::CaseInsensitive);
    if (!ok) std::fprintf(stderr, "Qt WebSocket TLS %s failed: connected=%d disconnected=%d message=%d error=%s\n",
                          trusted ? "trusted" : "untrusted", int(events.connectedFlag),
                          int(events.disconnectedFlag), events.message.size(), events.failure.toUtf8().constData());
    return ok ? 0 : 1;
}
