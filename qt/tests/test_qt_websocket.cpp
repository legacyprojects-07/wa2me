// Exercise the actual Qt 4 WebSocket parser offline, with no fake production
// transport. Header and byte fragments are injected directly into the parser.
#include "test_qt_websocket.h"
#include "qt4compat/websocket.h"
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *name) {
    if (!ok) { std::fprintf(stderr, "FAIL Qt WebSocket: %s\n", name); ++failures; }
}
class QtWsSocketTestAccess {
public:
    static void reset(QtWsSocket &s) {
        s.m_buffer.clear(); s.m_fragment.clear(); s.m_fragmentOpcode = 0;
        s.m_ready = false; s.m_httpDone = false; s.m_closeSent = false;
        s.m_lastError.clear(); s.m_handshakeKey = "dGhlIHNhbXBsZSBub25jZQ==";
    }
    static bool handshake(QtWsSocket &s, const QByteArray &data) {
        s.m_buffer += data; return s.processHttpResponse();
    }
    static void frame(QtWsSocket &s, const QByteArray &data) {
        s.m_buffer += data; s.processFrames();
    }
    static void fullFragment(QtWsSocket &s) {
        s.m_fragment = QByteArray(8 * 1024 * 1024, 'a'); s.m_fragmentOpcode = 2;
    }
};
static QByteArray frame(unsigned first, const QByteArray &data) {
    QByteArray out; out += char(first); out += char(data.size()); out += data; return out;
}
static void connectEvents(QtWsSocket &socket, WebSocketEvents &events) {
    QObject::connect(&socket, SIGNAL(connected()), &events, SLOT(connected()));
    QObject::connect(&socket, SIGNAL(disconnected()), &events, SLOT(disconnected()));
    QObject::connect(&socket, SIGNAL(binaryMessageReceived(QByteArray)), &events, SLOT(binary(QByteArray)));
    QObject::connect(&socket, SIGNAL(error(QString)), &events, SLOT(error(QString)));
}
static QByteArray response(const QByteArray &status, const QByteArray &headers) {
    return "HTTP/1.1 " + status + " Switching Protocols\r\n" + headers + "\r\n";
}
static const char *const validHeaders = "Upgrade: WebSocket\r\nConnection: keep-alive, Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n";
void testQtWebSocket() {
    QtWsSocket s; WebSocketEvents e; connectEvents(s, e);
    QtWsSocketTestAccess::reset(s);
    QByteArray valid = response("101", validHeaders);
    check(!QtWsSocketTestAccess::handshake(s, valid.left(20)) && e.connectedCount == 0,
          "partial HTTP response waits");
    check(QtWsSocketTestAccess::handshake(s, valid.mid(20)) && e.connectedCount == 1 && s.isConnected(),
          "valid RFC handshake and tokens accepted");
    QtWsSocketTestAccess::frame(s, frame(0x02, "one"));
    QtWsSocketTestAccess::frame(s, frame(0x89, "ping"));
    QtWsSocketTestAccess::frame(s, frame(0x80, "two").left(3));
    check(e.messages.isEmpty(), "partial continuation not emitted");
    QtWsSocketTestAccess::frame(s, frame(0x80, "two").mid(3));
    check(e.messages.size() == 1 && e.messages[0] == "onetwo", "fragmentation with interleaved ping");
    QtWsSocketTestAccess::frame(s, frame(0x82, "next") + frame(0x82, "last"));
    check(e.messages.size() == 3 && e.messages[1] == "next" && e.messages[2] == "last", "coalesced frames");
    QtWsSocketTestAccess::frame(s, frame(0x88, QByteArray()));
    check(!s.isConnected() && e.disconnectedCount == 1, "close notifies once");

    const QByteArray cases[] = {
        response("200", validHeaders), response("1010", validHeaders),
        response("101", "Upgrade: websocket\r\nConnection: Upgrade\r\n"),
        response("101", "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: wrong\r\n"),
        response("101", "Upgrade: websocket\r\nConnection: keep-alive\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"),
        response("101", "Upgrade: other\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"),
        response("101", QByteArray(validHeaders) + "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n"),
        response("101", QByteArray(validHeaders) + "Sec-WebSocket-Extensions: permessage-deflate\r\n"),
        response("101", QByteArray(validHeaders) + "Sec-WebSocket-Protocol: other\r\n"),
        response("101", QByteArray(validHeaders) + "Bad header\r\n"),
        response("101", QByteArray(validHeaders) + "X-Large: " + QByteArray(32768, 'a') + "\r\n")
    };
    for (unsigned i = 0; i < sizeof(cases)/sizeof(cases[0]); ++i) {
        QtWsSocketTestAccess::reset(s); e.errorText.clear();
        check(!QtWsSocketTestAccess::handshake(s, cases[i]) && !e.errorText.isEmpty() && !s.isConnected(),
              "invalid upgrade rejected");
    }
    const QByteArray malformed[] = {
        QByteArray("\x82\x80", 2),             // server must not mask
        QByteArray("\xc2\x00", 2),             // RSV1
        QByteArray("\x83\x00", 2),             // reserved opcode
        QByteArray("\x80\x00", 2),             // continuation without opener
        QByteArray("\x09\x00", 2),             // fragmented ping
        QByteArray("\x89\x7e", 2),             // oversized control frame
        QByteArray("\x82\x7e\x00\x7d", 4),   // noncanonical 16-bit length
        QByteArray("\x82\x7f\x80\x00\x00\x00\x00\x00\x00\x00", 10),
        QByteArray("\x82\x7f\x00\x00\x00\x00\x00\x00\x00\x01", 10),
        QByteArray("\x82\x7f\x00\x00\x00\x00\x01\x00\x00\x00", 10), // > limit
        QByteArray("\x88\x01\x00", 3)          // malformed close
    };
    for (unsigned i = 0; i < sizeof(malformed)/sizeof(malformed[0]); ++i) {
        QtWsSocketTestAccess::reset(s); e.errorText.clear();
        check(QtWsSocketTestAccess::handshake(s, valid), "malformed fixture handshake");
        QtWsSocketTestAccess::frame(s, malformed[i]);
        check(!e.errorText.isEmpty() && !s.isConnected(), "malformed frame rejected");
    }
    QtWsSocketTestAccess::reset(s); e.errorText.clear();
    check(QtWsSocketTestAccess::handshake(s, valid), "fragment conflict fixture handshake");
    QtWsSocketTestAccess::frame(s, frame(0x02, "start") + frame(0x82, "unexpected"));
    check(!e.errorText.isEmpty() && !s.isConnected(), "new data frame during fragmentation rejected");
    check(s.errorString().size() > 0, "parser failure records reason");
    QtWsSocketTestAccess::reset(s); e.errorText.clear();
    check(QtWsSocketTestAccess::handshake(s, valid), "aggregate size fixture handshake");
    QtWsSocketTestAccess::fullFragment(s);
    QtWsSocketTestAccess::frame(s, frame(0x80, "x"));
    check(!s.isConnected() && !e.errorText.isEmpty(), "fragment aggregate size limit enforced");
    if (failures) std::fprintf(stderr, "Qt WebSocket: FAILED (%d)\n", failures);
}
int qtWebSocketFailures() { return failures; }
