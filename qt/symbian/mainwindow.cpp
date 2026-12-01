#include "mainwindow.h"
#include "direct/whatsapp_direct.h"
#include "qt4compat/qrwidget.h"
#include <QDialog>
#include <QDesktopServices>
#include <QDir>

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTextEdit>
#include <QVBoxLayout>

DirectWindow::DirectWindow(QWidget *parent)
    : QMainWindow(parent), m_direct(new WhatsAppDirect(this)),
      m_qrDialog(new QDialog(this)), m_qr(new QrWidget(m_qrDialog)),
      m_status(new QLabel("Not connected", this)),
      m_chatList(new QListWidget(this)), m_jid(new QLineEdit(this)),
      m_input(new QLineEdit(this)), m_view(new QTextEdit(this)),
      m_log(new QTextEdit(this)) {
    setWindowTitle("OpenKnot Direct (experimental)");
    resize(360, 640);
    m_status->setWordWrap(true);
    m_chatList->setMaximumHeight(140);
    m_jid->setPlaceholderText("Chat JID");
    m_input->setPlaceholderText("Message");
    m_view->setReadOnly(true);
    m_log->setReadOnly(true);
    m_log->setMaximumHeight(80);
    QWidget *central = new QWidget(this);
    QVBoxLayout *layout = new QVBoxLayout(central);
    QPushButton *connectButton = new QPushButton("Connect", central);
    layout->addWidget(connectButton);
    QPushButton *showQr = new QPushButton("Show pairing code", central);
    layout->addWidget(showQr);
    connect(showQr, SIGNAL(clicked()), m_direct, SLOT(requestPairingQr()));
    layout->addWidget(m_status);
    layout->addWidget(m_chatList);
    layout->addWidget(m_jid);
    layout->addWidget(m_view, 1);
    QHBoxLayout *sendRow = new QHBoxLayout();
    QPushButton *sendButton = new QPushButton("Send", central);
    sendRow->addWidget(m_input, 1);
    sendRow->addWidget(sendButton);
    layout->addLayout(sendRow);
    layout->addWidget(m_log);
    setCentralWidget(central);

    m_qrDialog->setWindowTitle("Link device");
    QVBoxLayout *qrLayout = new QVBoxLayout(m_qrDialog);
    QLabel *qrInfo = new QLabel("Scan with WhatsApp Linked devices", m_qrDialog);
    qrInfo->setWordWrap(true);
    qrLayout->addWidget(qrInfo);
    qrLayout->addWidget(m_qr, 1);
    QPushButton *qrClose = new QPushButton("Close", m_qrDialog);
    qrLayout->addWidget(qrClose);
    connect(qrClose, SIGNAL(clicked()), m_qrDialog, SLOT(close()));
    connect(m_direct, SIGNAL(paired(QString)), this, SLOT(onPaired(QString)));
    connect(connectButton, SIGNAL(clicked()), this, SLOT(connectDirect()));
    connect(sendButton, SIGNAL(clicked()), this, SLOT(onSend()));
    connect(m_input, SIGNAL(returnPressed()), this, SLOT(onSend()));
    connect(m_chatList, SIGNAL(itemClicked(QListWidgetItem*)),
            this, SLOT(onChatSelected(QListWidgetItem*)));
    connect(m_chatList, SIGNAL(itemActivated(QListWidgetItem*)),
            this, SLOT(onChatSelected(QListWidgetItem*)));
    connect(m_direct, SIGNAL(connectionUpdate(QString,QString)),
            this, SLOT(onConnection(QString,QString)));
    connect(m_direct, SIGNAL(qrCode(QString)), this, SLOT(onPairingRef(QString)));
    connect(m_direct, SIGNAL(streamError(QString,QString)), this, SLOT(onStreamError(QString,QString)));
    connect(m_direct, SIGNAL(chatUpdated(Chat)), this, SLOT(onChat(Chat)));
    connect(m_direct, SIGNAL(messageAdded(Message)), this, SLOT(onMessage(Message)));
    connect(m_direct, SIGNAL(sendResult(QString,bool,QString)),
            this, SLOT(onSendResult(QString,bool,QString)));
    connect(m_direct, SIGNAL(logLine(QString)), this, SLOT(onLog(QString)));
}

