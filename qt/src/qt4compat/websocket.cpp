#include "websocket.h"

#include <QHostAddress>
#include <QSslSocket>
#include <QTimer>

#include "../direct/sha256.h"
#include "../direct/compat.h"
#include <exception>

namespace {

const char *const kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
const int kMaxHandshakeBytes = 32 * 1024;
// Limit memory use even when a peer advertises a huge or fragmented frame.
const int kMaxMessageBytes = 8 * 1024 * 1024;

bool hasToken(const QByteArray &value, const QByteArray &token) {
    const QList<QByteArray> tokens = value.toLower().split(',');
    for (int i = 0; i < tokens.size(); ++i)
        if (tokens.at(i).trimmed() == token) return true;
    return false;
}
bool unsafeHeader(const QByteArray &value) {
    return value.contains('\r') || value.contains('\n') || value.contains(char(0));
}

// Opcodes (RFC 6455 §5.2).
enum Opcode {
    OpContinuation = 0x0,
    OpText = 0x1,
    OpBinary = 0x2,
    OpClose = 0x8,
    OpPing = 0x9,
    OpPong = 0xA,
};

QByteArray base64(const QByteArray &data) { return data.toBase64(); }

} // namespace

QtWsSocket::QtWsSocket(QObject *parent)
    : QObject(parent),
      m_socket(new QSslSocket(this)),
      m_timeout(new QTimer(this)),
      m_fragmentOpcode(OpContinuation),
      m_httpDone(false),
      m_ready(false),
      m_closeSent(false) {
    connect(m_socket, SIGNAL(encrypted()), this, SLOT(onEncrypted()));
    connect(m_socket, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
    connect(m_socket, SIGNAL(disconnected()), this, SLOT(onSocketClosed()));
    connect(m_socket, SIGNAL(error(QAbstractSocket::SocketError)), this,
            SLOT(onSocketError(QAbstractSocket::SocketError)));
    connect(m_socket, SIGNAL(sslErrors(QList<QSslError>)), this,
            SLOT(onSslErrors(QList<QSslError>)));

    m_timeout->setSingleShot(true);
    m_timeout->setInterval(20000);
    connect(m_timeout, SIGNAL(timeout()), this, SLOT(onHandshakeTimeout()));
}

QtWsSocket::~QtWsSocket() {
    // The socket is a child; stop it from emitting into a half-destroyed object.
    disconnect(m_socket, 0, this, 0);
}

void QtWsSocket::open(const QUrl &url, const QByteArray &origin,
                      const QByteArray &userAgent) {
    if (m_socket->state() != QAbstractSocket::UnconnectedState) abort();
    m_url = url;
    m_origin = origin;
    m_userAgent = userAgent;
    m_buffer.clear();
    m_fragment.clear();
    m_fragmentOpcode = OpContinuation;
    m_httpDone = false;
    m_ready = false;
    m_closeSent = false;
    m_lastError.clear();

    const QString host = url.host();
    const int portValue = url.port(443);
    if (url.scheme().toLower() != "wss" || host.isEmpty() || portValue < 1 || portValue > 65535 ||
        !url.userInfo().isEmpty() || url.hasFragment() || unsafeHeader(origin) || unsafeHeader(userAgent)) {
        fail("invalid secure websocket URL or headers");
        return;
    }
    const quint16 port = quint16(portValue);

    // Qt 4.7 defaults to SSLv3. Allow the device's patched TLS backend to
    // negotiate instead; Qt 4 cannot enforce a TLS 1.2 minimum itself.
    // The device/backend must enforce the intended protocol policy.
#if QT_VERSION < QT_VERSION_CHECK(5, 0, 0)
    m_socket->setProtocol(QSsl::AnyProtocol);
#elif QT_VERSION < QT_VERSION_CHECK(5, 12, 0)
    m_socket->setProtocol(QSsl::SecureProtocols);
#else
    m_socket->setProtocol(QSsl::TlsV1_2OrLater);
#endif

    // A fresh 16-byte nonce for Sec-WebSocket-Key.
    try {
        const wa::crypto::Bytes random = wa::crypto::randomBytes(16);
        m_handshakeKey = base64(QByteArray(
            reinterpret_cast<const char *>(wa::compat::dataOf(random)), int(random.size())));
    } catch (const std::exception &e) {
        fail(QString::fromLatin1(e.what()));
        return;
    }

    // Symbian's root store is older than WhatsApp's certificate chain; allow an
    // opt-in override instead of silently weakening TLS.
    m_socket->setPeerVerifyMode(!qgetenv("OPENKNOT_INSECURE_TLS").isEmpty()
                                    ? QSslSocket::VerifyNone : QSslSocket::AutoVerifyPeer);

    m_socket->setReadBufferSize(kMaxMessageBytes + kMaxHandshakeBytes + 16);
    m_socket->connectToHostEncrypted(host, port);
    m_timeout->start();
}

void QtWsSocket::close() {
    if (!m_ready) {
        abort();
        return;
    }
    if (!m_closeSent) {
        sendFrame(OpClose, QByteArray());
        if (!m_ready) return; // sendFrame may fail and abort
        m_closeSent = true;
    }
    m_socket->flush();
    m_timeout->stop();
    m_ready = false;
    m_socket->disconnectFromHost();
    emit disconnected();
}

void QtWsSocket::abort() {
    m_timeout->stop();
    const bool wasReady = m_ready;
    m_ready = false;
    m_socket->abort();
    if (wasReady) emit disconnected();
}

void QtWsSocket::fail(const QString &reason) {
    m_lastError = reason;
    emit error(reason);
    abort();
}

void QtWsSocket::onHandshakeTimeout() {
    if (m_ready) return;
    fail("websocket handshake timed out");
}

void QtWsSocket::onSslErrors(const QList<QSslError> &errors) {
    if (!qgetenv("OPENKNOT_INSECURE_TLS").isEmpty()) {
        m_socket->ignoreSslErrors();
        return;
    }
    QString reason = "TLS error";
    if (!errors.isEmpty()) reason += ": " + errors.first().errorString();
    reason += " (set OPENKNOT_INSECURE_TLS=1 to accept the certificate anyway)";
    fail(reason);
}

void QtWsSocket::onSocketError(QAbstractSocket::SocketError) {
    fail(m_socket->errorString());
}

void QtWsSocket::onSocketClosed() {
    m_timeout->stop();
    const bool wasReady = m_ready;
    m_ready = false;
    if (wasReady) emit disconnected();
}

void QtWsSocket::onEncrypted() { sendHttpHandshake(); }

void QtWsSocket::sendHttpHandshake() {
    QByteArray host = m_url.host().toLatin1();
    if (host.contains(':')) host = "[" + host + "]";
    if (m_url.port(443) != 443) host += ":" + QByteArray::number(m_url.port());
    QByteArray path = m_url.encodedPath();
    if (path.isEmpty()) path = "/";
    if (m_url.hasQuery()) path += "?" + m_url.encodedQuery();
    QByteArray request;
    request += "GET " + path + " HTTP/1.1\r\n";
    request += "Host: " + host + "\r\n";
    request += "Upgrade: websocket\r\n";
    request += "Connection: Upgrade\r\n";
    request += "Sec-WebSocket-Key: " + m_handshakeKey + "\r\n";
    request += "Sec-WebSocket-Version: 13\r\n";
    if (!m_origin.isEmpty()) request += "Origin: " + m_origin + "\r\n";
    if (!m_userAgent.isEmpty()) request += "User-Agent: " + m_userAgent + "\r\n";
    request += "\r\n";
    if (m_socket->write(request) != request.size()) { fail("cannot write websocket handshake"); return; }
    m_socket->flush();
}

void QtWsSocket::onReadyRead() {
    while (m_socket->bytesAvailable() > 0) {
        const QByteArray chunk = m_socket->read(8192);
        if (chunk.isEmpty()) return;
        m_buffer += chunk;
        if (!m_httpDone) {
            if (!processHttpResponse()) {
                if (m_socket->state() == QAbstractSocket::UnconnectedState) return;
                continue;
            }
        }
        if (!m_ready) return;
        processFrames();
        if (!m_ready) return;
        if (m_buffer.size() > kMaxMessageBytes + 10) {
            fail("websocket receive buffer too large"); return;
        }
    }
}

bool QtWsSocket::processHttpResponse() {
    const int end = m_buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (m_buffer.size() > kMaxHandshakeBytes) fail("oversized websocket handshake response");
        return false;
    }
    if (end + 4 > kMaxHandshakeBytes) { fail("oversized websocket handshake response"); return false; }
    const QByteArray head = m_buffer.left(end);
    m_buffer.remove(0, end + 4);
    const QList<QByteArray> lines = head.split('\n');
    const QList<QByteArray> status = lines.first().trimmed().split(' ');
    if (status.size() < 2 || status.at(0) != "HTTP/1.1" || status.at(1) != "101") {
        fail("websocket upgrade refused"); return false;
    }
    QByteArray accept, upgrade, connection;
    bool seenAccept = false;
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) { fail("invalid websocket handshake header"); return false; }
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        if (name == "sec-websocket-accept") {
            if (seenAccept) { fail("duplicate websocket accept header"); return false; }
            seenAccept = true; accept = value;
        } else if (name == "upgrade") upgrade += "," + value;
        else if (name == "connection") connection += "," + value;
        else if (name == "sec-websocket-extensions" || name == "sec-websocket-protocol") {
            fail("unsolicited websocket extension or protocol"); return false;
        }
    }
    const QByteArray signed_ = m_handshakeKey + kGuid;
    const wa::crypto::Bytes digest = wa::crypto::sha1(
        wa::crypto::Bytes(signed_.constData(), signed_.constData() + signed_.size()));
    const QByteArray expected = base64(
        QByteArray(reinterpret_cast<const char *>(wa::compat::dataOf(digest)), int(digest.size())));
    if (!seenAccept || accept != expected || !hasToken(upgrade, "websocket") ||
        !hasToken(connection, "upgrade")) {
        fail("invalid websocket upgrade headers"); return false;
    }

    m_httpDone = true;
    m_ready = true;
    m_timeout->stop();
    emit connected();
    return true;
}

