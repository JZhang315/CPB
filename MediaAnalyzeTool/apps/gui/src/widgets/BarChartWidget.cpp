#include "widgets/BarChartWidget.h"

#include <QFontMetrics>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QToolTip>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "widgets/PlotWidget.h"

namespace mats::gui {

namespace {
constexpr int kLeftMargin = 52;
constexpr int kBottomMargin = 22;
constexpr int kTopMargin = 8;
}  // namespace

BarChartWidget::BarChartWidget(QWidget* parent) : QAbstractScrollArea(parent) {
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  viewport()->setMouseTracking(true);
  setFrameShape(QFrame::NoFrame);
  const ThemeManager& th = ThemeManager::instance();
  cats_.insert(CategoryI, {th.error(), QStringLiteral("I")});
  cats_.insert(CategoryP, {th.info(), QStringLiteral("P")});
  cats_.insert(CategoryB, {th.ok(), QStringLiteral("B")});
  cats_.insert(CategoryOther, {QColor(0x9c, 0xa3, 0xaf), QStringLiteral("other")});
  connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this](int) {
    viewport()->update();
    Q_EMIT visibleRangeChanged(firstVisibleBar(), visibleBarCount());
  });
}

void BarChartWidget::setBars(const QVector<Bar>& bars) {
  bars_ = bars;
  overlay_.clear();
  updateScrollBar();
  viewport()->update();
}

void BarChartWidget::appendBar(const Bar& bar) {
  bars_.append(bar);
  updateScrollBar();
  viewport()->update();
}

void BarChartWidget::clear() {
  bars_.clear();
  overlay_.clear();
  selected_ = -1;
  hoverPos_ = -1;
  updateScrollBar();
  viewport()->update();
}

void BarChartWidget::setCategoryColor(int category, const QColor& color, const QString& name) {
  cats_[category] = {color, name};
  viewport()->update();
}

QColor BarChartWidget::categoryColor(int category) const {
  auto it = cats_.find(category);
  return it != cats_.end() ? it->color : cats_.value(CategoryOther).color;
}

QString BarChartWidget::categoryName(int category) const {
  auto it = cats_.find(category);
  return it != cats_.end() ? it->name : QStringLiteral("?");
}

void BarChartWidget::setSelectedIndex(qint64 index) {
  if (selected_ == index) return;
  selected_ = index;
  viewport()->update();
}

void BarChartWidget::setOverlaySeries(const QVector<double>& values, const QColor& color, const QString& name) {
  overlay_ = values;
  overlayColor_ = color;
  overlayName_ = name;
  viewport()->update();
}

void BarChartWidget::clearOverlay() {
  overlay_.clear();
  viewport()->update();
}

void BarChartWidget::setAxisLabels(const QString& xLabel, const QString& yLabel) {
  xLabel_ = xLabel;
  yLabel_ = yLabel;
  viewport()->update();
}

void BarChartWidget::setYUnit(const QString& unit) {
  yUnit_ = unit;
  viewport()->update();
}

void BarChartWidget::setValueFormatter(QString (*fn)(double)) {
  formatter_ = fn;
  viewport()->update();
}

QRect BarChartWidget::plotRect() const {
  const QRect v = viewport()->rect();
  const int right = overlay_.isEmpty() ? 8 : 44;
  return QRect(v.left() + kLeftMargin, v.top() + kTopMargin, qMax(1, v.width() - kLeftMargin - right),
               qMax(1, v.height() - kTopMargin - kBottomMargin));
}

int BarChartWidget::visibleBarCount() const {
  const int w = plotRect().width();
  return qMax(1, int(std::ceil(w / barWidth_)));
}

int BarChartWidget::firstVisibleBar() const { return horizontalScrollBar()->value(); }

void BarChartWidget::updateScrollBar() {
  const int visible = visibleBarCount();
  const int total = int(bars_.size());
  horizontalScrollBar()->setRange(0, qMax(0, total - visible));
  horizontalScrollBar()->setPageStep(visible);
  horizontalScrollBar()->setSingleStep(qMax(1, visible / 10));
}

