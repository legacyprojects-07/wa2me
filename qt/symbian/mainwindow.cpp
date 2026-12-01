#include "mainwindow.h"
#include "direct/whatsapp_direct.h"
#include "qt4compat/qrwidget.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFrame>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QResizeEvent>
#include <QStackedWidget>
#include <QTextEdit>
#include <QTextDocument>
#include <QVBoxLayout>

// Qt 4.7's Symbian partial-screen keyboard automatically resizes/translates
// QGraphicsView, but not a plain QWidget window. Keep the actual controls as
// Qt widgets inside a scene so the native keyboard can use that support.
class ResponsiveView : public QGraphicsView {
public:
    explicit ResponsiveView(QWidget *contents, QWidget *parent = 0)
        : QGraphicsView(parent), m_scene(new QGraphicsScene(this)),
          m_proxy(m_scene->addWidget(contents)) {
        setFrameShape(QFrame::NoFrame);
        setAlignment(Qt::AlignLeft | Qt::AlignTop);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        // Qt's Symbian input context uses a scrollable graphics view to
        // resize the view to the native keyboard's available rectangle.
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setScene(m_scene);
    }
protected:
    void resizeEvent(QResizeEvent *event) {
        QGraphicsView::resizeEvent(event);
        const QSize size = viewport()->size();
        m_proxy->resize(size);
        // Keep a too-tall minimum layout scrollable in landscape.
        m_scene->setSceneRect(0, 0, size.width(), qMax(qreal(size.height()), m_proxy->size().height()));
    }
private:
    QGraphicsScene *m_scene;
    QGraphicsProxyWidget *m_proxy;
};

static QPushButton *button(const QString &text, const char *name, QWidget *parent) {
    QPushButton *result = new QPushButton(text, parent);
    result->setObjectName(QLatin1String(name));
    result->setMinimumHeight(38);
    return result;
}

