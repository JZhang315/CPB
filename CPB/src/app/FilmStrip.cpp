#include "FilmStrip.h"
#include "Theme.h"

#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>

using cpb::PicturePreview;

FilmStrip::FilmStrip(QWidget* parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setMouseTracking(true);
    viewport()->setCursor(Qt::PointingHandCursor);
    horizontalScrollBar()->setSingleStep(kCellW / 2);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize FilmStrip::sizeHint() const {
    return QSize(600, kPad + kImgH + 4 + 18 + kPad + horizontalScrollBar()->sizeHint().height());
}
QSize FilmStrip::minimumSizeHint() const { return QSize(200, sizeHint().height()); }

void FilmStrip::setPictures(const Pictures& pics, std::shared_ptr<cpb::ThumbStore> store, bool follow) {
    QScrollBar* sb = horizontalScrollBar();
    const bool atEnd = sb->value() >= sb->maximum() - kCellW / 2;
    // a new analysis (fewer pictures, same or earlier first serial): serial-keyed cache / selection are stale
    if (pics.empty() || store != m_store ||
        (pics.size() < m_pics.size() && !m_pics.empty() && pics.front()->serial <= m_pics.front()->serial)) {
        m_cache.clear();
        m_selected = -1;
        m_hover = -1;
    }
    m_pics = pics;
    m_store = std::move(store);
    updateScroll();
    if (follow && atEnd && m_selected < 0) sb->setValue(sb->maximum());
    viewport()->update();
}

const PicturePreview* FilmStrip::picture(qint64 serial) const {
    int i = indexOf(serial);
    return i >= 0 ? m_pics[size_t(i)].get() : nullptr;
}

std::shared_ptr<const PicturePreview> FilmStrip::thumbnail(qint64 serial) const {
    return m_store ? m_store->get(serial) : nullptr;
}

int FilmStrip::indexOf(qint64 serial) const {
    // display order: serials are nearly sorted (reordering is local), search from the closest guess
    for (size_t i = 0; i < m_pics.size(); ++i)
        if (m_pics[i]->serial == serial) return int(i);
    return -1;
}

void FilmStrip::selectSerial(qint64 serial, bool ensure) {
    m_selected = serial;
    if (ensure) {
        int i = indexOf(serial);
        if (i >= 0) ensureVisible(i);
    }
    viewport()->update();
}

void FilmStrip::updateScroll() {
    QScrollBar* sb = horizontalScrollBar();
    sb->setPageStep(viewport()->width());
    sb->setRange(0, std::max(0, int(m_pics.size()) * kCellW + kPad - viewport()->width()));
}

void FilmStrip::ensureVisible(int i) {
    QScrollBar* sb = horizontalScrollBar();
    const int x0 = kPad + i * kCellW, x1 = x0 + kImgW;
    if (x0 < sb->value()) sb->setValue(x0 - kPad);
    else if (x1 > sb->value() + viewport()->width()) sb->setValue(x1 - viewport()->width() + kPad);
}

QRect FilmStrip::cellRect(int i) const {
    return QRect(kPad + i * kCellW - horizontalScrollBar()->value(), kPad, kImgW, kImgH + 4 + 18);
}

int FilmStrip::indexAt(const QPoint& p) const {
    const int x = p.x() + horizontalScrollBar()->value() - kPad;
    if (x < 0) return -1;
    const int i = x / kCellW;
    if (i >= int(m_pics.size()) || x - i * kCellW > kImgW) return -1;
    return i;
}

const QPixmap* FilmStrip::pixmapFor(const PicturePreview& p) {
    if (QPixmap* c = m_cache.object(p.serial)) return c;
    const auto t = thumbnail(p.serial);
    if (!t || t->rgb.empty() || t->width <= 0) return nullptr;
    QImage img(t->rgb.data(), t->width, t->height, t->width * 3, QImage::Format_RGB888);
    auto* pm = new QPixmap(QPixmap::fromImage(img)); // fromImage copies: independent of the snapshot
    m_cache.insert(p.serial, pm);
    return pm;
}

void FilmStrip::paintEvent(QPaintEvent*) {
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(0x0f, 0x11, 0x15));
    if (m_pics.empty()) {
        p.setPen(theme::textMuted);
        p.drawText(viewport()->rect(), Qt::AlignCenter, "Decoded pictures appear here");
        return;
    }
    const int first = std::max(0, (horizontalScrollBar()->value() - kPad) / kCellW);
    const int last = std::min(int(m_pics.size()) - 1, (horizontalScrollBar()->value() + viewport()->width()) / kCellW);
    QFont small = font();
    small.setPointSizeF(std::max(7.5, small.pointSizeF() * 0.9));
    p.setFont(small);
    for (int i = first; i <= last; ++i) {
        const PicturePreview& pc = *m_pics[size_t(i)];
        const QRect cell = cellRect(i);
        const QRect img(cell.left(), cell.top(), kImgW, kImgH);
        p.fillRect(img, QColor(0x1b, 0x1e, 0x25));
        if (const QPixmap* pm = pixmapFor(pc)) {
            QSize s = pm->size().scaled(img.size(), Qt::KeepAspectRatio);
            QRect r(QPoint(0, 0), s);
            r.moveCenter(img.center());
            p.drawPixmap(r, *pm);
        } else { // thinned out to bound memory: type letter, the exact picture opens on click
            p.setPen(theme::textMuted);
            p.drawText(img, Qt::AlignCenter, QString("%1\nclick to decode").arg(QChar(pc.picType)));
        }
        // picture type bar
        p.fillRect(QRect(img.left(), img.bottom() + 1, img.width(), 3), theme::frameColor(pc.picType));
        const bool sel = pc.serial == m_selected;
        if (pc.corrupt) {
            p.setPen(QPen(theme::red, 2));
            p.drawRect(img.adjusted(1, 1, -1, -1));
        }
        if (sel) {
            p.setPen(QPen(Qt::white, 2));
            p.drawRect(QRect(img.left() - 2, img.top() - 2, img.width() + 3, img.height() + 7));
        } else if (i == m_hover) {
            p.setPen(QPen(QColor(255, 255, 255, 90), 1));
            p.drawRect(img.adjusted(0, 0, -1, 3));
        }
        p.setPen(sel ? Qt::white : (pc.picType == 'I' ? theme::textPrimary : theme::textSecondary));
        p.drawText(QRect(img.left(), img.bottom() + 5, img.width(), 18), Qt::AlignCenter,
                   QString("#%1  %2  %3 s").arg(pc.serial).arg(QChar(pc.picType)).arg(pc.ptsSec, 0, 'f', 2));
    }
}

