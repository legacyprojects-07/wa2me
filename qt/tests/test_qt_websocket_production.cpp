// Runtime checks compiled without WA_DIRECT_TEST, using the production socket.
#include "qt4compat/websocket.h"
#include "test_qt_websocket.h"
#include <QAbstractSocket>
#include <QCoreApplication>
#include <QSslSocket>
#include <QUrl>
#include <cstdio>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (argc == 5 && QByteArray(argv[1]) == "--network-test")
        return testQtWebSocketNetwork(QByteArray(argv[2]).toInt(), QString::fromLocal8Bit(argv[3]),
                                      QByteArray(argv[4]) == "trusted");
    qputenv("OPENKNOT_INSECURE_TLS", "");
    QtWsSocket socket;
    socket.open(QUrl("wss://127.0.0.1:4443/socket"), "https://web.whatsapp.com", "test");
    QSslSocket *underlying = socket.findChild<QSslSocket *>();
    const bool ok = underlying && underlying->protocol() == QSsl::AnyProtocol &&
                    underlying->peerVerifyMode() == QSslSocket::AutoVerifyPeer &&
                    !socket.errorString().contains("TLS 1.2 minimum");
    socket.abort();
    std::printf("Qt 4 production socket configuration: %s\n", ok ? "PASS" : "FAILED");
    return ok ? 0 : 1;
}