void DirectWindow::start(const QString &credentialsPath) {
    if (!credentialsPath.isEmpty()) {
        m_direct->setCredentialsPath(credentialsPath);
    }
    else {
        // Qt 4 maps DataLocation to this application's platform-private path on
        // Symbian; QDir::homePath() there is the phone-memory root, not private.
        const QString data = QDesktopServices::storageLocation(QDesktopServices::DataLocation);
        if (data.isEmpty() || !QDir::isAbsolutePath(data)) {
            m_status->setText("Cannot find private credentials directory");
            return;
        }
        m_direct->setCredentialsPath(QDir(data).filePath("credentials.json"));
    }
    connectDirect();
}
void DirectWindow::connectDirect() { m_direct->connectToWhatsApp(); }
void DirectWindow::onConnection(const QString &state, const QString &reason) {
    m_status->setText(state + ": " + reason);
    if (state == "close" || state == "error") { m_qr->clear(); m_qrDialog->hide(); }
}
void DirectWindow::onStreamError(const QString &code, const QString &reason) {
    const QString error = code + ": " + reason;
    m_status->setText(error);
    onLog(error);
}
void DirectWindow::onPairingRef(const QString &ref) {
    m_qr->setPayload(ref);
    m_status->setText("Scan the code with WhatsApp Linked devices");
    m_qrDialog->showMaximized();
}
void DirectWindow::onPaired(const QString &jid) {
    m_qr->clear(); m_qrDialog->hide();
    m_status->setText("Paired: " + jid);
}
void DirectWindow::onChat(const Chat &chat) {
    if (chat.jid.isEmpty()) return;
    QListWidgetItem *item = m_items.value(chat.jid, 0);
    if (!item) {
        item = new QListWidgetItem(m_chatList);
        item->setData(Qt::UserRole, chat.jid);
        m_items.insert(chat.jid, item);
    }
    item->setText(chat.name.isEmpty() ? chat.jid : chat.name);
}
void DirectWindow::onMessage(const Message &message) {
    if (message.chatJid.isEmpty()) return;
    QList<Message> &list = m_messages[message.chatJid];
    for (int i = 0; i < list.size(); ++i)
        if (!message.id.isEmpty() && list.at(i).id == message.id) return;
    list.append(message);
    if (!m_items.contains(message.chatJid)) {
        Chat chat;
        chat.jid = message.chatJid;
        chat.name = message.senderName;
        onChat(chat);
    }
    if (m_jid->text().trimmed() == message.chatJid) renderMessages();
}
void DirectWindow::onChatSelected(QListWidgetItem *item) {
    if (!item) return;
    m_jid->setText(item->data(Qt::UserRole).toString());
    renderMessages();
}
void DirectWindow::renderMessages() {
    m_view->clear();
    const QList<Message> messages = m_messages.value(m_jid->text().trimmed());
    for (int i = 0; i < messages.size(); ++i) {
        const Message &message = messages.at(i);
        QString sender = message.fromMe ? QString("me") : message.senderName;
        if (sender.isEmpty()) sender = message.senderJid;
        QString text = message.text;
        if (text.isEmpty() && message.hasMedia) text = "[media]";
        m_view->append(htmlEscaped(sender) + ": " + htmlEscaped(text));
    }
}
void DirectWindow::onSend() {
    const QString jid = m_jid->text().trimmed();
    const QString text = m_input->text().trimmed();
    if (jid.isEmpty() || text.isEmpty()) {
        m_status->setText("Enter a chat JID and a message.");
        return;
    }
    m_direct->sendText(jid, text);
    m_input->clear();
}
void DirectWindow::onSendResult(const QString &id, bool ok, const QString &error) {
    Q_UNUSED(id)
    m_status->setText(ok ? QString("Queued (delivery not confirmed)") : QString("Send failed: ") + error);
}
void DirectWindow::onLog(const QString &line) { m_log->append(htmlEscaped(line)); }