void BarChartWidget::setBarWidth(double px) {
  barWidth_ = qBound(0.02, px, 200.0);
  updateScrollBar();
  viewport()->update();
  Q_EMIT visibleRangeChanged(firstVisibleBar(), visibleBarCount());
}

void BarChartWidget::zoomToFit() {
  if (bars_.isEmpty()) return;
  setBarWidth(double(plotRect().width()) / double(bars_.size()));
  horizontalScrollBar()->setValue(0);
}

void BarChartWidget::zoomIn() { setBarWidth(barWidth_ * 1.5); }

void BarChartWidget::zoomOut() { setBarWidth(barWidth_ / 1.5); }

void BarChartWidget::setVisibleRange(int firstBar, int count) {
  if (count <= 0) return;
  setBarWidth(double(plotRect().width()) / double(count));
  horizontalScrollBar()->setValue(qBound(0, firstBar, horizontalScrollBar()->maximum()));
}

int BarChartWidget::positionOfIndex(qint64 index) const {
  for (int i = 0; i < bars_.size(); ++i)
    if (bars_[i].index == index) return i;
  return -1;
}

void BarChartWidget::ensureVisible(qint64 index) {
  const int pos = positionOfIndex(index);
  if (pos < 0) return;
  const int first = firstVisibleBar();
  const int visible = visibleBarCount();
  if (pos < first || pos >= first + visible) horizontalScrollBar()->setValue(qMax(0, pos - visible / 2));
}

int BarChartWidget::barAtX(int x) const {
  const QRect r = plotRect();
  if (x < r.left() || x > r.right()) return -1;
  const int pos = firstVisibleBar() + int((x - r.left()) / barWidth_);
  return (pos >= 0 && pos < bars_.size()) ? pos : -1;
}

double BarChartWidget::visibleMax(int first, int count, double* overlayMax) const {
  double m = 0;
  double om = 0;
  const int end = qMin(int(bars_.size()), first + count);
  for (int i = qMax(0, first); i < end; ++i) {
    m = qMax(m, bars_[i].value);
    if (i < overlay_.size()) om = qMax(om, overlay_[i]);
  }
  if (overlayMax) *overlayMax = om;
  return m;
}

QString BarChartWidget::tooltipFor(int pos) const {
  if (pos < 0 || pos >= bars_.size()) return QString();
  const Bar& b = bars_[pos];
  const QString val = formatter_ ? formatter_(b.value) : QString::number(b.value, 'f', 0) + QLatin1Char(' ') + yUnit_;
  QString t = tr("#%1  %2  %3").arg(b.index).arg(categoryName(b.category), val.trimmed());
  if (pos < overlay_.size()) t += QStringLiteral("\n%1: %2").arg(overlayName_, QString::number(overlay_[pos], 'f', 1));
  return t;
}

void BarChartWidget::resizeEvent(QResizeEvent* e) {
  QAbstractScrollArea::resizeEvent(e);
  updateScrollBar();
}