bool QtWsSocket::sendFrame(quint8 opcode, const QByteArray &payload) {
    if (!m_socket || m_socket->state() != QAbstractSocket::ConnectedState) return false;

    QByteArray frame;
    frame += char(0x80 | (opcode & 0x0f));   // FIN + opcode

    const int size = payload.size();
    if (size > kMaxMessageBytes) { fail("websocket message too large"); return false; }
    if (size < 126) {
        frame += char(0x80 | size);          // masked, 7-bit length
    } else if (size <= 0xffff) {
        frame += char(0x80 | 126);
        frame += char((size >> 8) & 0xff);
        frame += char(size & 0xff);
    } else {
        frame += char(0x80 | 127);
        for (int shift = 56; shift >= 0; shift -= 8)
            frame += char((quint64(size) >> shift) & 0xff);
    }

    // Client frames must be masked with a fresh 32-bit key (RFC 6455 §5.3).
    try {
        const wa::crypto::Bytes maskBytes = wa::crypto::randomBytes(4);
        const QByteArray mask(reinterpret_cast<const char *>(wa::compat::dataOf(maskBytes)), 4);
        frame += mask;

        QByteArray masked(payload);
        for (int i = 0; i < masked.size(); i++) masked[i] = char(masked.at(i) ^ mask.at(i % 4));
        frame += masked;

        if (m_socket->write(frame) != frame.size()) {
            fail("cannot write websocket frame"); return false;
        }
        return m_ready;
    } catch (const std::exception &e) {
        fail(QString::fromLatin1(e.what())); return false;
    }
}

