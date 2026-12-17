#include "widgets/HexViewWidget.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QToolTip>
#include <algorithm>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui {

namespace {
constexpr int kPad = 6;
constexpr int kGroupGap = 8;  // extra gap after 8 bytes
}  // namespace

HexViewWidget::HexViewWidget(QWidget* parent) : QAbstractScrollArea(parent) {
  QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  setFont(mono);
  viewport()->setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  updateMetrics();
  connect(verticalScrollBar(), &QScrollBar::valueChanged, viewport(), QOverload<>::of(&QWidget::update));
  connect(horizontalScrollBar(), &QScrollBar::valueChanged, viewport(), QOverload<>::of(&QWidget::update));
}

void HexViewWidget::setData(const QByteArray& data) {
  data_ = data;
  selStart_ = -1;
  selLen_ = 0;
  updateMetrics();
  updateScrollBars();
  viewport()->update();
}

void HexViewWidget::setBaseOffset(qint64 offset) {
  base_ = offset;
  updateMetrics();
  updateScrollBars();
  viewport()->update();
}

void HexViewWidget::setBytesPerLine(int n) {
  bpl_ = qBound(1, n, 64);
  updateMetrics();
  updateScrollBars();
  viewport()->update();
}

void HexViewWidget::setHighlights(const QVector<Highlight>& highlights) {
  highlights_ = highlights;
  viewport()->update();
}

void HexViewWidget::addHighlight(const Highlight& h) {
  highlights_.append(h);
  viewport()->update();
}

void HexViewWidget::addHighlight(qint64 offset, qint64 length, const QColor& color, const QString& tooltip) {
  Highlight h;
  h.offset = offset;
  h.length = length;
  h.color = color;
  h.tooltip = tooltip;
  addHighlight(h);
}

void HexViewWidget::clearHighlights() {
  highlights_.clear();
  viewport()->update();
}

void HexViewWidget::setSelection(qint64 offset, qint64 length) {
  const qint64 size = data_.size();
  if (offset < 0 || offset >= size || length <= 0) {
    clearSelection();
    return;
  }
  length = qMin(length, size - offset);
  if (selStart_ == offset && selLen_ == length) return;
  selStart_ = offset;
  selLen_ = length;
  viewport()->update();
  Q_EMIT selectionChanged(selStart_, selLen_);
}

void HexViewWidget::clearSelection() {
  if (selStart_ < 0) return;
  selStart_ = -1;
  selLen_ = 0;
  viewport()->update();
  Q_EMIT selectionChanged(-1, 0);
}

QByteArray HexViewWidget::selectedBytes() const {
  if (selStart_ < 0 || selLen_ <= 0) return QByteArray();
  return data_.mid(int(selStart_), int(selLen_));
}

void HexViewWidget::scrollToOffset(qint64 offset) {
  if (offset < 0 || bpl_ <= 0) return;
  verticalScrollBar()->setValue(int(offset / bpl_));
}

QSize HexViewWidget::sizeHint() const { return QSize(contentW_ + 2 * kPad + 20, lineH_ * 16 + 20); }

void HexViewWidget::copySelectionAsHex() {
  const QByteArray b = selectedBytes().isEmpty() ? data_ : selectedBytes();
  QString out;
  for (int i = 0; i < b.size(); ++i) {
    if (i > 0) out += (i % bpl_ == 0) ? QLatin1Char('\n') : QLatin1Char(' ');
    out += QStringLiteral("%1").arg(uint(uchar(b[i])), 2, 16, QLatin1Char('0')).toUpper();
  }
  QApplication::clipboard()->setText(out);
}

void HexViewWidget::copySelectionAsText() {
  const QByteArray b = selectedBytes().isEmpty() ? data_ : selectedBytes();
  QString out;
  for (char c : b) out += (c >= 0x20 && c < 0x7f) ? QLatin1Char(c) : QLatin1Char('.');
  QApplication::clipboard()->setText(out);
}

// ---------------------------------------------------------------------------------------------- metrics

int HexViewWidget::offsetDigits() const {
  const qint64 maxOff = base_ + qMax<qint64>(0, qint64(data_.size()) - 1);
  int digits = 8;
  while (digits < 16 && (qint64(1) << (4 * digits)) <= maxOff) digits += 2;
  return digits;
}

