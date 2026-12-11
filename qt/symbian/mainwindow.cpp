#include "mainwindow.h"
#include "direct/whatsapp_direct.h"
#include "third_party/qrcodegen/qrcodegen.h"
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QVariantMap>
#include <QtAlgorithms>

PairingImageProvider::PairingImageProvider() : QDeclarativeImageProvider(QDeclarativeImageProvider::Image) {}
QImage PairingImageProvider::requestImage(const QString &, QSize *size, const QSize &requested) {
    if (m_code.isEmpty()) { if (size) *size = QSize(); return QImage(); }
    const uint8_t *qr = reinterpret_cast<const uint8_t *>(m_code.constData());
    const int count = qrcodegen_getSize(qr);
    const int available = requested.width() > 0 ? requested.width() : 360;
    const int scale = available / (count + 8);
    if (scale < 1) { if (size) *size = QSize(); return QImage(); }
    QImage image((count + 8) * scale, (count + 8) * scale, QImage::Format_RGB32);
    image.fill(qRgb(255,255,255));
    for (int y = 0; y < count; ++y) for (int x = 0; x < count; ++x) {
        if (!qrcodegen_getModule(qr, x, y)) continue;
        for (int dy = 0; dy < scale; ++dy) for (int dx = 0; dx < scale; ++dx)
            image.setPixel((x + 4) * scale + dx, (y + 4) * scale + dy, qRgb(0,0,0));
    }
    if (size) *size = image.size();
    return image;
}
void PairingImageProvider::clear() { m_code.clear(); }
void PairingImageProvider::setPayload(const QString &payload) {
    clear();
    const QByteArray utf8 = payload.toUtf8();
    if (utf8.isEmpty() || utf8.contains('\0')) return;
    QByteArray temp(qrcodegen_BUFFER_LEN_MAX, 0), code(qrcodegen_BUFFER_LEN_MAX, 0);
    if (qrcodegen_encodeText(utf8.constData(), reinterpret_cast<uint8_t *>(temp.data()),
            reinterpret_cast<uint8_t *>(code.data()), qrcodegen_Ecc_LOW,
            qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true)) m_code = code;
}