bool QtWsSocket::sendBinaryMessage(const QByteArray &payload) {
    if (!m_ready) return false;
    if (!sendFrame(OpBinary, payload)) {
        if (m_ready) fail("websocket is not connected");
        return false;
    }
    m_socket->flush();
    return m_ready;
}

void QtWsSocket::processFrames() {
    while (m_ready) {
        if (m_buffer.size() < 2) return;
        const quint8 b0 = quint8(m_buffer.at(0));
        const quint8 b1 = quint8(m_buffer.at(1));
        const bool fin = (b0 & 0x80) != 0;
        const quint8 opcode = b0 & 0x0f;
        const bool control = (opcode & 0x08) != 0;
        quint64 length = quint64(b1 & 0x7f);
        int offset = 2;
        if ((b0 & 0x70) || (b1 & 0x80) ||
            (opcode != OpContinuation && opcode != OpText && opcode != OpBinary &&
             opcode != OpClose && opcode != OpPing && opcode != OpPong) ||
            (control && (!fin || length > 125))) {
            fail("invalid websocket frame flags or opcode"); return;
        }
        if (length == 126) {
            if (m_buffer.size() < 4) return;
            length = (quint64(quint8(m_buffer.at(2))) << 8) | quint64(quint8(m_buffer.at(3)));
            offset = 4;
            if (length < 126) { fail("noncanonical websocket frame length"); return; }
        } else if (length == 127) {
            if (m_buffer.size() < 10) return;
            if (quint8(m_buffer.at(2)) & 0x80) { fail("invalid websocket frame length"); return; }
            length = 0;
            for (int i = 0; i < 8; ++i)
                length = (length << 8) | quint64(quint8(m_buffer.at(2 + i)));
            offset = 10;
            if (length <= 0xffff) { fail("noncanonical websocket frame length"); return; }
        }
        if (length > quint64(kMaxMessageBytes) ||
            (opcode == OpContinuation && length > quint64(kMaxMessageBytes - m_fragment.size()))) {
            fail("websocket message too large"); return;
        }
        if ((opcode == OpContinuation && m_fragmentOpcode == OpContinuation) ||
            ((opcode == OpBinary || opcode == OpText) && m_fragmentOpcode != OpContinuation)) {
            fail("invalid websocket fragmentation"); return;
        }
        if (quint64(m_buffer.size()) < quint64(offset) + length) return;
        const QByteArray payload = m_buffer.mid(offset, int(length));
        m_buffer.remove(0, offset + int(length));
        switch (opcode) {
        case OpBinary:
        case OpText:
            if (!fin) { m_fragment = payload; m_fragmentOpcode = opcode; }
            else emit binaryMessageReceived(payload);
            break;
        case OpContinuation:
            m_fragment += payload;
            if (fin) {
                const QByteArray message = m_fragment;
                m_fragment.clear(); m_fragmentOpcode = OpContinuation;
                emit binaryMessageReceived(message);
            }
            break;
        case OpPing:
            sendFrame(OpPong, payload);
            if (m_ready) m_socket->flush();
            break;
        case OpPong:
            break;
        case OpClose:
            if (payload.size() == 1) { fail("invalid websocket close payload"); return; }
            if (!m_closeSent) {
                sendFrame(OpClose, payload);
                if (!m_ready) return;
                m_closeSent = true;
            }
            m_socket->flush();
            m_ready = false;
            m_socket->disconnectFromHost();
            emit disconnected();
            return;
        }
    }
}
