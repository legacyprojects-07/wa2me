#include "mainwindow.h"

#include <QDateTime>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPixmap>
#include <QPushButton>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include "apiclient.h"
#include "compat.h"

namespace {

qint64 unixSeconds(qint64 value) {
    const qint64 millisecondCutoff = 100000000000;
    if (value > millisecondCutoff) value /= 1000;
    return value;
}

QString timeLabel(qint64 timestamp) {
    const qint64 seconds = unixSeconds(timestamp);
    return QDateTime::fromTime_t(static_cast<uint>(seconds)).toString("HH:mm");
}

QString displayText(const Message &message) {
    if (message.deleted) return QString("[deleted]");
    if (!message.text.isEmpty()) return message.text;
    if (message.hasMedia) {
        const QString type = message.mediaType.isEmpty()
                                 ? QString("media") : message.mediaType;
        return QString("[") + type + QString("]");
    }
    return QString();
}

QString messageLine(const Message &message) {
    QString sender = message.fromMe
                         ? QString("me")
                         : (message.senderName.isEmpty() ? message.senderJid
                                                        : message.senderName);
    if (sender.isEmpty()) sender = QString("unknown");
    return QString("[") + timeLabel(message.timestamp) + QString("] ") +
           sender + QString(": ") + displayText(message);
}

} // namespace

LegacyMainWindow::LegacyMainWindow(QWidget *parent)
    : QMainWindow(parent),
      m_api(new LegacyApiClient(this)),
      m_poll(new QTimer(this)),
      m_urlEdit(new QLineEdit(this)),
      m_keyEdit(new QLineEdit(this)),
      m_input(new QLineEdit(this)),
      m_connectButton(new QPushButton("Connect", this)),
      m_refreshButton(new QPushButton("Refresh / QR", this)),
      m_sendButton(new QPushButton("Send", this)),
      m_status(new QLabel("Not connected", this)),
      m_qrLabel(new QLabel(this)),
      m_chats(new QListWidget(this)),
      m_messages(new QTextEdit(this)),
      m_log(new QTextEdit(this)),
      m_since(0) {
    setWindowTitle("OpenKnot (GCCE 4.4.1 proxy)");
    resize(360, 640);

    m_urlEdit->setText("http://127.0.0.1:3000");
    m_keyEdit->setEchoMode(QLineEdit::Password);
    m_input->setPlaceholderText("Type a message");
    m_status->setWordWrap(true);
    m_qrLabel->setAlignment(Qt::AlignCenter);
    m_qrLabel->setFixedHeight(190);
    m_qrLabel->hide();
    m_chats->setMaximumHeight(140);
    m_messages->setReadOnly(true);
    m_log->setReadOnly(true);
    m_log->setMaximumHeight(70);
    m_poll->setInterval(10000);

    QWidget *central = new QWidget(this);
    QVBoxLayout *mainLayout = new QVBoxLayout(central);

    QFormLayout *connectionLayout = new QFormLayout();
    connectionLayout->addRow("Backend", m_urlEdit);
    connectionLayout->addRow("API key", m_keyEdit);
    mainLayout->addLayout(connectionLayout);

    QHBoxLayout *buttonLayout = new QHBoxLayout();
    buttonLayout->addWidget(m_connectButton);
    buttonLayout->addWidget(m_refreshButton);
    mainLayout->addLayout(buttonLayout);

    mainLayout->addWidget(m_status);
    mainLayout->addWidget(m_qrLabel);
    mainLayout->addWidget(m_chats);
    mainLayout->addWidget(m_messages, 1);

    QHBoxLayout *sendLayout = new QHBoxLayout();
    sendLayout->addWidget(m_input, 1);
    sendLayout->addWidget(m_sendButton);
    mainLayout->addLayout(sendLayout);
    mainLayout->addWidget(m_log);

    setCentralWidget(central);

    connect(m_connectButton, SIGNAL(clicked()), this, SLOT(onConnect()));
    connect(m_refreshButton, SIGNAL(clicked()), this, SLOT(onRefresh()));
    connect(m_sendButton, SIGNAL(clicked()), this, SLOT(onSend()));
    connect(m_input, SIGNAL(returnPressed()), this, SLOT(onSend()));
    connect(m_chats, SIGNAL(itemActivated(QListWidgetItem*)),
            this, SLOT(onChatActivated(QListWidgetItem*)));
    connect(m_chats, SIGNAL(itemClicked(QListWidgetItem*)),
            this, SLOT(onChatActivated(QListWidgetItem*)));
    connect(m_poll, SIGNAL(timeout()), this, SLOT(onPoll()));

    connect(m_api, SIGNAL(chatsReady(QList<Chat>)),
            this, SLOT(onChatsReady(QList<Chat>)));
    connect(m_api, SIGNAL(messagesReady(QString,QList<Message>)),
            this, SLOT(onMessagesReady(QString,QList<Message>)));
    connect(m_api, SIGNAL(qrReady(QString,QString)),
            this, SLOT(onQrReady(QString,QString)));
    connect(m_api, SIGNAL(qrImageReady(QByteArray)),
            this, SLOT(onQrImageReady(QByteArray)));
    connect(m_api, SIGNAL(sendDone(bool,QString)),
            this, SLOT(onSendDone(bool,QString)));
    connect(m_api, SIGNAL(syncReady(qint64,QList<Chat>,QList<Message>)),
            this, SLOT(onSyncReady(qint64,QList<Chat>,QList<Message>)));
    connect(m_api, SIGNAL(errorOccurred(QString)),
            this, SLOT(onError(QString)));
    connect(m_api, SIGNAL(logLine(QString)),
            this, SLOT(onLog(QString)));
}

