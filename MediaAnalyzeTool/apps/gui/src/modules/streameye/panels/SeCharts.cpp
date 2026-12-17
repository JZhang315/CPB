#include "modules/streameye/panels/SeCharts.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/streameye/panels/SeUtil.h"

namespace mats::gui::se {

namespace {
const QColor kAllocColor(0xe0, 0x30, 0x30);
const QColor kInstantColor(0x20, 0xb0, 0xd8);
const QColor kQpColor(0x30, 0x40, 0xd0);
const QColor kRefL0(0xe0, 0x30, 0x30);
const QColor kRefL1(0x20, 0xb0, 0x40);
const QColor kArrow(0xf0, 0x80, 0x30);

QString pictureTooltip(const StreamEyeModel* m, int d) {
  const PictureEntry* p = m->picture(d);
  if (!p) return QString();
  QString t = QStringLiteral("<b>Strm %1 / Disp %2</b> &nbsp; %3<br>poc %4, %5<br>size %6 bytes (%7 bits)")
                  .arg(p->decodeIndex)
                  .arg(p->displayIndex)
                  .arg(pictureTypeName(*p).toHtmlEscaped())
                  .arg(p->poc)
                  .arg(p->codecType)
                  .arg(formatThousands(p->sizeBytes))
                  .arg(formatThousands(p->bits()));
  if (p->qp >= 0) t += QStringLiteral("<br>qp %1").arg(p->qp, 0, 'f', 2);
  t += QStringLiteral("<br>time %1").arg(formatTime(p->timeSec));
  if (!m->comment(d).isEmpty()) t += QStringLiteral("<br><i>%1</i>").arg(m->comment(d).toHtmlEscaped());
  return t;
}
}  // namespace

// ================================================================================================= axis view

PictureAxisView::PictureAxisView(StreamEyeModel* model, QWidget* parent) : QAbstractScrollArea(parent), model_(model) {
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setFocusPolicy(Qt::StrongFocus);
  setFrameShape(QFrame::NoFrame);
  viewport()->setMouseTracking(true);
  connect(model_, &StreamEyeModel::picturesChanged, this, [this]() {
    updateScroll();
    viewport()->update();
  });
  connect(model_, &StreamEyeModel::currentPictureChanged, this, [this](int d) {
    ensureVisible(d);
    viewport()->update();
  });
  connect(model_, &StreamEyeModel::displayOrderModeChanged, this, [this]() {
    ensureVisible(model_->currentPicture());
    viewport()->update();
  });
  connect(model_, &StreamEyeModel::imageChanged, viewport(), QOverload<>::of(&QWidget::update));
  connect(model_, &StreamEyeModel::commentsChanged, viewport(), QOverload<>::of(&QWidget::update));
  connect(model_, &StreamEyeModel::cleared, this, [this]() {
    horizontalScrollBar()->setValue(0);
    updateScroll();
  });
}

void PictureAxisView::setCellWidth(int w) {
  w = qBound(minCell_, w, maxCell_);
  if (w == cellW_) return;
  const int keep = model_->currentPicture();
  cellW_ = w;
  updateScroll();
  if (keep >= 0) {
    const int pos = positionOf(keep);
    horizontalScrollBar()->setValue(pos * cellW_ - (viewport()->width() - leftMargin()) / 2);
  }
  viewport()->update();
}

int PictureAxisView::positionOf(int decodeIndex) const {
  return model_->displayOrderMode() ? model_->displayPositionOf(decodeIndex) : decodeIndex;
}

int PictureAxisView::decodeIndexAt(int position) const {
  if (position < 0 || position >= count()) return -1;
  return model_->displayOrderMode() ? model_->decodeIndexAtDisplay(position) : position;
}

int PictureAxisView::xOfPosition(int position) const { return leftMargin() + position * cellW_ - horizontalScrollBar()->value(); }

int PictureAxisView::positionAtX(int x) const {
  if (x < leftMargin()) return -1;
  const int pos = (x - leftMargin() + horizontalScrollBar()->value()) / qMax(1, cellW_);
  return pos >= 0 && pos < count() ? pos : -1;
}

void PictureAxisView::updateScroll() {
  const int content = count() * cellW_;
  const int avail = qMax(1, viewport()->width() - leftMargin() - 4);
  horizontalScrollBar()->setRange(0, qMax(0, content - avail));
  horizontalScrollBar()->setPageStep(avail);
  horizontalScrollBar()->setSingleStep(qMax(1, cellW_ * 2));
}

void PictureAxisView::ensureVisible(int decodeIndex) {
  if (decodeIndex < 0) return;
  const int pos = positionOf(decodeIndex);
  const int x = pos * cellW_;
  const int avail = viewport()->width() - leftMargin() - 4;
  QScrollBar* sb = horizontalScrollBar();
  if (x < sb->value()) sb->setValue(x - avail / 4);
  else if (x + cellW_ > sb->value() + avail) sb->setValue(x + cellW_ - avail * 3 / 4);
}

void PictureAxisView::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  updateScroll();
}