DirectWindow::DirectWindow(QWidget *parent)
    : QMainWindow(parent), m_direct(new WhatsAppDirect(this)),
      m_qrDialog(new QDialog(this)), m_qr(new QrWidget(m_qrDialog)),
      m_status(new QLabel("Not connected")), m_emptyChats(new QLabel),
      m_chatTitle(new QLabel), m_pages(new QStackedWidget),
      m_chatList(new QListWidget), m_jid(new QLineEdit),
      m_input(new QLineEdit), m_view(new QTextEdit), m_log(new QTextEdit) {
    setWindowTitle("SymbiLink Direct");
    resize(360, 640);

    QWidget *surface = new QWidget;
    surface->setObjectName("surface");
    surface->setStyleSheet(
        "QWidget#surface { background: #f2f6f4; color: #172c27; }"
        "QFrame#header { background: #075e54; }"
        "QLabel#brand { color: white; font-size: 23px; font-weight: bold; }"
        "QLabel#subtitle { color: #b5dfd2; font-size: 11px; }"
        "QLabel#section { color: #183b32; font-size: 18px; font-weight: bold; }"
        "QLabel#hint { color: #71847b; font-size: 11px; }"
        "QLabel#status { color: #d4efe7; font-size: 11px; }"
        "QLabel#chatTitle { color: #183b32; font-size: 16px; font-weight: bold; }"
        "QPushButton { background: #ffffff; color: #075e54; border: 1px solid #bdd6cc; border-radius: 7px; padding: 5px 10px; font-weight: bold; }"
        "QPushButton:pressed { background: #d2ebe1; }"
        "QPushButton#primary { background: #087a68; color: white; border: 0; }"
        "QPushButton#primary:pressed { background: #056557; }"
        "QLineEdit { background: white; color: #172c27; border: 1px solid #d0e2da; border-radius: 6px; padding: 6px; }"
        "QListWidget, QTextEdit { background: white; color: #172c27; border: 1px solid #d9e8e1; border-radius: 7px; }"
        "QListWidget::item { padding: 10px; border-bottom: 1px solid #edf3ef; }"
        "QListWidget::item:selected { background: #dbf0e5; color: #075e54; }"
    );
    QVBoxLayout *outer = new QVBoxLayout(surface);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    QFrame *header = new QFrame(surface);
    header->setObjectName("header");
    QVBoxLayout *head = new QVBoxLayout(header);
    head->setContentsMargins(12, 8, 12, 8);
    head->setSpacing(2);
    QHBoxLayout *brandRow = new QHBoxLayout;
    QVBoxLayout *brandText = new QVBoxLayout;
    brandText->setSpacing(0);
    QLabel *brand = new QLabel("SymbiLink", header);
    brand->setObjectName("brand");
    QLabel *subtitle = new QLabel("DIRECT  /  EXPERIMENTAL", header);
    subtitle->setObjectName("subtitle");
    brandText->addWidget(brand);
    brandText->addWidget(subtitle);
    brandRow->addLayout(brandText, 1);
    QPushButton *connectButton = button("Connect", "action", header);
    QPushButton *showQr = button("Link", "action", header);
    QPushButton *logsButton = button("Log", "action", header);
    logsButton->setCheckable(true);
    brandRow->addWidget(connectButton);
    brandRow->addWidget(showQr);
    brandRow->addWidget(logsButton);
    head->addLayout(brandRow);
    m_status->setObjectName("status");
    m_status->setWordWrap(true);
    m_status->setMaximumHeight(30);
    head->addWidget(m_status);
    outer->addWidget(header);

    QWidget *chats = new QWidget;
    QVBoxLayout *chatsLayout = new QVBoxLayout(chats);
    chatsLayout->setContentsMargins(12, 10, 12, 10);
    chatsLayout->setSpacing(7);
    QLabel *section = new QLabel("Conversations", chats);
    section->setObjectName("section");
    chatsLayout->addWidget(section);
    m_emptyChats->setText("Your conversations will appear here.");
    m_emptyChats->setObjectName("hint");
    m_emptyChats->setWordWrap(true);
    chatsLayout->addWidget(m_emptyChats);
    m_chatList->setFocusPolicy(Qt::NoFocus);
    chatsLayout->addWidget(m_chatList, 1);
    QLabel *addressHint = new QLabel("Or open a chat by its JID", chats);
    addressHint->setObjectName("hint");
    chatsLayout->addWidget(addressHint);
    QHBoxLayout *addressRow = new QHBoxLayout;
    m_jid->setPlaceholderText("Chat JID");
    m_jid->setInputMethodHints(Qt::ImhNoPredictiveText | Qt::ImhNoAutoUppercase);
    QPushButton *openButton = button("Open", "primary", chats);
    addressRow->addWidget(m_jid, 1);
    addressRow->addWidget(openButton);
    chatsLayout->addLayout(addressRow);
    m_pages->addWidget(chats);

    QWidget *conversation = new QWidget;
    QVBoxLayout *chatLayout = new QVBoxLayout(conversation);
    chatLayout->setContentsMargins(10, 8, 10, 8);
    chatLayout->setSpacing(6);
    QHBoxLayout *chatTop = new QHBoxLayout;
    QPushButton *backButton = button("Back", "action", conversation);
    m_chatTitle->setObjectName("chatTitle");
    m_chatTitle->setWordWrap(true);
    chatTop->addWidget(backButton);
    chatTop->addWidget(m_chatTitle, 1);
    chatLayout->addLayout(chatTop);
    m_view->setReadOnly(true);
    m_view->setFocusPolicy(Qt::NoFocus);
    chatLayout->addWidget(m_view, 1);
    QHBoxLayout *sendRow = new QHBoxLayout;
    m_input->setPlaceholderText("Write a message");
    QPushButton *sendButton = button("Send", "primary", conversation);
    sendRow->addWidget(m_input, 1);
    sendRow->addWidget(sendButton);
    chatLayout->addLayout(sendRow);
    m_pages->addWidget(conversation);
    outer->addWidget(m_pages, 1);

    // Keep diagnostics accessible without taking space from messages.
    m_log->setReadOnly(true);
    m_log->document()->setMaximumBlockCount(100);
    m_log->setMaximumHeight(70);
    m_log->hide();
    outer->addWidget(m_log);
    connect(logsButton, SIGNAL(toggled(bool)), m_log, SLOT(setVisible(bool)));

    setCentralWidget(new ResponsiveView(surface, this));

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
    connect(showQr, SIGNAL(clicked()), m_direct, SLOT(requestPairingQr()));
    connect(openButton, SIGNAL(clicked()), this, SLOT(openAddress()));
    connect(m_jid, SIGNAL(returnPressed()), this, SLOT(openAddress()));
    connect(backButton, SIGNAL(clicked()), this, SLOT(showChats()));
    connect(sendButton, SIGNAL(clicked()), this, SLOT(onSend()));
    connect(m_input, SIGNAL(returnPressed()), this, SLOT(onSend()));
    connect(m_chatList, SIGNAL(itemClicked(QListWidgetItem*)), this, SLOT(onChatSelected(QListWidgetItem*)));
    connect(m_chatList, SIGNAL(itemActivated(QListWidgetItem*)), this, SLOT(onChatSelected(QListWidgetItem*)));
    connect(m_direct, SIGNAL(connectionUpdate(QString,QString)), this, SLOT(onConnection(QString,QString)));
    connect(m_direct, SIGNAL(qrCode(QString)), this, SLOT(onPairingRef(QString)));
    connect(m_direct, SIGNAL(streamError(QString,QString)), this, SLOT(onStreamError(QString,QString)));
    connect(m_direct, SIGNAL(chatUpdated(Chat)), this, SLOT(onChat(Chat)));
    connect(m_direct, SIGNAL(messageAdded(Message)), this, SLOT(onMessage(Message)));
    connect(m_direct, SIGNAL(sendResult(QString,bool,QString)), this, SLOT(onSendResult(QString,bool,QString)));
    connect(m_direct, SIGNAL(logLine(QString)), this, SLOT(onLog(QString)));
}

