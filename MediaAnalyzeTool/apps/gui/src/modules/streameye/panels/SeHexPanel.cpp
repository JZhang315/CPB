#include "modules/streameye/panels/SeHexPanel.h"

#include <QComboBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui::se {

// ================================================================================================= view

SeHexView::SeHexView(QWidget* parent) : QAbstractScrollArea(parent) {
  QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  f.setPointSizeF(qMax(7.0, f.pointSizeF() - 0.5));
  setFont(f);
  viewport()->setFont(f);
  setFocusPolicy(Qt::StrongFocus);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  updateMetrics();
}

void SeHexView::setData(const QByteArray& data) {
  data_ = data;
  cursor_ = -1;
  updateScroll();
  verticalScrollBar()->setValue(0);
  viewport()->update();
}

void SeHexView::setColumns(int n) {
  const qint64 top = topByte();
  cols_ = qBound(4, n, 64);
  updateMetrics();
  scrollToByte(top, false);
  viewport()->update();
}

void SeHexView::setShowHex(bool on) {
  hex_ = on;
  updateMetrics();
  viewport()->update();
}
void SeHexView::setShowAscii(bool on) {
  ascii_ = on;
  updateMetrics();
  viewport()->update();
}
void SeHexView::setShowBinary(bool on) {
  binary_ = on;
  updateMetrics();
  viewport()->update();
}

void SeHexView::setHighlight(qint64 startBit, qint64 bitLength) {
  hlStart_ = startBit;
  hlLen_ = bitLength;
  viewport()->update();
}

void SeHexView::updateMetrics() {
  const QFontMetrics fm(font());
  charW_ = qMax(1, fm.horizontalAdvance(QLatin1Char('0')));
  lineH_ = fm.height() + 2;
  ascent_ = fm.ascent() + 1;
  offX_ = 4;
  int x = offX_ + charW_ * 12;
  hexX_ = x;
  if (hex_) x += cols_ * 3 * charW_ + charW_;
  asciiX_ = x;
  if (ascii_) x += cols_ * charW_ + 2 * charW_;
  binX_ = x;
  if (binary_) x += cols_ * 9 * charW_;
  contentW_ = x + 4;
  updateScroll();
}

void SeHexView::updateScroll() {
  const qint64 lines = (qint64(data_.size()) + cols_ - 1) / cols_;
  const int visible = qMax(1, viewport()->height() / lineH_);
  verticalScrollBar()->setRange(0, int(qMin<qint64>(INT_MAX, qMax<qint64>(0, lines - visible))));
  verticalScrollBar()->setPageStep(visible);
  horizontalScrollBar()->setRange(0, qMax(0, contentW_ - viewport()->width()));
  horizontalScrollBar()->setPageStep(viewport()->width());
}

qint64 SeHexView::topByte() const { return qint64(verticalScrollBar()->value()) * cols_; }

void SeHexView::scrollToByte(qint64 offset, bool centre) {
  const qint64 line = offset / cols_;
  const int visible = qMax(1, viewport()->height() / lineH_);
  const qint64 top = verticalScrollBar()->value();
  if (!centre && line >= top && line < top + visible) return;
  verticalScrollBar()->setValue(int(qMax<qint64>(0, centre ? line - visible / 3 : line)));
}

void SeHexView::setCursorByte(qint64 offset) {
  cursor_ = offset;
  viewport()->update();
  Q_EMIT cursorChanged(offset);
}

void SeHexView::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  updateScroll();
}

qint64 SeHexView::byteAt(const QPoint& pos) const {
  const int x = pos.x() + horizontalScrollBar()->value();
  const qint64 line = verticalScrollBar()->value() + pos.y() / lineH_;
  int col = -1;
  if (hex_ && x >= hexX_ && x < hexX_ + cols_ * 3 * charW_) col = (x - hexX_) / (3 * charW_);
  else if (ascii_ && x >= asciiX_ && x < asciiX_ + cols_ * charW_) col = (x - asciiX_) / charW_;
  else if (binary_ && x >= binX_ && x < binX_ + cols_ * 9 * charW_) col = (x - binX_) / (9 * charW_);
  if (col < 0) return -1;
  const qint64 off = line * cols_ + col;
  return off < data_.size() ? off : -1;
}

void SeHexView::mousePressEvent(QMouseEvent* e) {
  const qint64 b = byteAt(compat::pos(e).toPoint());
  if (b >= 0) setCursorByte(b);
}

void SeHexView::keyPressEvent(QKeyEvent* e) {
  qint64 c = cursor_ < 0 ? topByte() : cursor_;
  switch (e->key()) {
    case Qt::Key_Left: c -= 1; break;
    case Qt::Key_Right: c += 1; break;
    case Qt::Key_Up: c -= cols_; break;
    case Qt::Key_Down: c += cols_; break;
    case Qt::Key_PageUp: c -= qint64(cols_) * verticalScrollBar()->pageStep(); break;
    case Qt::Key_PageDown: c += qint64(cols_) * verticalScrollBar()->pageStep(); break;
    default: QAbstractScrollArea::keyPressEvent(e); return;
  }
  c = qBound<qint64>(0, c, qMax<qint64>(0, data_.size() - 1));
  setCursorByte(c);
  scrollToByte(c, false);
}