void PictureAxisView::scrollContentsBy(int, int) { viewport()->update(); }

void PictureAxisView::wheelEvent(QWheelEvent* e) {
  const int delta = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
  if (e->modifiers() & Qt::ControlModifier) {
    const int x = int(compat::pos(e).x());
    const int posUnder = positionAtX(x);
    const int newW = delta > 0 ? qMax(cellW_ + 1, cellW_ * 5 / 4) : qMin(cellW_ - 1, cellW_ * 4 / 5);
    cellW_ = qBound(minCell_, newW, maxCell_);
    updateScroll();
    if (posUnder >= 0) horizontalScrollBar()->setValue(posUnder * cellW_ - (x - leftMargin()));
    viewport()->update();
  } else {
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta);
  }
  e->accept();
}

void PictureAxisView::keyPressEvent(QKeyEvent* e) {
  const int cur = model_->currentPicture();
  const int pos = cur >= 0 ? positionOf(cur) : -1;
  int target = -1;
  switch (e->key()) {
    case Qt::Key_Left: target = pos - 1; break;
    case Qt::Key_Right: target = pos + 1; break;
    case Qt::Key_Home: target = 0; break;
    case Qt::Key_End: target = count() - 1; break;
    case Qt::Key_PageUp: target = pos - 10; break;
    case Qt::Key_PageDown: target = pos + 10; break;
    default: QAbstractScrollArea::keyPressEvent(e); return;
  }
  target = qBound(0, target, count() - 1);
  model_->setCurrentPicture(decodeIndexAt(target));
  e->accept();
}

void PictureAxisView::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) {
    const int pos = positionAtX(int(compat::pos(e).x()));
    if (pos >= 0) model_->setCurrentPicture(decodeIndexAt(pos));
  }
  QAbstractScrollArea::mousePressEvent(e);
}

// ================================================================================================= bar chart

BarChartView::BarChartView(StreamEyeModel* model, QWidget* parent) : PictureAxisView(model, parent) {
  cellW_ = 10;
  minCell_ = 2;
  maxCell_ = 40;
}

void BarChartView::setShowBitAllocation(bool on) {
  showAlloc_ = on;
  viewport()->update();
}
void BarChartView::setShowInstantBitrate(bool on) {
  showInstant_ = on;
  viewport()->update();
}
void BarChartView::setShowQp(bool on) {
  showQp_ = on;
  viewport()->update();
}