void DirectWindow::start(const QString &credentialsPath) {
    if (!credentialsPath.isEmpty()) {
        m_direct->setCredentialsPath(credentialsPath);
    } else {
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
    m_status->setText(reason.isEmpty() ? state : state + ": " + reason);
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
    m_emptyChats->setVisible(false);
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
    if (m_currentJid == message.chatJid) renderMessages();
}
void DirectWindow::openChat(const QString &jid, const QString &name) {
    if (jid.isEmpty()) return;
    if (jid != m_currentJid) {
        if (!m_currentJid.isEmpty()) m_drafts.insert(m_currentJid, m_input->text());
        m_currentJid = jid;
        m_input->setText(m_drafts.value(jid));
    }
    m_chatTitle->setText(name.isEmpty() ? jid : name);
    m_pages->setCurrentIndex(1);
    renderMessages();
}
void DirectWindow::onChatSelected(QListWidgetItem *item) {
    if (item) openChat(item->data(Qt::UserRole).toString(), item->text());
}
void DirectWindow::openAddress() {
    const QString jid = m_jid->text().trimmed();
    if (jid.isEmpty()) { m_status->setText("Enter a chat JID first"); return; }
    m_jid->clearFocus();
    openChat(jid, jid);
}
void DirectWindow::showChats() {
    m_input->clearFocus();
    m_pages->setCurrentIndex(0);
}
void DirectWindow::renderMessages() {
    m_view->clear();
    const QList<Message> messages = m_messages.value(m_currentJid);
    if (messages.isEmpty()) {
        m_view->setHtml("<p style='color:#84968c'>No messages in this conversation yet.</p>");
        return;
    }
    for (int i = 0; i < messages.size(); ++i) {
        const Message &message = messages.at(i);
        QString sender = message.fromMe ? QString("You") : message.senderName;
        if (sender.isEmpty()) sender = message.senderJid;
        QString text = message.text;
        if (text.isEmpty() && message.hasMedia) text = "[media]";
        m_view->setAlignment(message.fromMe ? Qt::AlignRight : Qt::AlignLeft);
        m_view->append("<p><b><font color='#087a68'>" + htmlEscaped(sender) +
                       "</font></b><br>" + htmlEscaped(text) + "</p>");
    }
}
void DirectWindow::onSend() {
    const QString text = m_input->text().trimmed();
    if (m_currentJid.isEmpty() || text.isEmpty()) {
        m_status->setText("Enter a chat JID and a message.");
        return;
    }
    m_direct->sendText(m_currentJid, text);
    m_input->clear();
}
void DirectWindow::onSendResult(const QString &id, bool ok, const QString &error) {
    Q_UNUSED(id)
    m_status->setText(ok ? QString("Queued (delivery not confirmed)") : QString("Send failed: ") + error);
}
void DirectWindow::onLog(const QString &line) { m_log->append(htmlEscaped(line)); }
