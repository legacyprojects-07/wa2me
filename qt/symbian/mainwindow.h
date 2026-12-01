#pragma once
// Direct-only, C++98 Qt UI. No Node/API proxy dependency.
#include <QMainWindow>
#include <QHash>
#include <QList>
#include <QString>
#include "models.h"

class QLabel;
class QDialog;
class QrWidget;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QTextEdit;
class QStackedWidget;
class WhatsAppDirect;

class DirectWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit DirectWindow(QWidget *parent = 0);
    void start(const QString &credentialsPath);

private slots:
    void connectDirect();
    void onConnection(const QString &state, const QString &reason);
    void onStreamError(const QString &code, const QString &reason);
    void onPairingRef(const QString &ref);
    void onPaired(const QString &jid);
    void onChat(const Chat &chat);
    void onMessage(const Message &message);
    void onChatSelected(QListWidgetItem *item);
    void openAddress();
    void showChats();
    void onSend();
    void onSendResult(const QString &id, bool ok, const QString &error);
    void onLog(const QString &line);

private:
    void openChat(const QString &jid, const QString &name);
    void renderMessages();
    WhatsAppDirect *m_direct;
    QDialog *m_qrDialog;
    QrWidget *m_qr;
    QLabel *m_status;
    QLabel *m_emptyChats;
    QLabel *m_chatTitle;
    QStackedWidget *m_pages;
    QListWidget *m_chatList;
    QLineEdit *m_jid;
    QLineEdit *m_input;
    QTextEdit *m_view;
    QTextEdit *m_log;
    QString m_currentJid;
    QHash<QString, QListWidgetItem *> m_items;
    QHash<QString, QList<Message> > m_messages;
    QHash<QString, QString> m_drafts;
};