void BarChartView::paintEvent(QPaintEvent*) {
  QPainter p(viewport());
  const ThemeManager& th = ThemeManager::instance();
  const QRect r = viewport()->rect();
  p.fillRect(r, th.background());
  const int n = count();
  const int legendH = 20, axisH = 16, stripH = 22, arrowH = 18;
  const int left = leftMargin();
  const QRect bars(left, legendH + 6, qMax(10, r.width() - left - 4), qMax(20, r.height() - legendH - 6 - axisH - stripH - arrowH));
  const int axisY = bars.bottom() + 1;
  const int stripY = axisY + axisH;
  const int arrowY = stripY + stripH;
  QFont small = font();
  small.setPixelSize(10);
  p.setFont(small);
  const QFontMetrics fm(small);

  const int cur = model_->currentPicture();
  const PictureEntry* curPic = model_->picture(cur);
  // legend
  {
    int x = 6;
    const QString head = curPic ? (model_->displayOrderMode() ? QStringLiteral("Disp %1").arg(curPic->displayIndex) : QStringLiteral("Strm %1").arg(cur))
                                : QStringLiteral("-");
    p.setPen(th.foreground());
    p.drawText(QRect(x, 2, left - 8, legendH), Qt::AlignVCenter | Qt::AlignLeft, head);
    x = left + 40;
    double qlo = 1e9, qhi = -1e9;
    for (const PictureEntry& e : model_->pictures())
      if (e.qp >= 0) {
        qlo = qMin(qlo, e.qpMin >= 0 ? e.qpMin : e.qp);
        qhi = qMax(qhi, e.qpMax >= 0 ? e.qpMax : e.qp);
      }
    const QString labels[3] = {tr("bit allocation;"), tr("instant bitrate;"),
                               qhi >= qlo ? tr("quant [%1 : %2];").arg(qlo, 0, 'f', 0).arg(qhi, 0, 'f', 0) : tr("quant [-];")};
    const QColor colors[3] = {kAllocColor, kInstantColor, kQpColor};
    const bool on[3] = {showAlloc_, showInstant_, showQp_};
    for (int i = 0; i < 3; ++i) {
      const int w = fm.horizontalAdvance(labels[i]);
      legendRect_[i] = QRect(x, 2, w, legendH);
      p.setPen(on[i] ? th.foreground() : th.mutedForeground());
      p.drawText(legendRect_[i], Qt::AlignVCenter | Qt::AlignLeft, labels[i]);
      p.setPen(QPen(on[i] ? colors[i] : th.mutedForeground(), 2));
      p.drawLine(x, legendH - 2, x + w, legendH - 2);
      x += w + 14;
    }
    p.setPen(th.mutedForeground());
    p.drawText(QRect(r.width() - 120, 2, 114, legendH), Qt::AlignVCenter | Qt::AlignRight, QString::number(n));
  }
  if (n == 0) {
    p.setPen(th.mutedForeground());
    p.drawText(bars, Qt::AlignCenter, tr("no pictures"));
    return;
  }
  // y axis
  const double maxBits = double(qMax<qint64>(1, model_->maxPictureBits())) * 1.05;
  p.setPen(th.grid());
  for (int g = 1; g <= 4; ++g) {
    const int y = bars.bottom() - bars.height() * g / 4;
    p.drawLine(left, y, bars.right(), y);
  }
  p.setPen(th.mutedForeground());
  p.drawText(QRect(0, bars.top() - 6, left - 4, 14), Qt::AlignRight | Qt::AlignVCenter, formatThousands(qint64(maxBits)));
  p.drawText(QRect(0, bars.bottom() - 8, left - 4, 14), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("0"));
  p.drawText(QRect(0, bars.top() + 8, left - 4, 14), Qt::AlignRight | Qt::AlignVCenter, tr("bits"));
  p.setPen(th.foreground());
  p.drawLine(left, bars.top(), left, axisY);

  const int firstPos = qMax(0, (horizontalScrollBar()->value()) / cellW_ - 1);
  const int lastPos = qMin(n - 1, firstPos + bars.width() / cellW_ + 3);
  p.save();
  p.setClipRect(QRect(left + 1, 0, r.width() - left, r.height()));
  const double yScale = double(bars.height()) / maxBits;
  // bars
  for (int pos = firstPos; pos <= lastPos; ++pos) {
    const int d = decodeIndexAt(pos);
    const PictureEntry* e = model_->picture(d);
    if (!e) continue;
    const int x = xOfPosition(pos);
    const int h = qMax(1, int(double(e->bits()) * yScale));
    QColor c = pictureTypeColor(e->type);
    if (e->type == 'B' && !e->isReference()) c = c.lighter(125);
    const QRect bar(x + (cellW_ > 3 ? 1 : 0), bars.bottom() - h + 1, qMax(1, cellW_ - (cellW_ > 3 ? 2 : 0)), h);
    if (e->isHidden()) {
      p.fillRect(bar, QBrush(c, Qt::BDiagPattern));
      p.setPen(c);
      p.drawRect(bar.adjusted(0, 0, -1, -1));
    } else {
      p.fillRect(bar, c);
      if (cellW_ >= 6) {
        p.setPen(c.darker(140));
        p.drawRect(bar.adjusted(0, 0, -1, -1));
      }
    }
    if (e->flags & kPicError) p.fillRect(QRect(bar.left(), bar.top() - 3, bar.width(), 3), th.error());
    if (e->isIdr() || (e->isKey() && e->type == 'I')) {
      QPainterPath tri;
      const double cx = x + cellW_ / 2.0;
      tri.moveTo(cx, axisY + 1);
      tri.lineTo(cx - 4, axisY + 7);
      tri.lineTo(cx + 4, axisY + 7);
      tri.closeSubpath();
      p.fillPath(tri, e->isIdr() ? QColor(0xd0, 0x20, 0x20) : QColor(0xe0, 0x90, 0x20));
    }
    if (!model_->comment(d).isEmpty()) p.fillRect(QRect(x + cellW_ / 2 - 2, bars.top() - 4, 4, 4), th.warning());
  }
  // overlay lines
  const int win = qMax(1, int(std::lround(model_->summary().frameRate > 0 ? model_->summary().frameRate : 25.0)));
  auto lineAt = [&](auto valueOf, const QColor& color) {
    QPainterPath path;
    bool started = false;
    for (int pos = qMax(0, firstPos - 1); pos <= qMin(n - 1, lastPos + 1); ++pos) {
      double v = 0;
      if (!valueOf(pos, &v)) {
        started = false;
        continue;
      }
      const QPointF pt(xOfPosition(pos) + cellW_ / 2.0, bars.bottom() - v);
      if (!started) path.moveTo(pt);
      else path.lineTo(pt);
      started = true;
    }
    p.setPen(QPen(color, 1.6));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
  };
  p.setRenderHint(QPainter::Antialiasing, true);
  if (showAlloc_) {
    lineAt(
        [&](int pos, double* v) {
          double sum = 0;
          int cnt = 0;
          for (int k = pos - win / 2; k <= pos + win / 2; ++k) {
            const PictureEntry* e = model_->picture(decodeIndexAt(k));
            if (!e) continue;
            sum += double(e->bits());
            ++cnt;
          }
          if (cnt == 0) return false;
          *v = sum / cnt * yScale;
          return true;
        },
        kAllocColor);
  }
  if (showInstant_) {
    double maxInst = 0;
    for (const PictureEntry& e : model_->pictures()) maxInst = qMax(maxInst, e.instantBitrate);
    if (maxInst > 0)
      lineAt(
          [&](int pos, double* v) {
            const PictureEntry* e = model_->picture(decodeIndexAt(pos));
            if (!e || e->instantBitrate <= 0) return false;
            *v = e->instantBitrate / (maxInst * 1.05) * bars.height();
            return true;
          },
          kInstantColor);
  }
  if (showQp_) {
    double qlo = 1e9, qhi = -1e9;
    for (const PictureEntry& e : model_->pictures())
      if (e.qp >= 0) {
        qlo = qMin(qlo, e.qpMin >= 0 ? e.qpMin : e.qp);
        qhi = qMax(qhi, e.qpMax >= 0 ? e.qpMax : e.qp);
      }
    if (qhi >= qlo) {
      const double span = qMax(1.0, qhi - qlo);
      auto qy = [&](double q) { return (0.15 + 0.8 * (q - qlo) / span) * bars.height(); };
      // range band
      p.setPen(Qt::NoPen);
      QColor band = kQpColor;
      band.setAlpha(36);
      for (int pos = firstPos; pos <= lastPos; ++pos) {
        const PictureEntry* e = model_->picture(decodeIndexAt(pos));
        if (!e || e->qpMin < 0 || e->qpMax < 0) continue;
        const double y0 = bars.bottom() - qy(e->qpMax), y1 = bars.bottom() - qy(e->qpMin);
        p.fillRect(QRectF(xOfPosition(pos), y0, cellW_, qMax(1.0, y1 - y0)), band);
      }
      lineAt(
          [&](int pos, double* v) {
            const PictureEntry* e = model_->picture(decodeIndexAt(pos));
            if (!e || e->qp < 0) return false;
            *v = qy(e->qp);
            return true;
          },
          kQpColor);
    }
  }
  p.setRenderHint(QPainter::Antialiasing, false);
  // time axis
  p.setPen(th.mutedForeground());
  const int step = qMax(1, (fm.horizontalAdvance(QStringLiteral("00:00:00.000")) + 24) / qMax(1, cellW_));
  for (int pos = (firstPos / step) * step; pos <= lastPos; pos += step) {
    const PictureEntry* e = model_->picture(decodeIndexAt(pos));
    if (!e) continue;
    const int x = xOfPosition(pos);
    p.drawLine(x, axisY, x, axisY + 3);
    p.drawText(QRect(x + 2, axisY + 2, 120, axisH), Qt::AlignLeft | Qt::AlignVCenter, formatTime(e->timeSec));
  }
  // temporal layer strip
  for (int pos = firstPos; pos <= lastPos; ++pos) {
    const PictureEntry* e = model_->picture(decodeIndexAt(pos));
    if (!e) continue;
    const int level = qBound(0, e->type == 'B' ? qMax(1, e->temporalId) : qMin(e->temporalId, 3), 3);
    const QRect cell(xOfPosition(pos) + (cellW_ > 3 ? 1 : 0), stripY + 2 + level * 5, qMax(1, cellW_ - (cellW_ > 3 ? 2 : 0)), 4);
    QColor c = pictureTypeColor(e->type);
    if (!e->isReference()) c = c.lighter(130);
    p.fillRect(cell, c);
  }
  // selection: references (badges + arrows) and cursor
  if (curPic) {
    const int cpos = positionOf(cur);
    const double cx = xOfPosition(cpos) + cellW_ / 2.0;
    p.setRenderHint(QPainter::Antialiasing, true);
    QHash<int, int> badgesAt;
    auto refMarks = [&](const QVector<int>& refs, const QColor& color, int lane) {
      for (int k = 0; k < refs.size(); ++k) {
        const int rd = refs[k];
        const PictureEntry* re = model_->picture(rd);
        if (!re) continue;
        const int rpos = positionOf(rd);
        const double rx = xOfPosition(rpos) + cellW_ / 2.0;
        const int stack = badgesAt.value(rd, 0);
        badgesAt.insert(rd, stack + 1);
        const double top = bars.bottom() - qMax(1.0, double(re->bits()) * yScale);
        paintRefBadge(p, QPointF(rx, qMax(double(bars.top()) + 8, top - 10 - 17 * stack)), k, color);
        // arrow below the strip
        const double y0 = arrowY + 3 + lane * 6;
        p.setPen(QPen(kArrow, 1.3));
        p.drawLine(QPointF(cx, arrowY), QPointF(cx, y0));
        p.drawLine(QPointF(cx, y0), QPointF(rx, y0));
        p.drawLine(QPointF(rx, y0), QPointF(rx, arrowY));
        QPainterPath head;
        head.moveTo(rx, arrowY);
        head.lineTo(rx - 3, arrowY + 5);
        head.lineTo(rx + 3, arrowY + 5);
        head.closeSubpath();
        p.fillPath(head, kArrow);
      }
    };
    refMarks(curPic->refs0, kRefL0, 0);
    refMarks(curPic->refs1, kRefL1, 1);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(th.foreground(), 2));
    p.drawLine(QPointF(cx, bars.top() - 4), QPointF(cx, arrowY + 14));
  }
  p.restore();
}