void HexViewWidget::updateMetrics() {
  const QFontMetrics fm(font());
  charW_ = fm.horizontalAdvance(QLatin1Char('0'));
  lineH_ = fm.height() + 2;
  ascent_ = fm.ascent() + 1;
  offsetColW_ = charW_ * offsetDigits() + kPad;
  hexColX_ = kPad + offsetColW_ + kPad;
  const int hexW = bpl_ * 3 * charW_ + ((bpl_ - 1) / 8) * kGroupGap;
  asciiColX_ = hexColX_ + hexW + 2 * kPad;
  contentW_ = asciiColX_ + bpl_ * charW_ + kPad;
}

qint64 HexViewWidget::lineCount() const { return data_.isEmpty() ? 0 : (qint64(data_.size()) + bpl_ - 1) / bpl_; }

void HexViewWidget::updateScrollBars() {
  const qint64 lines = lineCount();
  const int visibleLines = qMax(1, viewport()->height() / lineH_);
  verticalScrollBar()->setRange(0, int(qMax<qint64>(0, lines - visibleLines)));
  verticalScrollBar()->setPageStep(visibleLines);
  verticalScrollBar()->setSingleStep(1);
  horizontalScrollBar()->setRange(0, qMax(0, contentW_ - viewport()->width()));
  horizontalScrollBar()->setPageStep(viewport()->width());
}

int HexViewWidget::xOfHex(int b) const { return hexColX_ + b * 3 * charW_ + (b / 8) * kGroupGap; }

int HexViewWidget::xOfAscii(int b) const { return asciiColX_ + b * charW_; }

qint64 HexViewWidget::offsetAt(const QPoint& pos, bool* inAscii) const {
  const int x = pos.x() + horizontalScrollBar()->value();
  const qint64 line = verticalScrollBar()->value() + pos.y() / lineH_;
  if (line < 0 || line >= lineCount()) return -1;
  int b = -1;
  if (x >= hexColX_ && x < asciiColX_ - kPad) {
    for (int i = 0; i < bpl_; ++i) {
      if (x >= xOfHex(i) && x < xOfHex(i) + 3 * charW_) {
        b = i;
        break;
      }
    }
    if (inAscii) *inAscii = false;
  } else if (x >= asciiColX_ && x < asciiColX_ + bpl_ * charW_) {
    b = (x - asciiColX_) / charW_;
    if (inAscii) *inAscii = true;
  }
  if (b < 0) return -1;
  const qint64 off = line * bpl_ + b;
  return off < data_.size() ? off : -1;
}

const HexViewWidget::Highlight* HexViewWidget::highlightAt(qint64 offset) const {
  for (int i = int(highlights_.size()) - 1; i >= 0; --i) {
    const Highlight& h = highlights_[i];
    if (offset >= h.offset && offset < h.offset + h.length) return &h;
  }
  return nullptr;
}

// ---------------------------------------------------------------------------------------------- painting

void HexViewWidget::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  updateScrollBars();
}

void HexViewWidget::paintEvent(QPaintEvent*) {
  QPainter p(viewport());
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(viewport()->rect(), th.background());
  p.setFont(font());
  const int xs = -horizontalScrollBar()->value();
  const qint64 firstLine = verticalScrollBar()->value();
  const int visibleLines = viewport()->height() / lineH_ + 1;
  const qint64 lines = lineCount();
  const int digits = offsetDigits();
  const QColor offsetColor = th.mutedForeground();
  const QColor textColor = th.foreground();
  const QColor dimColor = th.mutedForeground().darker(th.isDark() ? 110 : 90);
  QColor selColor = th.accent();
  selColor.setAlpha(120);

  // column separators
  p.setPen(th.grid());
  p.drawLine(xs + hexColX_ - kPad, 0, xs + hexColX_ - kPad, viewport()->height());
  p.drawLine(xs + asciiColX_ - kPad, 0, xs + asciiColX_ - kPad, viewport()->height());

  for (int l = 0; l < visibleLines; ++l) {
    const qint64 line = firstLine + l;
    if (line >= lines) break;
    const int y = l * lineH_;
    const qint64 lineOff = line * bpl_;
    p.setPen(offsetColor);
    p.drawText(xs + kPad, y + ascent_, QStringLiteral("%1").arg(base_ + lineOff, digits, 16, QLatin1Char('0')).toUpper());
    for (int b = 0; b < bpl_; ++b) {
      const qint64 off = lineOff + b;
      if (off >= data_.size()) break;
      const uchar v = uchar(data_[int(off)]);
      const int hx = xs + xOfHex(b);
      const int ax = xs + xOfAscii(b);
      const QRect hexCell(hx - 1, y, 3 * charW_, lineH_);
      const QRect asciiCell(ax, y, charW_, lineH_);
      if (const Highlight* h = highlightAt(off)) {
        QColor c = h->color;
        c.setAlpha(th.isDark() ? 90 : 70);
        p.fillRect(hexCell.adjusted(0, 1, -charW_ + 1, -1), c);
        p.fillRect(asciiCell.adjusted(0, 1, 0, -1), c);
      }
      if (selStart_ >= 0 && off >= selStart_ && off < selStart_ + selLen_) {
        p.fillRect(hexCell.adjusted(0, 1, -charW_ + 1, -1), selColor);
        p.fillRect(asciiCell.adjusted(0, 1, 0, -1), selColor);
      }
      p.setPen(v == 0 ? dimColor : textColor);
      p.drawText(hx, y + ascent_, QStringLiteral("%1").arg(uint(v), 2, 16, QLatin1Char('0')).toUpper());
      const QChar ch = (v >= 0x20 && v < 0x7f) ? QChar(v) : QChar(QLatin1Char('.'));
      p.setPen((v >= 0x20 && v < 0x7f) ? textColor : dimColor);
      p.drawText(ax, y + ascent_, QString(ch));
    }
  }
}