DirectWindow::DirectWindow(PairingImageProvider *provider, QObject *parent)
    : QObject(parent), m_direct(new WhatsAppDirect(this)), m_qr(provider),
      m_status("Not connected"), m_qrRevision(0), m_qrVisible(false) {
    m_chatsChangedTimer.setSingleShot(true); m_chatsChangedTimer.setInterval(100);
    m_messagesChangedTimer.setSingleShot(true); m_messagesChangedTimer.setInterval(100);
    connect(&m_chatsChangedTimer, SIGNAL(timeout()), this, SLOT(emitChatsChanged()));
    connect(&m_messagesChangedTimer, SIGNAL(timeout()), this, SLOT(emitMessagesChanged()));
    connect(m_direct, SIGNAL(connectionUpdate(QString,QString)), this, SLOT(onConnection(QString,QString)));
    connect(m_direct, SIGNAL(streamError(QString,QString)), this, SLOT(onStreamError(QString,QString)));
    connect(m_direct, SIGNAL(qrCode(QString)), this, SLOT(onPairingRef(QString)));
    connect(m_direct, SIGNAL(paired(QString)), this, SLOT(onPaired(QString)));
    connect(m_direct, SIGNAL(chatUpdated(Chat)), this, SLOT(onChat(Chat)));
    connect(m_direct, SIGNAL(messageAdded(Message)), this, SLOT(onMessage(Message)));
    connect(m_direct, SIGNAL(messageStatus(QString,QString,QString)), this, SLOT(onMessageStatus(QString,QString,QString)));
    connect(m_direct, SIGNAL(sendResult(QString,bool,QString)), this, SLOT(onSendResult(QString,bool,QString)));
    connect(m_direct, SIGNAL(mediaSaved(QString,QString,QString)), this, SLOT(onMediaSaved(QString,QString,QString)));
    connect(m_direct, SIGNAL(mediaFailed(QString,QString,QString)), this, SLOT(onMediaFailed(QString,QString,QString)));
    connect(m_direct, SIGNAL(historySyncReceived(int,int,int)), this, SLOT(onHistory(int,int,int)));
    connect(m_direct, SIGNAL(historyCacheRestored(int,int)), this, SLOT(onHistoryRestored(int,int)));
}
void DirectWindow::start(const QString &credentialsPath) {
    QString path = credentialsPath;
    if (path.isEmpty()) {
        const QString data = QDesktopServices::storageLocation(QDesktopServices::DataLocation);
        if (data.isEmpty() || !QDir::isAbsolutePath(data)) { setStatus("Cannot find private credentials directory"); return; }
        path = QDir(data).filePath("credentials.json");
    }
    m_direct->setCredentialsPath(path);
    // Let the initial window geometry and orientation settle before networking
    // and potential history callbacks cause QML list updates.
    QTimer::singleShot(250, this, SLOT(connectDirect()));
}
void DirectWindow::setStatus(const QString &status) { m_status = status; emit statusChanged(); }
void DirectWindow::connectDirect() { m_direct->connectToWhatsApp(); }
void DirectWindow::showQr() { setStatus("Waiting for a pairing QR; connect if necessary"); m_direct->requestPairingQr(); }
void DirectWindow::hideQr() { m_qrVisible = false; emit qrChanged(); }
void DirectWindow::onConnection(const QString &state, const QString &reason) {
    setStatus(reason.isEmpty() ? state : state + ": " + reason);
    if (state == "close" || state == "error") { m_qr->clear(); m_qrVisible = false; ++m_qrRevision; emit qrChanged(); }
}
void DirectWindow::onStreamError(const QString &code, const QString &reason) { setStatus(code + ": " + reason); }
void DirectWindow::onPairingRef(const QString &ref) {
    m_qr->setPayload(ref); ++m_qrRevision; m_qrVisible = true; emit qrChanged();
    setStatus("Scan using WhatsApp Linked devices");
}
void DirectWindow::onPaired(const QString &) { m_qr->clear(); m_qrVisible = false; ++m_qrRevision; emit qrChanged(); setStatus("Paired; waiting for history"); }
void DirectWindow::emitChatsChanged() { emit chatsChanged(); }
void DirectWindow::emitMessagesChanged() { emit messagesChanged(); }
void DirectWindow::onChat(const Chat &chat) {
    if (chat.jid.isEmpty()) return;
    int i = 0; for (; i < m_chats.size(); ++i) if (m_chats.at(i).jid == chat.jid) break;
    if (i == m_chats.size()) m_chats.append(chat);
    else {
        Chat merged = chat;
        if (merged.name.isEmpty()) merged.name = m_chats.at(i).name;
        if (merged.lastMessageTs < m_chats.at(i).lastMessageTs) {
            merged.lastMessageTs = m_chats.at(i).lastMessageTs;
            merged.lastMessage = m_chats.at(i).lastMessage;
        }
        m_chats[i] = merged;
    }
    if (!m_chatsChangedTimer.isActive()) m_chatsChangedTimer.start();
}
void DirectWindow::onMessage(const Message &message) {
    if (message.chatJid.isEmpty()) return;
    QList<Message> &list = m_messages[message.chatJid];
    for (int i = 0; i < list.size(); ++i)
        if (!message.id.isEmpty() && list.at(i).id == message.id) return;
    int i = 0;
    while (i < list.size() && list.at(i).timestamp <= message.timestamp) ++i;
    list.insert(i, message);
    bool found = false;
    for (i = 0; i < m_chats.size(); ++i) if (m_chats.at(i).jid == message.chatJid) {
        found = true;
        if (message.timestamp >= m_chats.at(i).lastMessageTs) {
            m_chats[i].lastMessageTs = message.timestamp;
            m_chats[i].lastMessage = message.text.isEmpty() && message.hasMedia ?
                                    "[" + message.mediaType + "]" : message.text;
            if (!m_chatsChangedTimer.isActive()) m_chatsChangedTimer.start();
        }
        break;
    }
    if (!found) {
        Chat chat; chat.jid = message.chatJid; chat.name = message.senderName;
        chat.lastMessageTs = message.timestamp;
        chat.lastMessage = message.text.isEmpty() && message.hasMedia ? "[" + message.mediaType + "]" : message.text;
        onChat(chat);
    }
    if (m_currentJid == message.chatJid && !m_messagesChangedTimer.isActive()) m_messagesChangedTimer.start();
}
void DirectWindow::onMessageStatus(const QString &jid, const QString &id, const QString &status) {
    QList<Message> &list = m_messages[jid];
    for (int i = 0; i < list.size(); ++i) if (list[i].id == id) { list[i].status = status; break; }
    if (jid == m_currentJid && !m_messagesChangedTimer.isActive()) m_messagesChangedTimer.start();
}
static bool chatNewer(const Chat &a, const Chat &b) {
    if (a.lastMessageTs != b.lastMessageTs) return a.lastMessageTs > b.lastMessageTs;
    return a.jid < b.jid;
}
QVariantList DirectWindow::chats() const {
    QVariantList result;
    QList<Chat> sorted = m_chats; qSort(sorted.begin(), sorted.end(), chatNewer);
    for (int i = 0; i < sorted.size(); ++i) {
        QVariantMap row; row.insert("jid", sorted.at(i).jid);
        row.insert("title", sorted.at(i).name.isEmpty() ? sorted.at(i).jid : sorted.at(i).name);
        row.insert("preview", sorted.at(i).lastMessage); result.append(row);
    }
    return result;
}
QVariantList DirectWindow::messages() const {
    return messagesForJid(m_currentJid);
}
QVariantList DirectWindow::messagesForJid(const QString &jid) const {
    QVariantList result; const QList<Message> list = m_messages.value(jid);
    for (int i = 0; i < list.size(); ++i) {
        const Message &m = list.at(i); QVariantMap row;
        row.insert("msgId", m.id); row.insert("sender", m.fromMe ? "You" : (m.senderName.isEmpty() ? m.senderJid : m.senderName));
        row.insert("senderName", m.fromMe ? "You" : (m.senderName.isEmpty() ? m.senderJid : m.senderName));
        row.insert("body", m.text); row.insert("media", m.mediaType); row.insert("filename", m.fileName);
        row.insert("hasMedia", m.hasMedia); row.insert("state", m.status);
        row.insert("fromMe", m.fromMe);
        row.insert("time", m.timestamp ? QDateTime::fromTime_t(uint(m.timestamp)).toString("dd MMM hh:mm") : QString());
        result.append(row);
    }
    return result;
}
bool DirectWindow::openChat(const QString &jid) {
    const QString trimmed = jid.trimmed();
    if (trimmed.isEmpty()) { setStatus("Enter a chat JID"); return false; }
    m_currentJid = trimmed; emit currentChanged(); emit messagesChanged();
    return true;
}
void DirectWindow::sendText(const QString &text) {
    if (m_currentJid.isEmpty() || text.trimmed().isEmpty()) { setStatus("Enter a chat JID and message"); return; }
    setStatus("Preparing message; please wait");
    m_direct->sendText(m_currentJid, text);
}
void DirectWindow::sendMedia(const QString &path, const QString &caption) {
    if (m_currentJid.isEmpty() || path.trimmed().isEmpty()) { setStatus("Enter a chat JID and full file path"); return; }
    setStatus("Preparing media; please wait");
    m_direct->sendMedia(m_currentJid, path.trimmed(), caption, false);
}
void DirectWindow::downloadMedia(const QString &id, const QString &path) {
    if (m_currentJid.isEmpty() || id.isEmpty() || path.trimmed().isEmpty()) { setStatus("Enter a full save path"); return; }
    // Resolve relative paths to the device storage or home directory safely
    QString savePath = path.trimmed();
    if (!QDir::isAbsolutePath(savePath)) {
        const QString data = QDesktopServices::storageLocation(QDesktopServices::DataLocation);
        if (!data.isEmpty() && QDir::isAbsolutePath(data)) {
            savePath = QDir(data).filePath(savePath);
        } else {
            savePath = QDir::currentPath() + "/" + savePath;
        }
    }
    if (QFile::exists(savePath)) { setStatus("Save path already exists; choose another"); return; }
    m_direct->downloadMedia(m_currentJid, id, savePath);
}
void DirectWindow::writeLogToFile(const QString &line) {
    // Symbilinklog.txt feature: writes to /home/user/.openknot-qt/symbilinklog.txt on device
    const QString dataDir = QDesktopServices::storageLocation(QDesktopServices::DataLocation);
    if (dataDir.isEmpty()) return;
    QDir dir(dataDir);
    if (!dir.exists()) dir.mkpath(".");
    const QString logPath = dir.filePath("symbilinklog.txt");
    QFile logFile(logPath);
    if (!logFile.open(QIODevice::Append | QIODevice::Text)) return;
    QTextStream out(&logFile);
    out << QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss.zzz") << " " << line << "\n";
    logFile.close();
}
void DirectWindow::onSendResult(const QString &, bool ok, const QString &error) { setStatus(ok ? "Queued locally; delivery not confirmed" : "Send failed: " + error); }
void DirectWindow::onMediaSaved(const QString &, const QString &, const QString &path) { setStatus("Media saved: " + path); }
void DirectWindow::onMediaFailed(const QString &, const QString &, const QString &error) { setStatus("Media failed: " + error); }
void DirectWindow::onHistory(int progress, int chats, int messages) { setStatus(QString("History %1%: %2 chats, %3 messages").arg(progress).arg(chats).arg(messages)); }

void DirectWindow::onHistoryRestored(int chats, int messages) { setStatus(QString("Loaded %1 cached chats, %2 messages").arg(chats).arg(messages)); }