void BarChartView::mousePressEvent(QMouseEvent* e) {
  const QPoint pt = compat::pos(e).toPoint();
  for (int i = 0; i < 3; ++i) {
    if (!legendRect_[i].contains(pt)) continue;
    if (i == 0) showAlloc_ = !showAlloc_;
    if (i == 1) showInstant_ = !showInstant_;
    if (i == 2) showQp_ = !showQp_;
    viewport()->update();
    return;
  }
  PictureAxisView::mousePressEvent(e);
}

bool BarChartView::viewportEvent(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const int pos = positionAtX(he->pos().x());
    if (pos >= 0) QToolTip::showText(he->globalPos(), pictureTooltip(model_, decodeIndexAt(pos)), viewport());
    else QToolTip::hideText();
    return true;
  }
  return PictureAxisView::viewportEvent(e);
}

void BarChartView::contextMenuEvent(QContextMenuEvent* e) {
  QMenu menu(this);
  QAction* a = menu.addAction(tr("Bit allocation"));
  a->setCheckable(true);
  a->setChecked(showAlloc_);
  connect(a, &QAction::toggled, this, &BarChartView::setShowBitAllocation);
  a = menu.addAction(tr("Instant bitrate"));
  a->setCheckable(true);
  a->setChecked(showInstant_);
  connect(a, &QAction::toggled, this, &BarChartView::setShowInstantBitrate);
  a = menu.addAction(tr("QP (avg, min-max range)"));
  a->setCheckable(true);
  a->setChecked(showQp_);
  connect(a, &QAction::toggled, this, &BarChartView::setShowQp);
  menu.addSeparator();
  a = menu.addAction(tr("Display order"));
  a->setCheckable(true);
  a->setChecked(model_->displayOrderMode());
  connect(a, &QAction::toggled, model_, &StreamEyeModel::setDisplayOrderMode);
  menu.addSeparator();
  connect(menu.addAction(tr("Zoom in")), &QAction::triggered, this, [this]() { setCellWidth(cellW_ * 3 / 2 + 1); });
  connect(menu.addAction(tr("Zoom out")), &QAction::triggered, this, [this]() { setCellWidth(cellW_ * 2 / 3); });
  connect(menu.addAction(tr("Fit all pictures")), &QAction::triggered, this,
          [this]() { setCellWidth((viewport()->width() - leftMargin() - 4) / qMax(1, count())); });
  menu.exec(e->globalPos());
}