void SeHexView::paintEvent(QPaintEvent*) {
  QPainter p(viewport());
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(viewport()->rect(), th.background());
  p.setFont(font());
  p.translate(-horizontalScrollBar()->value(), 0);
  const qint64 firstLine = verticalScrollBar()->value();
  const int lines = viewport()->height() / lineH_ + 1;
  const qint64 size = data_.size();
  const char* d = data_.constData();
  QColor hl = th.accent();
  hl.setAlpha(110);
  QColor hlBit = th.accent();
  hlBit.setAlpha(200);
  const qint64 hlByte0 = hlStart_ >= 0 ? hlStart_ / 8 : -1;
  const qint64 hlByte1 = hlStart_ >= 0 ? (hlStart_ + qMax<qint64>(1, hlLen_) - 1) / 8 : -2;
  const QColor fg = th.foreground(), muted = th.mutedForeground();
  static const char* hexd = "0123456789abcdef";
  for (int li = 0; li < lines; ++li) {
    const qint64 line = firstLine + li;
    const qint64 base = line * cols_;
    if (base >= size) break;
    const int y = li * lineH_;
    p.setPen(muted);
    p.drawText(offX_, y + ascent_, hexOffset(base));
    for (int c = 0; c < cols_; ++c) {
      const qint64 off = base + c;
      if (off >= size) break;
      const uchar v = uchar(d[off]);
      const bool inHl = off >= hlByte0 && off <= hlByte1;
      const bool isCursor = off == cursor_;
      if (hex_) {
        const QRect cell(hexX_ + c * 3 * charW_, y, 2 * charW_ + (c + 1 < cols_ && off + 1 <= hlByte1 && inHl ? charW_ : 0), lineH_);
        if (inHl) p.fillRect(cell, hl);
        if (isCursor) p.fillRect(QRect(cell.x(), y, 2 * charW_, lineH_), th.warning());
        p.setPen(fg);
        const char txt[2] = {hexd[v >> 4], hexd[v & 15]};
        p.drawText(hexX_ + c * 3 * charW_, y + ascent_, QString::fromLatin1(txt, 2));
      }
      if (ascii_) {
        const QRect cell(asciiX_ + c * charW_, y, charW_, lineH_);
        if (inHl) p.fillRect(cell, hl);
        if (isCursor) p.fillRect(cell, th.warning());
        p.setPen(v >= 32 && v < 127 ? fg : muted);
        p.drawText(cell.x(), y + ascent_, QString(QLatin1Char(v >= 32 && v < 127 ? char(v) : '.')));
      }
      if (binary_) {
        const int bx = binX_ + c * 9 * charW_;
        if (inHl) {
          for (int b = 0; b < 8; ++b) {
            const qint64 bit = off * 8 + b;
            if (bit >= hlStart_ && bit < hlStart_ + qMax<qint64>(1, hlLen_)) p.fillRect(QRect(bx + b * charW_, y, charW_, lineH_), hlBit);
          }
        }
        if (isCursor) p.fillRect(QRect(bx, y + lineH_ - 2, 8 * charW_, 2), th.warning());
        char bits[8];
        for (int b = 0; b < 8; ++b) bits[b] = (v >> (7 - b)) & 1 ? '1' : '0';
        p.setPen(fg);
        p.drawText(bx, y + ascent_, QString::fromLatin1(bits, 8));
      }
    }
  }
  if (size == 0) {
    p.setPen(muted);
    p.drawText(viewport()->rect().translated(horizontalScrollBar()->value(), 0), Qt::AlignCenter, tr("no data"));
  }
}

// ================================================================================================= panel

