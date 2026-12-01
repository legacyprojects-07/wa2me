#pragma once
#include <QWidget>
#include <QByteArray>

// Draws a pairing code with a four-module quiet zone and integer-sized pixels.
// The payload contains pairing secrets: never log it or write it to disk.
class QrWidget : public QWidget {
    Q_OBJECT
public:
    explicit QrWidget(QWidget *parent = 0);
public slots:
    void setPayload(const QString &text);
    void clear();
protected:
    void paintEvent(QPaintEvent *event);
private:
    QByteArray m_code;
};