// ================================================================================================= thumbnails

ThumbnailsView::ThumbnailsView(StreamEyeModel* model, QWidget* parent) : PictureAxisView(model, parent) {
  cellW_ = 92;
  minCell_ = 56;
  maxCell_ = 200;
  connect(model_, &StreamEyeModel::selectedBlockChanged, viewport(), QOverload<>::of(&QWidget::update));
}

void ThumbnailsView::paintEvent(QPaintEvent*) {
  QPainter p(viewport());
  const ThemeManager& th = ThemeManager::instance();
  const QRect r = viewport()->rect();
  p.fillRect(r, th.background());
  const int n = count();
  QFont small = font();
  small.setPixelSize(10);
  p.setFont(small);
  const QFontMetrics fm(small);
  if (n == 0) {
    p.setPen(th.mutedForeground());
    p.drawText(r, Qt::AlignCenter, tr("no pictures"));
    return;
  }
  const int firstPos = qMax(0, horizontalScrollBar()->value() / cellW_);
  const int lastPos = qMin(n - 1, firstPos + r.width() / cellW_ + 1);
  const int topY = 16;
  const int thumbW = cellW_ - 4, thumbH = thumbW * 9 / 16;
  const int labelY = topY + thumbH + 8;
  const int lineH = fm.height();
  const int graphY = labelY + 4 * lineH + 6;
  const int graphH = qMax(30, r.height() - graphY - 4);
  p.setPen(th.mutedForeground());
  p.drawText(QRect(4, 0, 200, 14), Qt::AlignLeft | Qt::AlignVCenter, QString::number(firstPos));
  p.drawText(QRect(r.width() - 204, 0, 200, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(lastPos));
  const int cur = model_->currentPicture();
  const PictureEntry* curPic = model_->picture(cur);
  for (int pos = firstPos; pos <= lastPos; ++pos) {
    const int d = decodeIndexAt(pos);
    const PictureEntry* e = model_->picture(d);
    if (!e) continue;
    const int x = xOfPosition(pos);
    const QRect thumbRect(x + 2, topY, thumbW, thumbH);
    const QImage img = model_->thumbnail(d);
    if (!img.isNull()) p.drawImage(thumbRect, img);
    else p.fillRect(thumbRect, th.panel());
    p.fillRect(QRect(thumbRect.left(), thumbRect.bottom() + 1, thumbRect.width(), 3), pictureTypeColor(e->type));
    if (d == cur) {
      p.setPen(QPen(th.accent(), 3));
      p.drawRect(thumbRect.adjusted(-1, -1, 1, 3));
    }
    if (!model_->comment(d).isEmpty()) p.fillRect(QRect(thumbRect.right() - 6, thumbRect.top() + 2, 5, 5), th.warning());
    p.setPen(th.foreground());
    const QRect lr(x, labelY, cellW_, lineH);
    p.drawText(lr, Qt::AlignCenter, QString(QLatin1Char(e->type)) + (e->isIdr() ? QStringLiteral(" IDR") : QString()));
    p.drawText(lr.translated(0, lineH), Qt::AlignCenter, QStringLiteral("poc=%1").arg(e->poc));
    p.drawText(lr.translated(0, 2 * lineH), Qt::AlignCenter, QStringLiteral("%1/%2").arg(e->decodeIndex).arg(e->displayIndex));
    p.setPen(th.mutedForeground());
    p.drawText(lr.translated(0, 3 * lineH), Qt::AlignCenter, formatTime(e->timeSec));
  }
  // reference graph
  p.setRenderHint(QPainter::Antialiasing, true);
  auto nodePt = [&](int d) {
    const PictureEntry* e = model_->picture(d);
    const int level = e ? qBound(0, e->type == 'B' ? qMax(1, e->temporalId) : qMin(e->temporalId, 3), 3) : 0;
    return QPointF(xOfPosition(positionOf(d)) + cellW_ / 2.0, graphY + 6 + level * (graphH - 12) / 3.0);
  };
  const QColor edge(0x30, 0xb0, 0x40, 150);
  for (int pos = qMax(0, firstPos - 8); pos <= qMin(n - 1, lastPos + 8); ++pos) {
    const int d = decodeIndexAt(pos);
    const PictureEntry* e = model_->picture(d);
    if (!e) continue;
    p.setPen(QPen(edge, 1.0));
    for (int rd : e->refs0 + e->refs1)
      if (model_->picture(rd)) p.drawLine(nodePt(d), nodePt(rd));
  }
  if (curPic) {
    p.setPen(QPen(QColor(0xd0, 0x30, 0x20), 2.2));
    for (int rd : curPic->refs0 + curPic->refs1)
      if (model_->picture(rd)) p.drawLine(nodePt(cur), nodePt(rd));
    // ref index badges above the thumbnails
    auto badges = [&](const QVector<int>& refs, const QColor& c, int lane) {
      for (int k = 0; k < refs.size(); ++k) {
        if (!model_->picture(refs[k])) continue;
        const double x = xOfPosition(positionOf(refs[k])) + cellW_ / 2.0 + (lane ? 9 : -9);
        paintRefBadge(p, QPointF(x, topY - 1), k, c, 6.5);
      }
    };
    badges(curPic->refs0, QColor(0xe0, 0x30, 0x30), 0);
    badges(curPic->refs1, QColor(0x20, 0xb0, 0x40), 1);
  }
  for (int pos = firstPos; pos <= lastPos; ++pos) {
    const int d = decodeIndexAt(pos);
    p.setPen(Qt::NoPen);
    p.setBrush(d == cur ? QColor(0xd0, 0x20, 0x20) : QColor(0xa0, 0x20, 0x20));
    p.drawEllipse(nodePt(d), d == cur ? 5.0 : 3.0, d == cur ? 5.0 : 3.0);
  }
}

bool ThumbnailsView::viewportEvent(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const int pos = positionAtX(he->pos().x());
    if (pos >= 0) QToolTip::showText(he->globalPos(), pictureTooltip(model_, decodeIndexAt(pos)), viewport());
    else QToolTip::hideText();
    return true;
  }
  return PictureAxisView::viewportEvent(e);
}