void LegacyMainWindow::start(const QString &baseUrl, const QString &apiKey) {
    if (!baseUrl.isEmpty()) m_urlEdit->setText(baseUrl);
    if (!apiKey.isEmpty()) m_keyEdit->setText(apiKey);
    onConnect();
}

void LegacyMainWindow::onConnect() {
    m_api->setBaseUrl(m_urlEdit->text().trimmed());
    m_api->setApiKey(m_keyEdit->text().trimmed());
    m_since = 0;
    m_currentJid.clear();
    m_chats->clear();
    m_messages->clear();
    m_qrLabel->clear();
    m_qrLabel->hide();
    m_status->setText("Connecting to the OpenKnot backend...");
    m_api->getHealth();
    m_api->getChats();
    m_api->getQr();
    m_poll->start();
}

void LegacyMainWindow::onRefresh() {
    m_status->setText("Refreshing...");
    m_api->getChats();
    m_api->getQr();
    if (!m_currentJid.isEmpty()) m_api->getMessages(m_currentJid);
}

void LegacyMainWindow::onChatActivated(QListWidgetItem *item) {
    if (!item) return;
    const QString jid = item->data(Qt::UserRole).toString();
    if (jid.isEmpty() || jid == m_currentJid) return;
    m_currentJid = jid;
    m_status->setText("Loading " + jid);
    m_messages->clear();
    m_api->getMessages(jid);
}

void LegacyMainWindow::onSend() {
    const QString text = m_input->text().trimmed();
    if (m_currentJid.isEmpty() || text.isEmpty()) {
        m_status->setText("Select a chat and type a message first");
        return;
    }
    m_api->sendText(m_currentJid, text);
    m_input->clear();
    m_messages->append(QString("me: ") + text);
    m_status->setText("Sending...");
}

void LegacyMainWindow::showQrBytes(const QByteArray &pngBytes) {
    QPixmap pixmap;
    if (pngBytes.isEmpty() || !pixmap.loadFromData(pngBytes, "PNG")) {
        m_status->setText("Could not decode the QR image");
        m_log->append("Could not decode the QR image");
        return;
    }
    m_qrLabel->setPixmap(pixmap.scaled(180, 180, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation));
    m_qrLabel->show();
    m_status->setText("Scan this QR code with the phone that owns the account");
}

void LegacyMainWindow::onQrReady(const QString &status,
                                 const QString &qrDataUrl) {
    if (status == "connected") {
        m_qrLabel->clear();
        m_qrLabel->hide();
        m_status->setText("WhatsApp is connected");
        return;
    }
    const int comma = qrDataUrl.indexOf(',');
    if (comma < 0 || comma + 1 >= qrDataUrl.size()) {
        m_qrLabel->hide();
        m_status->setText("QR not available yet; press Refresh / QR again");
        return;
    }
    const QByteArray base64 = qrDataUrl.mid(comma + 1).toLatin1();
    const QByteArray pngBytes = QByteArray::fromBase64(base64);
    if (pngBytes.isEmpty()) {
        m_api->getQrImage();
        return;
    }
    showQrBytes(pngBytes);
}

void LegacyMainWindow::onQrImageReady(const QByteArray &pngBytes) {
    showQrBytes(pngBytes);
}

void LegacyMainWindow::onChatsReady(const QList<Chat> &chats) {
    const QString selectedJid = m_currentJid;
    m_chats->clear();
    QList<Chat>::const_iterator it = chats.constBegin();
    for (; it != chats.constEnd(); ++it) {
        const Chat &chat = *it;
        QString label = chat.name.isEmpty() ? chat.jid : chat.name;
        if (chat.isGroup) label += " (group)";
        if (chat.unreadCount > 0)
            label += " (" + QString::number(chat.unreadCount) + ")";
        QListWidgetItem *item = new QListWidgetItem(label, m_chats);
        item->setData(Qt::UserRole, chat.jid);
        if (chat.jid == selectedJid) {
            item->setSelected(true);
            m_chats->setCurrentItem(item);
        }
    }
    if (chats.isEmpty())
        m_status->setText("No chats returned; check the backend data store");
    else
        m_status->setText(QString::number(chats.size()) + " chats");
}

void LegacyMainWindow::onMessagesReady(const QString &jid,
                                       const QList<Message> &messages) {
    if (jid != m_currentJid) return;
    QString out;
    QList<Message>::const_iterator it = messages.constBegin();
    for (; it != messages.constEnd(); ++it)
        out += messageLine(*it) + "\n";
    m_messages->setPlainText(out);
    m_status->setText(QString::number(messages.size()) + " messages in " + jid);
}

void LegacyMainWindow::onSendDone(bool ok, const QString &message) {
    if (!ok) {
        const QString line = QString("Send failed: %1").arg(message);
        m_status->setText(line);
        m_log->append(line);
        return;
    }
    m_status->setText("Message sent (" + message + ")");
    if (!m_currentJid.isEmpty()) m_api->getMessages(m_currentJid);
}

void LegacyMainWindow::onSyncReady(qint64 nextSince,
                                   const QList<Chat> &chats,
                                   const QList<Message> &messages) {
    Q_UNUSED(messages);
    if (nextSince > m_since) m_since = nextSince;
    onChatsReady(chats);
    if (!m_currentJid.isEmpty()) m_api->getMessages(m_currentJid);
}

void LegacyMainWindow::onError(const QString &message) {
    m_status->setText(message);
    m_log->append(message);
}

void LegacyMainWindow::onLog(const QString &line) {
    m_log->append(line);
    m_status->setText(line);
}

void LegacyMainWindow::onPoll() {
    m_api->sync(m_since, 200);
}