void BarChartWidget::paintEvent(QPaintEvent*) {
  QPainter p(viewport());
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(viewport()->rect(), th.background());
  const QRect r = plotRect();
  const QFontMetrics fm(font());
  const int first = firstVisibleBar();
  const int visible = visibleBarCount();
  double overlayMax = 0;
  double maxV = visibleMax(first, visible, &overlayMax);
  if (maxV <= 0) maxV = 1;
  const double yStep = PlotWidget::niceStep(maxV, qBound(2, r.height() / 30, 8));
  const double yTop = std::ceil(maxV / yStep) * yStep;
  const double sy = r.height() / yTop;

  // grid + y axis
  for (double y = 0; y <= yTop + 1e-9; y += yStep) {
    const int py = r.bottom() - int(std::lround(y * sy));
    p.setPen(QPen(th.grid(), 1, Qt::DotLine));
    p.drawLine(r.left(), py, r.right(), py);
    p.setPen(th.mutedForeground());
    const QString label = formatter_ ? formatter_(y) : QString::number(y, 'f', 0);
    p.drawText(QRect(0, py - fm.height() / 2, kLeftMargin - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter, label);
  }

  // bars
  const int end = qMin(int(bars_.size()), first + visible + 1);
  if (barWidth_ >= 1.0) {
    const int gap = barWidth_ >= 4 ? 1 : 0;
    for (int i = first; i < end; ++i) {
      const Bar& b = bars_[i];
      const int x0 = r.left() + int((i - first) * barWidth_);
      const int x1 = r.left() + int((i - first + 1) * barWidth_) - gap;
      const int h = int(std::lround(qMax(0.0, b.value) * sy));
      QRect bar(x0, r.bottom() - h, qMax(1, x1 - x0), h);
      QColor c = categoryColor(b.category);
      if (b.index == selected_) c = c.lighter(140);
      p.fillRect(bar, c);
      if (b.index == selected_) {
        p.setPen(QPen(th.foreground(), 1));
        p.drawRect(QRect(x0 - 1, r.top(), qMax(1, x1 - x0) + 1, r.height()));
      }
    }
  } else {
    // aggregate: max per pixel column, coloured by the category of the max bar
    const int cols = r.width();
    const double barsPerCol = 1.0 / barWidth_;
    for (int c = 0; c < cols; ++c) {
      const int b0 = first + int(c * barsPerCol);
      const int b1 = qMin(int(bars_.size()), first + int((c + 1) * barsPerCol));
      if (b0 >= bars_.size()) break;
      double m = -1;
      int cat = CategoryOther;
      bool sel = false;
      for (int i = b0; i < qMax(b1, b0 + 1); ++i) {
        if (bars_[i].value > m) {
          m = bars_[i].value;
          cat = bars_[i].category;
        }
        if (bars_[i].index == selected_) sel = true;
      }
      const int h = int(std::lround(qMax(0.0, m) * sy));
      p.fillRect(QRect(r.left() + c, r.bottom() - h, 1, h), sel ? th.foreground() : categoryColor(cat));
      if (sel) {
        p.setPen(th.foreground());
        p.drawLine(r.left() + c, r.top(), r.left() + c, r.bottom());
      }
    }
  }

  // overlay line
  if (!overlay_.isEmpty() && overlayMax > 0) {
    const double so = r.height() / (overlayMax * 1.1);
    QVector<QPointF> pts;
    const int step = barWidth_ >= 1.0 ? 1 : qMax(1, int(1.0 / barWidth_));
    for (int i = first; i < end && i < overlay_.size(); i += step) {
      const double x = r.left() + (i - first + 0.5) * barWidth_;
      pts.append(QPointF(x, r.bottom() - overlay_[i] * so));
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(overlayColor_, 1.5));
    p.drawPolyline(pts.constData(), pts.size());
    p.setRenderHint(QPainter::Antialiasing, false);
    // right axis
    p.setPen(th.mutedForeground());
    for (int k = 0; k <= 4; ++k) {
      const double v = overlayMax * 1.1 * k / 4.0;
      const int py = r.bottom() - int(v * so);
      p.drawText(QRect(r.right() + 4, py - fm.height() / 2, 40, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                 QString::number(v, 'f', 0));
    }
    p.setPen(overlayColor_);
    p.drawText(QRect(r.right() + 4, r.top() - 4, 40, fm.height()), Qt::AlignLeft, overlayName_);
  }

  // hover
  if (hoverPos_ >= first && hoverPos_ < end) {
    const int x0 = r.left() + int((hoverPos_ - first) * barWidth_);
    QColor hc = th.foreground();
    hc.setAlpha(60);
    p.fillRect(QRect(x0, r.top(), qMax(1, int(barWidth_)), r.height()), hc);
  }

  // x axis: index labels
  p.setPen(th.grid());
  p.drawLine(r.left(), r.bottom(), r.right(), r.bottom());
  p.setPen(th.mutedForeground());
  const int labelEvery = qMax(1, int(80.0 / barWidth_));
  for (int i = first; i < end; i += labelEvery) {
    const int x = r.left() + int((i - first) * barWidth_);
    p.drawText(QRect(x - 30, r.bottom() + 3, 60, fm.height()), Qt::AlignCenter, QString::number(bars_[i].index));
  }
  if (!xLabel_.isEmpty()) {
    p.drawText(QRect(r.right() - 160, r.bottom() + 3, 160, fm.height()), Qt::AlignRight, xLabel_);
  }
  if (!yLabel_.isEmpty()) {
    p.drawText(QRect(r.left() + 4, r.top() - 4, 200, fm.height()), Qt::AlignLeft,
               yUnit_.isEmpty() ? yLabel_ : QStringLiteral("%1 [%2]").arg(yLabel_, yUnit_));
  }
  // legend
  int lx = r.right() - 8;
  QList<int> keys = cats_.keys();
  std::sort(keys.begin(), keys.end());
  for (int i = int(keys.size()) - 1; i >= 0; --i) {
    const Cat& c = cats_[keys[i]];
    const int w = fm.horizontalAdvance(c.name);
    lx -= w + 18;
    p.fillRect(QRect(lx, r.top() + 2, 10, 10), c.color);
    p.setPen(th.mutedForeground());
    p.drawText(QRect(lx + 13, r.top() - 1, w + 4, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, c.name);
  }
}

void BarChartWidget::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) {
    const int pos = barAtX(int(compat::pos(e).x()));
    if (pos >= 0) {
      selected_ = bars_[pos].index;
      viewport()->update();
      Q_EMIT barSelected(selected_);
    }
  }
  QAbstractScrollArea::mousePressEvent(e);
}

void BarChartWidget::mouseMoveEvent(QMouseEvent* e) {
  const int pos = barAtX(int(compat::pos(e).x()));
  if (pos != hoverPos_) {
    hoverPos_ = pos;
    viewport()->update();
    if (pos >= 0) Q_EMIT barHovered(bars_[pos].index);
  }
  QAbstractScrollArea::mouseMoveEvent(e);
}

void BarChartWidget::wheelEvent(QWheelEvent* e) {
  const int delta = e->angleDelta().y() != 0 ? e->angleDelta().y() : e->angleDelta().x();
  if (delta == 0) return;
  if (e->modifiers() & Qt::ControlModifier) {
    const QPointF pos = compat::pos(e);
    const int anchor = barAtX(int(pos.x()));
    const double factor = delta > 0 ? 1.25 : 1.0 / 1.25;
    const double oldW = barWidth_;
    setBarWidth(barWidth_ * factor);
    if (anchor >= 0) {
      // keep the bar under the cursor in place
      const double offsetPx = pos.x() - plotRect().left();
      const int newFirst = anchor - int(offsetPx / barWidth_);
      horizontalScrollBar()->setValue(qBound(0, newFirst, horizontalScrollBar()->maximum()));
    }
    Q_UNUSED(oldW);
  } else {
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - (delta > 0 ? 1 : -1) * horizontalScrollBar()->singleStep() * 3);
  }
  e->accept();
}

void BarChartWidget::leaveEvent(QEvent* e) {
  hoverPos_ = -1;
  viewport()->update();
  QAbstractScrollArea::leaveEvent(e);
}

bool BarChartWidget::viewportEvent(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    const int pos = barAtX(he->pos().x());
    if (pos >= 0)
      QToolTip::showText(he->globalPos(), tooltipFor(pos), viewport());
    else
      QToolTip::hideText();
    return true;
  }
  return QAbstractScrollArea::viewportEvent(e);
}

}  // namespace mats::gui