// ================================================================================================= area chart

AreaChartView::AreaChartView(StreamEyeModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  setMouseTracking(true);
  for (auto sig : {&StreamEyeModel::picturesChanged, &StreamEyeModel::cleared}) connect(model_, sig, this, QOverload<>::of(&QWidget::update));
  connect(model_, &StreamEyeModel::displayOrderModeChanged, this, QOverload<>::of(&QWidget::update));
  connect(model_, &StreamEyeModel::currentPictureChanged, this, QOverload<>::of(&QWidget::update));
  connect(model_, &StreamEyeModel::blocksChanged, this, [this]() {
    if (mode_ == Mode::SyntaxGroup) update();
  });
}

void AreaChartView::setMode(Mode m) {
  mode_ = m;
  update();
}

QRect AreaChartView::plotRect() const { return rect().adjusted(64, 22, -10, -20); }

void AreaChartView::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(rect(), th.background());
  QFont small = font();
  small.setPixelSize(10);
  p.setFont(small);
  const QRect pr = plotRect();
  const int n = model_->pictureCount();
  if (n == 0 || pr.width() < 10) return;
  auto decodeAt = [this](int pos) { return model_->displayOrderMode() ? model_->decodeIndexAtDisplay(pos) : pos; };
  // series
  const int nSeries = mode_ == Mode::FrameType ? 3 : int(SyntaxGroup::Count);
  QVector<QVector<double>> vals(nSeries, QVector<double>(n, 0.0));
  bool any = false;
  if (mode_ == Mode::FrameType) {
    const double fps = model_->summary().frameRate > 0 ? model_->summary().frameRate : 25.0;
    const int win = qMax(1, int(std::lround(fps)));
    QVector<double> perType[3] = {QVector<double>(n, 0.0), QVector<double>(n, 0.0), QVector<double>(n, 0.0)};
    for (int pos = 0; pos < n; ++pos) {
      const PictureEntry* e = model_->picture(decodeAt(pos));
      if (!e) continue;
      const int t = e->type == 'I' ? 0 : e->type == 'P' ? 1 : 2;
      perType[t][pos] = double(e->bits());
    }
    for (int s = 0; s < 3; ++s) {
      double acc = 0;
      for (int pos = 0; pos < n; ++pos) {
        acc += perType[s][pos];
        if (pos >= win) acc -= perType[s][pos - win];
        vals[s][pos] = acc * fps / win;   // bit/s contributed by the type over a 1 s window
      }
    }
    any = true;
  } else {
    for (int pos = 0; pos < n; ++pos) {
      const QVector<double> g = model_->syntaxGroupBits(decodeAt(pos));
      if (g.isEmpty()) continue;
      any = true;
      for (int s = 0; s < nSeries && s < g.size(); ++s) vals[s][pos] = g[s];
    }
  }
  if (!any) {
    p.setPen(th.mutedForeground());
    p.drawText(pr, Qt::AlignCenter, tr("no syntax element bit accounting (block level data not available)"));
    return;
  }
  double maxV = 1;
  for (int pos = 0; pos < n; ++pos) {
    double s = 0;
    for (int k = 0; k < nSeries; ++k) s += vals[k][pos];
    maxV = qMax(maxV, s);
  }
  maxV *= 1.05;
  auto xAt = [&](int pos) { return pr.left() + (n > 1 ? double(pos) * pr.width() / double(n - 1) : pr.width() / 2.0); };
  QColor colors[int(SyntaxGroup::Count)];
  if (mode_ == Mode::FrameType) {
    colors[0] = pictureTypeColor('I');
    colors[1] = pictureTypeColor('P');
    colors[2] = pictureTypeColor('B');
  } else {
    colors[0] = QColor(0xf0, 0x90, 0x30);
    colors[1] = QColor(0x3b, 0x6c, 0xe8);
    colors[2] = QColor(0x3c, 0xc0, 0x4a);
    colors[3] = QColor(0xa0, 0x60, 0xe0);
    colors[4] = QColor(0x9c, 0xa3, 0xaf);
  }
  p.setPen(th.grid());
  for (int g = 1; g <= 4; ++g) {
    const int y = pr.bottom() - pr.height() * g / 4;
    p.drawLine(pr.left(), y, pr.right(), y);
  }
  p.setRenderHint(QPainter::Antialiasing, true);
  QVector<double> base(n, 0.0);
  const int stepPx = qMax(1, n / qMax(1, pr.width()));
  for (int s = 0; s < nSeries; ++s) {
    QPainterPath path;
    path.moveTo(xAt(0), pr.bottom() - base[0] / maxV * pr.height());
    QVector<double> top(n);
    for (int pos = 0; pos < n; ++pos) top[pos] = base[pos] + vals[s][pos];
    for (int pos = 0; pos < n; pos += stepPx) path.lineTo(xAt(pos), pr.bottom() - top[pos] / maxV * pr.height());
    path.lineTo(xAt(n - 1), pr.bottom() - top[n - 1] / maxV * pr.height());
    for (int pos = n - 1; pos >= 0; pos -= stepPx) path.lineTo(xAt(pos), pr.bottom() - base[pos] / maxV * pr.height());
    path.lineTo(xAt(0), pr.bottom() - base[0] / maxV * pr.height());
    QColor fill = colors[s];
    fill.setAlpha(170);
    p.setPen(QPen(colors[s].darker(120), 1));
    p.setBrush(fill);
    p.drawPath(path);
    base = top;
  }
  p.setRenderHint(QPainter::Antialiasing, false);
  // axis labels + legend
  p.setPen(th.mutedForeground());
  const QString unit = mode_ == Mode::FrameType ? tr("bit/s") : tr("bits");
  p.drawText(QRect(0, pr.top() - 6, pr.left() - 4, 14), Qt::AlignRight | Qt::AlignVCenter, formatThousands(qint64(maxV)));
  p.drawText(QRect(0, pr.top() + 8, pr.left() - 4, 14), Qt::AlignRight | Qt::AlignVCenter, unit);
  p.drawText(QRect(0, pr.bottom() - 8, pr.left() - 4, 14), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("0"));
  int lx = pr.left();
  for (int s = 0; s < nSeries; ++s) {
    const QString name = mode_ == Mode::FrameType ? (s == 0 ? QStringLiteral("I") : s == 1 ? QStringLiteral("P") : QStringLiteral("B"))
                                                  : syntaxGroupName(SyntaxGroup(s));
    p.fillRect(QRect(lx, 6, 10, 10), colors[s]);
    p.setPen(th.foreground());
    p.drawText(QRect(lx + 14, 2, 160, 18), Qt::AlignLeft | Qt::AlignVCenter, name);
    lx += 24 + p.fontMetrics().horizontalAdvance(name);
  }
  const PictureEntry* last = model_->picture(decodeAt(n - 1));
  p.setPen(th.mutedForeground());
  p.drawText(QRect(pr.left(), pr.bottom() + 3, 200, 14), Qt::AlignLeft, formatTime(model_->picture(decodeAt(0)) ? model_->picture(decodeAt(0))->timeSec : 0));
  p.drawText(QRect(pr.right() - 200, pr.bottom() + 3, 200, 14), Qt::AlignRight, formatTime(last ? last->timeSec : 0));
  // cursor
  const int cur = model_->currentPicture();
  if (cur >= 0) {
    const int pos = model_->displayOrderMode() ? model_->displayPositionOf(cur) : cur;
    p.setPen(QPen(th.foreground(), 2));
    const double x = xAt(pos);
    p.drawLine(QPointF(x, pr.top()), QPointF(x, pr.bottom()));
  }
}

