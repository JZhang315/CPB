#include "widgets/SaOffsetPlot.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <limits>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui {

namespace {
constexpr double kLeft = 86, kRight = 14, kTop = 10, kBottom = 26;

double niceStep(double range, int ticks) {
  if (range <= 0) return 1;
  const double raw = range / std::max(1, ticks);
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  const double n = raw / mag;
  const double step = n < 1.5 ? 1 : n < 3 ? 2 : n < 7 ? 5 : 10;
  return step * mag;
}

QString formatY(double v) {
  const double a = std::fabs(v);
  if (a >= 1e6 && a == std::floor(a)) return QString::number(qint64(v));
  if (a >= 1000) return QString::number(v, 'f', 0);
  if (a >= 10) return QString::number(v, 'f', 1);
  return QString::number(v, 'g', 4);
}
}  // namespace

SaOffsetPlot::SaOffsetPlot(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setFocusPolicy(Qt::StrongFocus);
}

QString SaOffsetPlot::hexOffset(double x) { return QStringLiteral("0x%1").arg(qulonglong(std::max(0.0, x)), 8, 16, QLatin1Char('0')); }

int SaOffsetPlot::addSeries(const QString& name, const QColor& color, Style style) {
  Series s;
  s.id = nextId_++;
  s.name = name;
  s.color = color;
  s.style = style;
  series_.append(s);
  update();
  return s.id;
}

void SaOffsetPlot::removeSeries(int id) {
  for (int i = 0; i < series_.size(); ++i)
    if (series_[i].id == id) {
      series_.remove(i);
      break;
    }
  update();
}

void SaOffsetPlot::clearSeries() {
  series_.clear();
  update();
}

QList<int> SaOffsetPlot::seriesIds() const {
  QList<int> ids;
  for (const Series& s : series_) ids << s.id;
  return ids;
}

QString SaOffsetPlot::seriesName(int id) const {
  for (const Series& s : series_)
    if (s.id == id) return s.name;
  return QString();
}

QColor SaOffsetPlot::seriesColor(int id) const {
  for (const Series& s : series_)
    if (s.id == id) return s.color;
  return QColor();
}

void SaOffsetPlot::setSeriesPoints(int id, const QVector<QPointF>& points) {
  for (Series& s : series_)
    if (s.id == id) s.pts = points;
  update();
}

void SaOffsetPlot::setDataRange(double x0, double x1) {
  const bool wasFull = x0_ <= dataX0_ && x1_ >= dataX1_;
  dataX0_ = x0;
  dataX1_ = std::max(x1, x0 + 1);
  if (wasFull || x1_ <= x0_) {
    x0_ = dataX0_;
    x1_ = dataX1_;
  }
  update();
}

void SaOffsetPlot::setNormalized(bool on) {
  normalized_ = on;
  update();
}

QRectF SaOffsetPlot::plotRect() const { return QRectF(kLeft, kTop, std::max(10.0, width() - kLeft - kRight), std::max(10.0, height() - kTop - kBottom)); }

int SaOffsetPlot::plotWidthPx() const { return int(plotRect().width()); }

double SaOffsetPlot::toPx(double x, const QRectF& r) const { return r.left() + (x - x0_) / std::max(1e-9, x1_ - x0_) * r.width(); }

double SaOffsetPlot::toX(double px, const QRectF& r) const { return x0_ + (px - r.left()) / std::max(1.0, r.width()) * (x1_ - x0_); }

void SaOffsetPlot::setView(double x0, double x1) {
  if (x1 - x0 < 16) {
    const double c = (x0 + x1) / 2;
    x0 = c - 8;
    x1 = c + 8;
  }
  const double span = x1 - x0;
  if (span >= dataX1_ - dataX0_) {
    x0 = dataX0_;
    x1 = dataX1_;
  } else {
    if (x0 < dataX0_) {
      x0 = dataX0_;
      x1 = x0 + span;
    }
    if (x1 > dataX1_) {
      x1 = dataX1_;
      x0 = x1 - span;
    }
  }
  x0_ = x0;
  x1_ = x1;
  update();
  Q_EMIT viewChanged(x0_, x1_, plotWidthPx());
}

void SaOffsetPlot::fitAll() { setView(dataX0_, dataX1_); }

void SaOffsetPlot::zoom(double factor) {
  const double c = (x0_ + x1_) / 2;
  const double half = (x1_ - x0_) / 2 / std::max(0.01, factor);
  setView(c - half, c + half);
}