// ---------------------------------------------------------------------------------------------- interaction

void HexViewWidget::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) {
    const qint64 off = offsetAt(compat::pos(e).toPoint());
    if (off >= 0) {
      anchor_ = off;
      selecting_ = true;
      setSelection(off, 1);
    } else {
      clearSelection();
    }
  }
  QAbstractScrollArea::mousePressEvent(e);
}

void HexViewWidget::mouseMoveEvent(QMouseEvent* e) {
  const qint64 off = offsetAt(compat::pos(e).toPoint());
  if (selecting_ && off >= 0 && anchor_ >= 0) {
    const qint64 a = qMin(anchor_, off), b = qMax(anchor_, off);
    setSelection(a, b - a + 1);
  }
  if (off >= 0) Q_EMIT byteHovered(off);
  QAbstractScrollArea::mouseMoveEvent(e);
}

void HexViewWidget::mouseReleaseEvent(QMouseEvent* e) {
  selecting_ = false;
  QAbstractScrollArea::mouseReleaseEvent(e);
}

void HexViewWidget::mouseDoubleClickEvent(QMouseEvent* e) {
  const qint64 off = offsetAt(compat::pos(e).toPoint());
  if (off >= 0) {
    if (const Highlight* h = highlightAt(off)) setSelection(h->offset, h->length);
    Q_EMIT byteDoubleClicked(off);
  }
  QAbstractScrollArea::mouseDoubleClickEvent(e);
}

void HexViewWidget::keyPressEvent(QKeyEvent* e) {
  if (e->matches(QKeySequence::Copy)) {
    copySelectionAsHex();
    e->accept();
    return;
  }
  if (e->matches(QKeySequence::SelectAll)) {
    setSelection(0, data_.size());
    e->accept();
    return;
  }
  QAbstractScrollArea::keyPressEvent(e);
}

void HexViewWidget::contextMenuEvent(QContextMenuEvent* e) {
  QMenu menu(this);
  menu.addAction(tr("Copy as hex"), this, &HexViewWidget::copySelectionAsHex);
  menu.addAction(tr("Copy as text"), this, &HexViewWidget::copySelectionAsText);
  menu.addSeparator();
  menu.addAction(tr("Select all"), this, [this]() { setSelection(0, data_.size()); });
  menu.addAction(tr("Clear selection"), this, &HexViewWidget::clearSelection);
  menu.exec(e->globalPos());
}

bool HexViewWidget::viewportEvent(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const qint64 off = offsetAt(he->pos());
    if (off >= 0) {
      QString text = tr("Offset 0x%1 (%2)").arg(base_ + off, 0, 16).arg(base_ + off);
      if (const Highlight* h = highlightAt(off)) {
        if (!h->tooltip.isEmpty()) text += QLatin1Char('\n') + h->tooltip;
      }
      QToolTip::showText(he->globalPos(), text, viewport());
    } else {
      QToolTip::hideText();
    }
    return true;
  }
  return QAbstractScrollArea::viewportEvent(e);
}

}  // namespace mats::gui