void AreaChartView::mousePressEvent(QMouseEvent* e) {
  const QRect pr = plotRect();
  const int n = model_->pictureCount();
  if (n == 0) return;
  const double x = compat::pos(e).x();
  const int pos = qBound(0, int(std::lround((x - pr.left()) / qMax(1, pr.width()) * (n - 1))), n - 1);
  model_->setCurrentPicture(model_->displayOrderMode() ? model_->decodeIndexAtDisplay(pos) : pos);
}

AreaChartPanel::AreaChartPanel(StreamEyeModel* model, QWidget* parent) : QWidget(parent) {
  auto* l = new QVBoxLayout(this);
  l->setContentsMargins(0, 0, 0, 0);
  l->setSpacing(2);
  auto* bar = new QHBoxLayout;
  bar->setContentsMargins(4, 2, 4, 0);
  mode_ = new QComboBox(this);
  mode_->addItem(tr("Bits per frame type (1 s window)"));
  mode_->addItem(tr("Bits per syntax element category"));
  bar->addWidget(new QLabel(tr("Stack:"), this));
  bar->addWidget(mode_);
  bar->addStretch(1);
  l->addLayout(bar);
  view_ = new AreaChartView(model, this);
  l->addWidget(view_, 1);
  connect(mode_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int i) { view_->setMode(i == 0 ? AreaChartView::Mode::FrameType : AreaChartView::Mode::SyntaxGroup); });
}

}  // namespace mats::gui::se