void SaOffsetPlot::yRange(const Series& s, double* y0, double* y1) const {
  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  for (const QPointF& p : s.pts) {
    if (p.x() < x0_ || p.x() > x1_) continue;
    lo = std::min(lo, p.y());
    hi = std::max(hi, p.y());
  }
  if (!std::isfinite(lo)) {
    lo = 0;
    hi = 1;
  }
  if (hi - lo < 1e-12) {
    const double pad = std::max(1.0, std::fabs(hi) * 0.05);
    lo -= pad;
    hi += pad;
  }
  *y0 = lo;
  *y1 = hi;
}

void SaOffsetPlot::yRangeAll(double* y0, double* y1) const {
  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  for (const Series& s : series_) {
    double a = 0, b = 0;
    if (s.pts.isEmpty()) continue;
    yRange(s, &a, &b);
    lo = std::min(lo, a);
    hi = std::max(hi, b);
  }
  if (!std::isfinite(lo)) {
    lo = 0;
    hi = 1;
  }
  const double pad = (hi - lo) * 0.04;
  *y0 = lo - pad;
  *y1 = hi + pad;
}

void SaOffsetPlot::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, false);
  const ThemeManager& tm = ThemeManager::instance();
  p.fillRect(rect(), tm.background());
  const QRectF r = plotRect();
  p.setPen(tm.grid());
  p.drawRect(r);
  bool any = false;
  for (const Series& s : series_) any = any || !s.pts.isEmpty();
  if (!any) {
    p.setPen(tm.mutedForeground());
    p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, emptyText_.isEmpty() ? tr("no data") : emptyText_);
    return;
  }
  double gy0 = 0, gy1 = 1;
  yRangeAll(&gy0, &gy1);
  const QFontMetrics fm = fontMetrics();
  // grid + axes
  const double xStep = niceStep(x1_ - x0_, std::max(2, int(r.width() / 120)));
  p.setPen(QPen(tm.grid(), 1, Qt::DotLine));
  for (double x = std::ceil(x0_ / xStep) * xStep; x <= x1_; x += xStep) {
    const double px = toPx(x, r);
    p.setPen(QPen(tm.grid(), 1, Qt::DotLine));
    p.drawLine(QPointF(px, r.top()), QPointF(px, r.bottom()));
    p.setPen(tm.mutedForeground());
    const QString t = hexOffset(x);
    p.drawText(QRectF(px - 60, r.bottom() + 3, 120, fm.height()), Qt::AlignHCenter | Qt::AlignTop, t);
  }
  if (!normalized_) {
    const double yStep = niceStep(gy1 - gy0, std::max(2, int(r.height() / 40)));
    for (double y = std::ceil(gy0 / yStep) * yStep; y <= gy1; y += yStep) {
      const double py = r.bottom() - (y - gy0) / (gy1 - gy0) * r.height();
      p.setPen(QPen(tm.grid(), 1, Qt::DotLine));
      p.drawLine(QPointF(r.left(), py), QPointF(r.right(), py));
      p.setPen(tm.mutedForeground());
      p.drawText(QRectF(2, py - fm.height() / 2.0, kLeft - 6, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
                 formatY(y) + (yUnit_.isEmpty() ? QString() : QLatin1Char(' ') + yUnit_));
    }
  } else {
    p.setPen(tm.mutedForeground());
    p.drawText(QRectF(2, r.top(), kLeft - 6, fm.height()), Qt::AlignRight, tr("max"));
    p.drawText(QRectF(2, r.bottom() - fm.height(), kLeft - 6, fm.height()), Qt::AlignRight, tr("min"));
  }
  // series
  p.setClipRect(r.adjusted(0, -1, 1, 1));
  p.setRenderHint(QPainter::Antialiasing, true);
  for (const Series& s : series_) {
    if (s.pts.isEmpty()) continue;
    double y0 = gy0, y1 = gy1;
    if (normalized_) {
      yRange(s, &y0, &y1);
      const double pad = (y1 - y0) * 0.04;
      y0 -= pad;
      y1 += pad;
    }
    auto py = [&](double y) { return r.bottom() - (y - y0) / std::max(1e-12, y1 - y0) * r.height(); };
    p.setPen(QPen(s.color, 1.3));
    if (s.style == Style::Line) {
      QPainterPath path;
      bool first = true;
      for (const QPointF& pt : s.pts) {
        const QPointF q(toPx(pt.x(), r), py(pt.y()));
        if (first) path.moveTo(q);
        else path.lineTo(q);
        first = false;
      }
      p.drawPath(path);
    } else if (s.style == Style::Impulses) {
      const double base = py(std::max(y0, std::min(y1, 0.0)));
      for (const QPointF& pt : s.pts) {
        const double x = toPx(pt.x(), r);
        p.drawLine(QPointF(x, base), QPointF(x, py(pt.y())));
      }
    } else {
      p.setBrush(s.color);
      for (const QPointF& pt : s.pts) p.drawEllipse(QPointF(toPx(pt.x(), r), py(pt.y())), 1.6, 1.6);
      p.setBrush(Qt::NoBrush);
    }
  }
  p.setClipping(false);
  p.setRenderHint(QPainter::Antialiasing, false);
  // hover crosshair + tooltip
  if (hover_ && r.contains(hoverPos_) && !dragging_) {
    const double hx = toX(hoverPos_.x(), r);
    p.setPen(QPen(tm.mutedForeground(), 1, Qt::DashLine));
    p.drawLine(QPointF(hoverPos_.x(), r.top()), QPointF(hoverPos_.x(), r.bottom()));
    QStringList lines;
    for (const Series& s : series_) {
      if (s.pts.isEmpty()) continue;
      auto it = std::lower_bound(s.pts.begin(), s.pts.end(), hx, [](const QPointF& a, double x) { return a.x() < x; });
      if (it == s.pts.end()) --it;
      if (it != s.pts.begin() && std::fabs((it - 1)->x() - hx) < std::fabs(it->x() - hx)) --it;
      lines << (formatter_ ? formatter_(s.id, it->x(), it->y()) : QStringLiteral("%1  %2: %3").arg(s.name, hexOffset(it->x()), formatY(it->y())));
    }
    lines.removeAll(QString());
    if (!lines.isEmpty()) {
      const QString text = lines.join(QLatin1Char('\n'));
      const QRect br = fm.boundingRect(QRect(0, 0, 600, 400), Qt::AlignLeft, text);
      QRectF box(hoverPos_.x() + 12, hoverPos_.y() + 12, br.width() + 12, br.height() + 8);
      if (box.right() > r.right()) box.moveRight(hoverPos_.x() - 12);
      if (box.bottom() > r.bottom()) box.moveBottom(hoverPos_.y() - 12);
      QColor bg = tm.panel();
      bg.setAlpha(235);
      p.fillRect(box, bg);
      p.setPen(tm.grid());
      p.drawRect(box);
      p.setPen(tm.foreground());
      p.drawText(box.adjusted(6, 4, -6, -4), Qt::AlignLeft | Qt::AlignTop, text);
    }
  }
}