void FilmStrip::resizeEvent(QResizeEvent* e) {
    QAbstractScrollArea::resizeEvent(e);
    updateScroll();
}

void FilmStrip::activate(int i) {
    if (i < 0 || i >= int(m_pics.size())) return;
    m_selected = m_pics[size_t(i)]->serial;
    ensureVisible(i);
    viewport()->update();
    emit pictureClicked(m_selected);
}

void FilmStrip::mousePressEvent(QMouseEvent* e) {
    setFocus();
    if (e->button() == Qt::LeftButton) activate(indexAt(e->position().toPoint()));
}

void FilmStrip::mouseMoveEvent(QMouseEvent* e) {
    int i = indexAt(e->position().toPoint());
    if (i != m_hover) {
        m_hover = i;
        viewport()->update();
    }
}

void FilmStrip::leaveEvent(QEvent*) {
    m_hover = -1;
    viewport()->update();
}

void FilmStrip::wheelEvent(QWheelEvent* e) {
    // vertical wheel scrolls the strip horizontally
    const QPoint d = e->angleDelta();
    const int delta = std::abs(d.x()) > std::abs(d.y()) ? d.x() : d.y();
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta * kCellW / 120);
    e->accept();
}

void FilmStrip::keyPressEvent(QKeyEvent* e) {
    int i = indexOf(m_selected);
    switch (e->key()) {
    case Qt::Key_Left: activate(i < 0 ? 0 : std::max(0, i - 1)); break;
    case Qt::Key_Right: activate(i < 0 ? 0 : std::min(int(m_pics.size()) - 1, i + 1)); break;
    case Qt::Key_Home: activate(0); break;
    case Qt::Key_End: activate(int(m_pics.size()) - 1); break;
    case Qt::Key_PageUp: activate(std::max(0, i - viewport()->width() / kCellW)); break;
    case Qt::Key_PageDown: activate(std::min(int(m_pics.size()) - 1, i + viewport()->width() / kCellW)); break;
    default: QAbstractScrollArea::keyPressEvent(e); return;
    }
    e->accept();
}

bool FilmStrip::viewportEvent(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        int i = indexAt(he->pos());
        if (i >= 0) {
            const PicturePreview& pc = *m_pics[size_t(i)];
            QToolTip::showText(he->globalPos(),
                               QString("AU #%1  ·  %2 picture\nPTS %3 s\nluma %4..%5 (avg %6)%7\nclick: show the decoded picture")
                                   .arg(pc.serial).arg(QChar(pc.picType)).arg(pc.ptsSec, 0, 'f', 3)
                                   .arg(pc.yMin).arg(pc.yMax).arg(pc.yAvg, 0, 'f', 1)
                                   .arg(pc.corrupt ? "\nDECODE ERROR" : ""),
                               viewport());
        } else {
            QToolTip::hideText();
        }
        return true;
    }
    return QAbstractScrollArea::viewportEvent(e);
}
