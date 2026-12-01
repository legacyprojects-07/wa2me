#include "qrwidget.h"
#include "../third_party/qrcodegen/qrcodegen.h"
#include <QPainter>
#include <QString>

QrWidget::QrWidget(QWidget *parent) : QWidget(parent) {
    setMinimumSize(120, 120);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}
void QrWidget::setPayload(const QString &text) {
    const QByteArray utf8 = text.toUtf8();
    m_code.clear();
    if (!utf8.isEmpty() && !utf8.contains('\0')) {
        QByteArray temp(qrcodegen_BUFFER_LEN_MAX, char(0));
        QByteArray code(qrcodegen_BUFFER_LEN_MAX, char(0));
        if (qrcodegen_encodeText(utf8.constData(), reinterpret_cast<uint8_t *>(temp.data()),
                reinterpret_cast<uint8_t *>(code.data()), qrcodegen_Ecc_LOW,
                qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX, qrcodegen_Mask_AUTO, true))
            m_code = code;
    }
    update();
}
void QrWidget::clear() { m_code.clear(); update(); }
void QrWidget::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event)
    QPainter painter(this);
    painter.fillRect(rect(), Qt::white);
    if (m_code.isEmpty()) {
        painter.setPen(Qt::black);
        painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, "Waiting for pairing code");
        return;
    }
    const uint8_t *code = reinterpret_cast<const uint8_t *>(m_code.constData());
    const int count = qrcodegen_getSize(code);
    const int scale = qMin(width(), height()) / (count + 8);
    if (scale < 1) {
        painter.setPen(Qt::black);
        painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap, "Screen too small to show pairing code");
        return;
    }
    const int left = (width() - count * scale) / 2;
    const int top = (height() - count * scale) / 2;
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    for (int y = 0; y < count; ++y)
        for (int x = 0; x < count; ++x)
            if (qrcodegen_getModule(code, x, y))
                painter.drawRect(left + x * scale, top + y * scale, scale, scale);
}
