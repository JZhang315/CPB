#include "GopStrip.h"
#include "Theme.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>
#include <cmath>

GopStrip::GopStrip(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
}

void GopStrip::setPictures(const QVector<Pic>& pics) {
    m_pics = pics;
    m_hover = -1;
    update();
}

void GopStrip::setSelected(qint64 serial) {
    if (m_selected == serial) return;
    m_selected = serial;
    update();
}

QRectF GopStrip::barsRect() const { return QRectF(rect()).adjusted(8, 18, -8, -22); }

int GopStrip::indexAt(const QPointF& p) const {
    if (m_pics.isEmpty()) return -1;
    QRectF r = barsRect();
    if (p.x() < r.left() || p.x() > r.right()) return -1;
    int i = int((p.x() - r.left()) / (r.width() / m_pics.size()));
    return std::clamp(i, 0, int(m_pics.size()) - 1);
}

void GopStrip::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), theme::cardBg);
    if (m_pics.isEmpty()) {
        p.setPen(theme::textMuted);
        p.drawText(rect(), Qt::AlignCenter, m_placeholder);
        return;
    }
    const QRectF r = barsRect();
    const int n = int(m_pics.size());
    const double cell = r.width() / n;
    const double gap = cell >= 6 ? std::min(3.0, cell * 0.18) : 0;
    double maxBits = 1;
    for (const Pic& pc : m_pics) maxBits = std::max(maxBits, pc.bits);

    // baseline
    p.setPen(QPen(theme::gridLine, 1));
    p.drawLine(QPointF(r.left(), r.bottom() + 0.5), QPointF(r.right(), r.bottom() + 0.5));

    QFont small = font();
    small.setPointSizeF(std::max(7.0, small.pointSizeF() * 0.82));
    p.setFont(small);
    const int labelEvery = cell >= 18 ? 1 : cell >= 9 ? 2 : cell >= 4 ? 5 : 10;

    for (int i = 0; i < n; ++i) {
        const Pic& pc = m_pics[i];
        const double x0 = r.left() + i * cell + gap / 2;
        const double w = std::max(1.0, cell - gap);
        const double h = std::max(2.0, (r.height() - 4) * pc.bits / maxBits);
        QRectF bar(x0, r.bottom() - h, w, h);
        QColor c = theme::frameColor(pc.type);
        const bool sel = pc.serial == m_selected;
        if (!sel && m_selected >= 0) c.setAlpha(i == m_hover ? 230 : 170);
        p.fillRect(bar, c);
        if (pc.irap) { // IRAP: outlined
            p.setPen(QPen(QColor(255, 255, 255, 120), 1));
            p.drawRect(bar.adjusted(0.5, 0.5, -0.5, -0.5));
        }
        if (pc.status == 1 || pc.status == 2) { // underflow / overflow dot
            p.setPen(Qt::NoPen);
            p.setBrush(pc.status == 1 ? theme::red : theme::orange);
            p.drawEllipse(QPointF(x0 + w / 2, bar.top() - 6), 3.5, 3.5);
            p.setBrush(Qt::NoBrush);
        }
        if (sel) {
            p.setPen(QPen(Qt::white, 2));
            p.drawRect(QRectF(x0 - 2, r.top() - 4, w + 4, r.height() + 6));
        }
        if (i % labelEvery == 0 || sel) {
            p.setPen(sel ? Qt::white : theme::textSecondary);
            // wide cells: picture type; narrow cells: position in the GOP every few pictures
            const QString t = (cell >= 18 || sel) ? QString(QChar(pc.type)) : QString::number(i);
            p.drawText(QRectF(x0 - 12, r.bottom() + 3, w + 24, 16), Qt::AlignHCenter | Qt::AlignTop, t);
        }
    }
    // header: position + selected picture
    p.setPen(theme::textMuted);
    int selPos = -1;
    for (int i = 0; i < n; ++i)
        if (m_pics[i].serial == m_selected) selPos = i;
    QString head = QString("%1 pictures (decode order)").arg(n);
    if (selPos >= 0)
        head += QString("   ·   selected: %1 of %2  -  AU #%3 %4, %5 kbit")
                    .arg(selPos + 1)
                    .arg(n)
                    .arg(m_pics[selPos].serial)
                    .arg(QChar(m_pics[selPos].type))
                    .arg(m_pics[selPos].bits / 1000, 0, 'f', 1);
    p.drawText(QRectF(8, 0, width() - 16, 16), Qt::AlignLeft | Qt::AlignVCenter, head);
    p.drawText(QRectF(8, 0, width() - 16, 16), Qt::AlignRight | Qt::AlignVCenter,
               QStringLiteral("← → picture   ↑ ↓ GOP"));
}

void GopStrip::mousePressEvent(QMouseEvent* e) {
    setFocus();
    int i = indexAt(e->position());
    if (i >= 0) emit pictureClicked(m_pics[i].serial);
}

void GopStrip::mouseMoveEvent(QMouseEvent* e) {
    int i = indexAt(e->position());
    if (i != m_hover) {
        m_hover = i;
        update();
    }
    if (i < 0) {
        QToolTip::hideText();
        return;
    }
    const Pic& pc = m_pics[i];
    static const char* st[] = {"OK", "UNDERFLOW", "OVERFLOW", "not evaluated"};
    QString tip = QString("AU #%1  %2%3\n%4 kbit\nPTS %5 s")
                      .arg(pc.serial)
                      .arg(QChar(pc.type))
                      .arg(pc.irap ? "  (IRAP)" : "")
                      .arg(pc.bits / 1000, 0, 'f', 1)
                      .arg(pc.pts, 0, 'f', 3);
    if (pc.fullFrac >= 0) tip += QString("\nCPB before removal %1%").arg(pc.fullFrac * 100, 0, 'f', 1);
    tip += QString("\nCPB: ") + st[std::clamp(pc.status, 0, 3)];
    QToolTip::showText(e->globalPosition().toPoint(), tip, this);
}

void GopStrip::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void GopStrip::keyPressEvent(QKeyEvent* e) {
    switch (e->key()) {
    case Qt::Key_Left: emit stepPicture(-1); break;
    case Qt::Key_Right: emit stepPicture(1); break;
    case Qt::Key_Up:
    case Qt::Key_PageUp: emit stepGop(-1); break;
    case Qt::Key_Down:
    case Qt::Key_PageDown: emit stepGop(1); break;
    case Qt::Key_Home: if (!m_pics.isEmpty()) emit pictureClicked(m_pics.front().serial); break;
    case Qt::Key_End: if (!m_pics.isEmpty()) emit pictureClicked(m_pics.back().serial); break;
    default: QWidget::keyPressEvent(e); return;
    }
    e->accept();
}