void SaOffsetPlot::resizeEvent(QResizeEvent*) { Q_EMIT viewChanged(x0_, x1_, plotWidthPx()); }

void SaOffsetPlot::wheelEvent(QWheelEvent* e) {
  const QRectF r = plotRect();
  const double cx = toX(compat::pos(e).x(), r);
  const double f = e->angleDelta().y() > 0 ? 1.0 / 1.4 : 1.4;
  setView(cx - (cx - x0_) * f, cx + (x1_ - cx) * f);
  e->accept();
}

void SaOffsetPlot::mousePressEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton) return;
  dragging_ = true;
  moved_ = false;
  dragStart_ = compat::pos(e);
  dragX0_ = x0_;
  dragX1_ = x1_;
}

void SaOffsetPlot::mouseMoveEvent(QMouseEvent* e) {
  hover_ = true;
  hoverPos_ = compat::pos(e);
  if (dragging_) {
    const double dx = compat::pos(e).x() - dragStart_.x();
    if (std::fabs(dx) > 3) moved_ = true;
    const double shift = -dx / std::max(1.0, plotRect().width()) * (dragX1_ - dragX0_);
    if (moved_) setView(dragX0_ + shift, dragX1_ + shift);
  }
  update();
}

void SaOffsetPlot::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && dragging_ && !moved_ && plotRect().contains(compat::pos(e))) Q_EMIT clicked(toX(compat::pos(e).x(), plotRect()));
  dragging_ = false;
  update();
}

void SaOffsetPlot::mouseDoubleClickEvent(QMouseEvent*) { fitAll(); }

void SaOffsetPlot::leaveEvent(QEvent*) {
  hover_ = false;
  update();
}

}  // namespace mats::gui
