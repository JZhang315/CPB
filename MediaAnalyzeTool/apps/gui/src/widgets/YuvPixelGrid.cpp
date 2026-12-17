#include "widgets/YuvPixelGrid.h"

#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <cmath>
#include <cstdlib>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "mats/yuv/YuvDiff.h"

namespace mats::gui {

YuvPixelGrid::YuvPixelGrid(QWidget* parent) : QWidget(parent) {
  QFont f = font();
  f.setFamily(QStringLiteral("monospace"));
  f.setStyleHint(QFont::TypeWriter);
  f.setPointSizeF(qMax(6.5, f.pointSizeF() * 0.85));
  setFont(f);
  setAttribute(Qt::WA_OpaquePaintEvent);
}

void YuvPixelGrid::setFrame(std::shared_ptr<const mats::VideoFrame> frame, const QImage& colour) {
  frame_ = std::move(frame);
  other_.reset();
  colour_ = colour;
  diff_ = false;
  update();
}

void YuvPixelGrid::setDifference(std::shared_ptr<const mats::VideoFrame> a, std::shared_ptr<const mats::VideoFrame> b) {
  frame_ = std::move(a);
  other_ = std::move(b);
  colour_ = QImage();
  diff_ = true;
  update();
}

void YuvPixelGrid::clearFrames() {
  frame_.reset();
  other_.reset();
  colour_ = QImage();
  update();
}

void YuvPixelGrid::setCenter(const QPoint& p) {
  if (p == center_) return;
  center_ = p;
  update();
}

void YuvPixelGrid::setHex(bool hex) {
  hex_ = hex;
  update();
}

void YuvPixelGrid::setComponents(int mask) {
  components_ = mask & CompAll ? mask & CompAll : CompAll;
  update();
}

QString YuvPixelGrid::fmt(int v, int bitDepth) const {
  if (!hex_) return QString::number(v);
  const int digits = bitDepth > 8 ? 3 : 2;
  if (v < 0) return QLatin1Char('-') + QString::number(-v, 16).toUpper().rightJustified(digits, QLatin1Char('0'));
  return QString::number(v, 16).toUpper().rightJustified(digits, QLatin1Char('0'));
}

YuvPixelGrid::CellLayout YuvPixelGrid::layout() const {
  CellLayout l;
  const QFontMetrics fm(font());
  int lines = 0;
  for (int c : {int(CompY), int(CompU), int(CompV)})
    if (components_ & c) ++lines;
  l.cellW = fm.horizontalAdvance(QStringLiteral("-0000")) + 6;
  l.cellH = lines * fm.height() + 4;
  l.headW = fm.horizontalAdvance(QStringLiteral("00000")) + 6;
  l.headH = fm.height() + 4;
  l.cols = qMax(1, (width() - l.headW) / l.cellW);
  l.rows = qMax(1, (height() - l.headH) / l.cellH);
  l.x0 = center_.x() - l.cols / 2;
  l.y0 = center_.y() - l.rows / 2;
  return l;
}

QString YuvPixelGrid::centerText() const {
  if (!frame_ || !frame_->valid()) return QString();
  const int x = center_.x(), y = center_.y();
  if (x < 0 || y < 0 || x >= frame_->width || y >= frame_->height) return QString();
  const mats::yuv::PixelValues a = mats::yuv::pixelValues(*frame_, x, y);
  const int bd = frame_->bitDepth();
  if (diff_ && other_ && other_->valid() && x < other_->width && y < other_->height) {
    const mats::yuv::PixelValues b = mats::yuv::pixelValues(*other_, x, y);
    return tr("x %1 y %2  dY %3 dU %4 dV %5").arg(x).arg(y).arg(fmt(a.yv - b.yv, bd), fmt(a.u - b.u, bd), fmt(a.v - b.v, bd));
  }
  return tr("x %1 y %2  Y %3 U %4 V %5  RGB %6").arg(x).arg(y).arg(fmt(a.yv, bd), fmt(a.u, bd), fmt(a.v, bd), QString::fromStdString(a.hex));
}

void YuvPixelGrid::paintEvent(QPaintEvent*) {
  const ThemeManager& tm = ThemeManager::instance();
  QPainter p(this);
  p.fillRect(rect(), tm.background());
  const QFontMetrics fm(font());
  if (!frame_ || !frame_->valid()) {
    p.setPen(tm.mutedForeground());
    p.drawText(rect().adjusted(6, 6, -6, -6), Qt::AlignCenter | Qt::TextWordWrap, tr("Move the mouse over the picture (click to lock the position)"));
    return;
  }
  const CellLayout l = layout();
  const mats::PixelFormatInfo& info = mats::pixelFormatInfo(frame_->format);
  const int sx = info.hasChroma && !info.isRgb ? info.chromaShiftX : 0;
  const int sy = info.hasChroma && !info.isRgb ? info.chromaShiftY : 0;
  const int bd = frame_->bitDepth();
  const bool colourOk = !colour_.isNull() && colour_.width() == frame_->width && colour_.height() == frame_->height;
  const int maxVal = (1 << bd) - 1;

  // headers
  p.fillRect(QRect(0, 0, width(), l.headH), tm.panel());
  p.fillRect(QRect(0, 0, l.headW, height()), tm.panel());
  p.setPen(tm.mutedForeground());
  for (int c = 0; c < l.cols; ++c) {
    const int x = l.x0 + c;
    if (x < 0 || x >= frame_->width) continue;
    p.drawText(QRect(l.headW + c * l.cellW, 0, l.cellW, l.headH), Qt::AlignCenter, QString::number(x));
  }
  for (int r = 0; r < l.rows; ++r) {
    const int y = l.y0 + r;
    if (y < 0 || y >= frame_->height) continue;
    p.drawText(QRect(0, l.headH + r * l.cellH, l.headW - 3, l.cellH), Qt::AlignRight | Qt::AlignVCenter, QString::number(y));
  }

  for (int r = 0; r < l.rows; ++r) {
    const int y = l.y0 + r;
    for (int c = 0; c < l.cols; ++c) {
      const int x = l.x0 + c;
      const QRect cell(l.headW + c * l.cellW, l.headH + r * l.cellH, l.cellW, l.cellH);
      if (x < 0 || y < 0 || x >= frame_->width || y >= frame_->height) {
        p.fillRect(cell, tm.background());
        continue;
      }
      const mats::yuv::PixelValues a = mats::yuv::pixelValues(*frame_, x, y);
      int vals[3] = {a.yv, a.u, a.v};
      QColor bg;
      if (diff_ && other_ && other_->valid() && x < other_->width && y < other_->height) {
        const mats::yuv::PixelValues b = mats::yuv::pixelValues(*other_, x, y);
        vals[0] = a.yv - b.yv;
        vals[1] = a.u - b.u;
        vals[2] = a.v - b.v;
        const double m = std::min(1.0, std::abs(vals[0]) / double(qMax(1, maxVal / 16)));
        bg = QColor::fromHsv(int(240.0 * (1.0 - m)), int(64 + 153 * m), tm.isDark() ? int(90 + 100 * m) : 242);
      } else if (colourOk) {
        bg = QColor::fromRgb(colour_.pixel(x, y));
      } else {
        bg = QColor(a.r, a.g, a.b);
      }
      p.fillRect(cell, bg);
      const bool lightBg = 299 * bg.red() + 587 * bg.green() + 114 * bg.blue() > 140000;  // perceived luminance
      p.setPen(lightBg ? QColor(0, 0, 0) : QColor(255, 255, 255));
      const bool chromaHere = ((x & ((1 << sx) - 1)) == 0) && ((y & ((1 << sy) - 1)) == 0);
      int line = 0;
      for (int k = 0; k < 3; ++k) {
        const int bit = 1 << k;
        if (!(components_ & bit)) continue;
        const QRect lr(cell.x(), cell.y() + 2 + line * fm.height(), cell.width() - 3, fm.height());
        ++line;
        if (k > 0 && (!info.hasChroma || (!chromaHere && !diff_))) continue;
        p.drawText(lr, Qt::AlignRight | Qt::AlignVCenter, fmt(vals[k], bd));
      }
    }
  }
  // grid lines: thin per pixel, thick at chroma block boundaries
  const QColor gridC(0, 0, 0, 90);
  for (int c = 0; c <= l.cols; ++c) {
    const int x = l.x0 + c;
    const bool thick = sx > 0 && (x & ((1 << sx) - 1)) == 0;
    p.setPen(QPen(thick ? QColor(0, 0, 0, 200) : gridC, thick ? 2 : 1));
    p.drawLine(l.headW + c * l.cellW, l.headH, l.headW + c * l.cellW, l.headH + l.rows * l.cellH);
  }
  for (int r = 0; r <= l.rows; ++r) {
    const int y = l.y0 + r;
    const bool thick = sy > 0 && (y & ((1 << sy) - 1)) == 0;
    p.setPen(QPen(thick ? QColor(0, 0, 0, 200) : gridC, thick ? 2 : 1));
    p.drawLine(l.headW, l.headH + r * l.cellH, l.headW + l.cols * l.cellW, l.headH + r * l.cellH);
  }
  // centre cell
  const int cc = center_.x() - l.x0, cr = center_.y() - l.y0;
  if (cc >= 0 && cc < l.cols && cr >= 0 && cr < l.rows) {
    p.setPen(QPen(QColor(0xff, 0x30, 0x30), 2));
    p.drawRect(QRect(l.headW + cc * l.cellW + 1, l.headH + cr * l.cellH + 1, l.cellW - 2, l.cellH - 2));
  }
}

void YuvPixelGrid::mousePressEvent(QMouseEvent* e) {
  const CellLayout l = layout();
  const QPointF pos = compat::pos(e);
  const int c = int(std::floor((pos.x() - l.headW) / l.cellW));
  const int r = int(std::floor((pos.y() - l.headH) / l.cellH));
  if (c < 0 || r < 0 || c >= l.cols || r >= l.rows) return;
  const QPoint pt(l.x0 + c, l.y0 + r);
  setCenter(pt);
  Q_EMIT pixelClicked(pt);
}

void YuvPixelGrid::wheelEvent(QWheelEvent* e) {
  const int steps = e->angleDelta().y() / 120;
  if (steps == 0) return;
  if (e->modifiers() & Qt::ShiftModifier)
    center_.rx() -= steps;
  else
    center_.ry() -= steps;
  update();
  Q_EMIT pixelClicked(center_);
  e->accept();
}

}  // namespace mats::gui