HexPanel::HexPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  auto* bar = new QHBoxLayout;
  bar->setContentsMargins(4, 2, 4, 0);
  bar->setSpacing(4);
  auto toggle = [this, bar](const QString& icon, const QString& tip) {
    auto* b = new QToolButton(this);
    b->setIcon(seIcon(icon));
    b->setToolTip(tip);
    b->setCheckable(true);
    b->setChecked(true);
    b->setAutoRaise(true);
    bar->addWidget(b);
    return b;
  };
  view_ = new SeHexView(this);
  QToolButton* hexBtn = toggle(QStringLiteral("hex"), tr("Hex column"));
  QToolButton* txtBtn = toggle(QStringLiteral("text"), tr("ASCII column"));
  QToolButton* binBtn = toggle(QStringLiteral("binary"), tr("Binary column"));
  connect(hexBtn, &QToolButton::toggled, view_, &SeHexView::setShowHex);
  connect(txtBtn, &QToolButton::toggled, view_, &SeHexView::setShowAscii);
  connect(binBtn, &QToolButton::toggled, view_, &SeHexView::setShowBinary);
  bar->addSpacing(8);
  bar->addWidget(new QLabel(tr("Columns:"), this));
  columns_ = new QComboBox(this);
  for (int c : {8, 16, 24, 32}) columns_->addItem(QString::number(c), c);
  columns_->setCurrentIndex(1);
  bar->addWidget(columns_);
  connect(columns_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this]() { view_->setColumns(columns_->currentData().toInt()); });
  bar->addSpacing(8);
  bar->addWidget(new QLabel(QStringLiteral("0x"), this));
  goto_ = new QLineEdit(this);
  goto_->setPlaceholderText(tr("offset"));
  goto_->setMaximumWidth(96);
  goto_->setMinimumWidth(50);
  goto_->setToolTip(tr("Go to offset (hex, or decimal with a 'd' suffix)"));
  bar->addWidget(goto_);
  connect(goto_, &QLineEdit::returnPressed, this, [this]() { goTo(goto_->text()); });
  search_ = new QLineEdit(this);
  search_->setPlaceholderText(tr("find bytes (00 00 01) or text"));
  search_->setMaximumWidth(180);
  search_->setMinimumWidth(60);
  search_->setClearButtonEnabled(true);
  bar->addWidget(search_);
  auto* findBtn = new QToolButton(this);
  findBtn->setIcon(seIcon(QStringLiteral("find")));
  findBtn->setToolTip(tr("Find next"));
  findBtn->setAutoRaise(true);
  bar->addWidget(findBtn);
  connect(search_, &QLineEdit::returnPressed, this, [this]() { find(search_->text()); });
  connect(findBtn, &QToolButton::clicked, this, [this]() { find(search_->text()); });
  info_ = new QLabel(this);
  makeClippingLabel(info_);
  bar->addWidget(info_, 1);
  l->addLayout(bar);
  l->addWidget(view_, 1);
  connect(model_, &StreamEyeModel::rawBytesChanged, this, [this]() { view_->setData(model_->rawBytes()); });
  connect(model_, &StreamEyeModel::hexHighlightChanged, this, &HexPanel::syncHighlight);
  connect(view_, &SeHexView::cursorChanged, this, [this](qint64 off) {
    if (off >= 0 && off < model_->rawBytes().size())
      info_->setText(QStringLiteral("%1 = 0x%2 (%3)").arg(hexOffset(off)).arg(uchar(model_->rawBytes()[int(off)]), 2, 16, QLatin1Char('0')).arg(uchar(model_->rawBytes()[int(off)])));
  });
  view_->setData(model_->rawBytes());
}

void HexPanel::syncHighlight() {
  const qint64 byte = model_->hexHighlightByte();
  if (byte < 0) {
    view_->setHighlight(-1, 0);
    return;
  }
  const qint64 start = byte * 8 + model_->hexHighlightBitOffset();
  view_->setHighlight(start, model_->hexHighlightBitLength());
  view_->scrollToByte(start / 8, false);
  info_->setText(tr("highlight: byte %1 bit %2, %3 bits").arg(hexOffset(start / 8)).arg(start % 8).arg(model_->hexHighlightBitLength()));
}

bool HexPanel::goTo(const QString& text) {
  QString t = text.trimmed().toLower();
  bool ok = false;
  qint64 off = 0;
  if (t.endsWith(QLatin1Char('d'))) off = t.left(t.size() - 1).toLongLong(&ok, 10);
  else {
    if (t.startsWith(QLatin1String("0x"))) t = t.mid(2);
    off = t.toLongLong(&ok, 16);
  }
  if (!ok || off < 0 || off >= model_->rawBytes().size()) {
    info_->setText(tr("offset out of range"));
    return false;
  }
  view_->setCursorByte(off);
  view_->scrollToByte(off, true);
  return true;
}

bool HexPanel::find(const QString& text) {
  const QString t = text.trimmed();
  if (t.isEmpty()) return false;
  QByteArray needle;
  static const QRegularExpression hexRe(QStringLiteral("^([0-9a-fA-F]{2}\\s*)+$"));
  if (hexRe.match(t).hasMatch()) needle = QByteArray::fromHex(t.toLatin1());
  else needle = t.toUtf8();
  const QByteArray& bytes = model_->rawBytes();
  const qint64 from = view_->cursorByte() + 1;
  qint64 pos = bytes.indexOf(needle, int(qMax<qint64>(0, from)));
  if (pos < 0) pos = bytes.indexOf(needle, 0);
  if (pos < 0) {
    info_->setText(tr("'%1' not found").arg(t));
    return false;
  }
  view_->setCursorByte(pos);
  view_->setHighlight(pos * 8, needle.size() * 8);
  view_->scrollToByte(pos, true);
  info_->setText(tr("found at %1").arg(hexOffset(pos)));
  return true;
}

}  // namespace mats::gui::se
