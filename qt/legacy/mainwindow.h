#pragma once
// Minimal proxy-mode UI for GCCE 4.4.1 / Qt 4.7.4.
//
// The full MainWindow in qt/src uses C++11 throughout and is deliberately not
// part of the Symbian qmake build. This window keeps the useful chat workflow
// while compiling as plain C++98.

#include <QMainWindow>
#include <QtGlobal>
#include <QString>
#include <QByteArray>
#include <QList>

#include "models.h"

class QLabel;
class QLineEdit;
class QPushButton;
class QListWidget;
class QListWidgetItem;
class QTextEdit;
class QTimer;
class LegacyApiClient;

class LegacyMainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit LegacyMainWindow(QWidget *parent = 0);

    void start(const QString &baseUrl, const QString &apiKey);

private slots:
    void onConnect();
    void onRefresh();
    void onChatActivated(QListWidgetItem *item);
    void onSend();
    void onQrReady(const QString &status, const QString &qrDataUrl);
    void onQrImageReady(const QByteArray &pngBytes);
    void onChatsReady(const QList<Chat> &chats);
    void onMessagesReady(const QString &jid, const QList<Message> &messages);
    void onSendDone(bool ok, const QString &message);
    void onSyncReady(qint64 nextSince, const QList<Chat> &chats,
                     const QList<Message> &messages);
    void onError(const QString &message);
    void onLog(const QString &line);
    void onPoll();

private:
    void showQrBytes(const QByteArray &pngBytes);

    LegacyApiClient *m_api;
    QTimer *m_poll;
    QLineEdit *m_urlEdit;
    QLineEdit *m_keyEdit;
    QLineEdit *m_input;
    QPushButton *m_connectButton;
    QPushButton *m_refreshButton;
    QPushButton *m_sendButton;
    QLabel *m_status;
    QLabel *m_qrLabel;
    QListWidget *m_chats;
    QTextEdit *m_messages;
    QTextEdit *m_log;
    QString m_currentJid;
    qint64 m_since;
};
