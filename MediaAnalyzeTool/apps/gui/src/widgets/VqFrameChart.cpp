#include "widgets/VqFrameChart.h"

#include <QLocale>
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

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

double niceStep(double range, int targetTicks) {
  if (!(range > 0.0) || targetTicks < 1) return 1.0;
  const double raw = range / double(targetTicks);
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  const double norm = raw / mag;
  // smallest 1/2/5 step that is not below the raw step (labels never overlap)
  double step = 10.0;
  if (norm <= 1.0)
    step = 1.0;
  else if (norm <= 2.0)
    step = 2.0;
  else if (norm <= 5.0)
    step = 5.0;
  return step * mag;
}

// First index i with x[i] >= v.
int lowerIndex(const QVector<double>& x, double v) {
  return int(std::lower_bound(x.constBegin(), x.constEnd(), v) - x.constBegin());
}

}  // namespace

VqFrameChart::VqFrameChart(QWidget* parent) : QWidget(parent), cursor_(kNaN) {
  setMouseTracking(true);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setFocusPolicy(Qt::ClickFocus);
}

QColor VqFrameChart::typeColor(char type, bool light) {
  QColor c;
  switch (type) {
    case 'I':
    case 'i':
      c = QColor(0xe8, 0x45, 0x2c);
      break;
    case 'P':
    case 'p':
      c = QColor(0x3b, 0x6f, 0xd8);
      break;
    case 'B':
    case 'b':
      c = QColor(0x45, 0xb6, 0x49);
      break;
    default:
      c = QColor(0x8a, 0x8f, 0x98);
      break;
  }
  if (light) c = c.lighter(165);
  return c;
}

QString VqFrameChart::formatTime(double seconds) {
  if (!std::isfinite(seconds)) return QStringLiteral("-");
  const bool neg = seconds < 0;
  const qint64 ms = qint64(std::llround(std::fabs(seconds) * 1000.0));
  const qint64 h = ms / 3600000, m = (ms / 60000) % 60, s = (ms / 1000) % 60, f = ms % 1000;
  return QStringLiteral("%1%2:%3:%4.%5")
      .arg(neg ? QStringLiteral("-") : QString())
      .arg(h, 2, 10, QLatin1Char('0'))
      .arg(m, 2, 10, QLatin1Char('0'))
      .arg(s, 2, 10, QLatin1Char('0'))
      .arg(f, 3, 10, QLatin1Char('0'));
}

void VqFrameChart::setHeader(const QString& title, const QString& detail) {
  title_ = title;
  detail_ = detail;
  update();
}

void VqFrameChart::setHeaderVisible(bool visible) {
  headerVisible_ = visible;
  update();
}

void VqFrameChart::setSelected(bool selected) {
  selected_ = selected;
  update();
}

void VqFrameChart::setXFormat(XFormat f) {
  xFormat_ = f;
  update();
}

void VqFrameChart::setSlotWidth(double w) {
  slot_ = w > 0 ? w : 1.0;
  update();
}

void VqFrameChart::setBarSeries(const QVector<BarSeries>& bars) {
  bars_ = bars;
  update();
}

void VqFrameChart::setLineSeries(const QVector<LineSeries>& lines) {
  lines_ = lines;
  update();
}

void VqFrameChart::clearSeries() {
  bars_.clear();
  lines_.clear();
  update();
}

void VqFrameChart::setBarsVisible(bool visible) {
  barsVisible_ = visible;
  update();
}

void VqFrameChart::setLegendVisible(bool visible) {
  legendVisible_ = visible;
  update();
}

void VqFrameChart::setPlaceholderText(const QString& text) {
  placeholder_ = text;
  update();
}

void VqFrameChart::setAxisValueFormatter(QString (*fn)(double)) {
  axisFormatter_ = fn;
  update();
}

void VqFrameChart::setDataRangeOverride(double x0, double x1) {
  range0_ = x0;
  range1_ = x1;
  update();
}

void VqFrameChart::dataRange(double* x0, double* x1) const {
  if (range1_ > range0_) {
    *x0 = range0_;
    *x1 = range1_;
    return;
  }
  double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest();
  for (const BarSeries& b : bars_) {
    if (b.x.isEmpty()) continue;
    lo = std::min(lo, b.x.first());
    hi = std::max(hi, b.x.last() + slot_);
  }
  for (const LineSeries& l : lines_) {
    if (l.x.isEmpty()) continue;
    lo = std::min(lo, l.x.first());
    hi = std::max(hi, l.x.last() + slot_);
  }
  if (lo > hi) {
    lo = 0;
    hi = 1;
  }
  if (hi - lo < 1e-9) hi = lo + 1.0;
  *x0 = lo;
  *x1 = hi;
}

void VqFrameChart::setView(double x0, double x1) {
  view0_ = x0;
  view1_ = x1;
  update();
}

double VqFrameChart::viewStart() const { return geometry().v0; }
double VqFrameChart::viewEnd() const { return geometry().v1; }

void VqFrameChart::setCursorX(double x) {
  if ((std::isnan(x) && std::isnan(cursor_)) || x == cursor_) return;
  cursor_ = x;
  update();
}

VqFrameChart::Geometry VqFrameChart::geometry() const {
  Geometry g;
  const QFontMetrics fm(font());
  g.headerH = headerVisible_ ? fm.height() + 6 : 0;
  const int legendH = legendVisible_ ? fm.height() + 2 : 0;
  const int axisW = fm.horizontalAdvance(QStringLiteral("0000000.0")) + 6;
  const int bottomH = fm.height() + 6;
  g.plot = QRectF(axisW, g.headerH + legendH + 4, qMax(10, width() - axisW - 10), qMax(10, height() - g.headerH - legendH - 4 - bottomH));
  if (view1_ > view0_) {
    g.v0 = view0_;
    g.v1 = view1_;
  } else {
    dataRange(&g.v0, &g.v1);
  }
  return g;
}

double VqFrameChart::xToPx(const Geometry& g, double x) const { return g.plot.left() + (x - g.v0) / (g.v1 - g.v0) * g.plot.width(); }

double VqFrameChart::pxToX(const Geometry& g, double px) const { return g.v0 + (px - g.plot.left()) / g.plot.width() * (g.v1 - g.v0); }

void VqFrameChart::groupRange(int group, bool visibleOnly, const Geometry& g, double* lo, double* hi) const {
  double a = std::numeric_limits<double>::max(), b = std::numeric_limits<double>::lowest();
  for (const LineSeries& l : lines_) {
    if (l.scaleGroup != group) continue;
    int i0 = 0, i1 = l.x.size();
    if (visibleOnly) {
      i0 = qMax(0, lowerIndex(l.x, g.v0) - 1);
      i1 = qMin(int(l.x.size()), lowerIndex(l.x, g.v1) + 1);
    }
    for (int i = i0; i < i1 && i < l.y.size(); ++i) {
      const double v = l.y[i];
      if (!std::isfinite(v)) continue;
      a = std::min(a, v);
      b = std::max(b, v);
    }
  }
  if (a > b) {
    a = 0;
    b = 1;
  }
  *lo = a;
  *hi = b;
}

QString VqFrameChart::valueText(double v, int decimals) const {
  if (!std::isfinite(v)) return std::isinf(v) ? QStringLiteral("inf") : QStringLiteral("-");
  if (decimals < 0) {
    const double a = std::fabs(v);
    decimals = a >= 1000 ? 0 : a >= 100 ? 1 : a >= 10 ? 2 : a >= 1 ? 3 : 5;
    if (v == std::floor(v) && a < 1e9) decimals = 0;
  }
  if (std::fabs(v) >= 10000 && decimals == 0) return QLocale().toString(qint64(std::llround(v)));
  return QString::number(v, 'f', decimals);
}

void VqFrameChart::paintEvent(QPaintEvent*) {
  const ThemeManager& tm = ThemeManager::instance();
  QPainter p(this);
  p.fillRect(rect(), tm.background());
  const Geometry g = geometry();
  const QFontMetrics fm(font());

  // header line
  if (headerVisible_) {
    const QRect hr(0, 0, width(), g.headerH);
    p.fillRect(hr, selected_ ? tm.accent() : tm.panel());
    p.setPen(selected_ ? QColor(Qt::white) : tm.foreground());
    const int titleW = qMin(width() / 2, fm.horizontalAdvance(title_) + 24);
    p.drawText(hr.adjusted(6, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(title_, Qt::ElideMiddle, width() / 2 - 12));
    p.drawText(hr.adjusted(6 + titleW, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(detail_, Qt::ElideRight, width() - titleW - 18));
  }

  const QRectF plot = g.plot;
  p.setPen(tm.grid());
  p.drawRect(plot);
  const bool empty = bars_.isEmpty() && lines_.isEmpty();
  if (empty) {
    p.setPen(tm.mutedForeground());
    p.drawText(plot, Qt::AlignCenter | Qt::TextWordWrap, placeholder_.isEmpty() ? tr("no data") : placeholder_);
    return;
  }

  // ---- left axis: group 0 lines, else bars, else first group
  bool haveGroup0 = false;
  QVector<int> groups;
  for (const LineSeries& l : lines_) {
    if (l.scaleGroup == 0) haveGroup0 = true;
    if (!groups.contains(l.scaleGroup)) groups.append(l.scaleGroup);
  }
  std::sort(groups.begin(), groups.end());

  double barMax = 0.0;
  if (barsVisible_) {
    for (const BarSeries& b : bars_) {
      const int i0 = qMax(0, lowerIndex(b.x, g.v0 - slot_));
      const int i1 = qMin(int(b.x.size()), lowerIndex(b.x, g.v1) + 1);
      for (int i = i0; i < i1 && i < b.value.size(); ++i) barMax = std::max(barMax, b.value[i]);
    }
  }
  const bool barsShown = barsVisible_ && !bars_.isEmpty();

  double axisLo = 0, axisHi = 1;
  int axisSource = -2;  // -1 bars, >= 0 group
  if (haveGroup0) {
    groupRange(0, true, g, &axisLo, &axisHi);
    const double pad = (axisHi - axisLo) * 0.06;
    if (axisHi - axisLo < 1e-12) {
      axisLo -= 0.5;
      axisHi += 0.5;
    } else {
      axisLo -= pad;
      axisHi += pad;
    }
    axisSource = 0;
  } else if (barsShown) {
    axisLo = 0;
    axisHi = barMax > 0 ? barMax / 0.95 : 1;
    axisSource = -1;
  } else if (!groups.isEmpty()) {
    groupRange(groups.first(), false, g, &axisLo, &axisHi);
    if (axisHi - axisLo < 1e-12) axisHi = axisLo + 1;
    axisSource = groups.first();
  }
  auto yOfAxis = [&](double v) { return plot.bottom() - (v - axisLo) / (axisHi - axisLo) * plot.height(); };

  // grid + left labels
  p.setPen(tm.mutedForeground());
  if (axisSource == -1) {
    // bars: only the maximum (like frame size charts) + half
    for (double frac : {0.5, 1.0}) {
      const double v = barMax * frac;
      const double y = plot.bottom() - frac * 0.95 * plot.height();
      p.setPen(QPen(tm.grid(), 1, Qt::DotLine));
      p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
      p.setPen(tm.mutedForeground());
      const QString t = axisFormatter_ ? axisFormatter_(v) : valueText(v, 0);
      p.drawText(QRectF(0, y - fm.height() / 2.0, plot.left() - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter, t);
    }
  } else if (axisSource >= 0) {
    const double step = niceStep(axisHi - axisLo, qMax(2, int(plot.height() / (fm.height() * 2.2))));
    const int decimals = step >= 1 ? 0 : qBound(0, int(std::ceil(-std::log10(step))), 6);
    for (double v = std::ceil(axisLo / step) * step; v <= axisHi + step * 1e-6; v += step) {
      const double y = yOfAxis(v);
      if (y < plot.top() - 0.5 || y > plot.bottom() + 0.5) continue;
      p.setPen(QPen(tm.grid(), 1, Qt::DotLine));
      p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
      p.setPen(tm.mutedForeground());
      const QString t = axisFormatter_ ? axisFormatter_(v) : QString::number(v, 'f', decimals);
      p.drawText(QRectF(0, y - fm.height() / 2.0, plot.left() - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter, t);
    }
  }

  // x axis ticks
  {
    const double span = g.v1 - g.v0;
    const int labelW = xFormat_ == XFormat::Time ? fm.horizontalAdvance(QStringLiteral("00:00:00.000")) + 16 : fm.horizontalAdvance(QStringLiteral("000000")) + 12;
    double step = niceStep(span, qMax(1, int(plot.width() / labelW)));
    if (xFormat_ == XFormat::Index) step = std::max(1.0, std::round(step));
    p.setPen(tm.mutedForeground());
    for (double v = std::ceil(g.v0 / step) * step; v <= g.v1 + 1e-9; v += step) {
      const double x = xToPx(g, v);
      if (x < plot.left() - 0.5 || x > plot.right() + 0.5) continue;
      p.setPen(tm.grid());
      p.drawLine(QPointF(x, plot.bottom()), QPointF(x, plot.bottom() + 3));
      p.setPen(tm.mutedForeground());
      const QString t = xFormat_ == XFormat::Time ? formatTime(v) : QString::number(qint64(std::llround(v)));
      p.drawText(QRectF(x - labelW / 2.0, plot.bottom() + 3, labelW, fm.height()), Qt::AlignHCenter | Qt::AlignTop, t);
    }
  }

  p.save();
  p.setClipRect(plot.adjusted(1, 1, 0, 0));

  // ---- bars
  if (barsShown && barMax > 0) {
    const int nb = compat::count(bars_);
    const double slotPx = slot_ / (g.v1 - g.v0) * plot.width();
    const double barW = slotPx * 0.8 / nb;
    for (int s = 0; s < nb; ++s) {
      const BarSeries& b = bars_[s];
      const int i0 = qMax(0, lowerIndex(b.x, g.v0 - slot_));
      const int i1 = qMin(int(b.x.size()), lowerIndex(b.x, g.v1) + 1);
      if (barW >= 1.5) {
        for (int i = i0; i < i1 && i < b.value.size(); ++i) {
          const double x = xToPx(g, b.x[i]) + slotPx * 0.1 + barW * s;
          const double h = b.value[i] / barMax * 0.95 * plot.height();
          const char t = i < b.type.size() ? b.type[i] : '?';
          const QColor c = typeColor(t, b.light);
          const QRectF r(x, plot.bottom() - h, std::max(1.0, barW - 1.0), h);
          p.fillRect(r, c);
          if (barW >= 5) {
            p.setPen(c.darker(140));
            p.drawRect(r);
          }
        }
      } else {
        // aggregate per pixel column: max value, colour of the largest picture
        const int cols = int(plot.width()) + 2;
        QVector<double> colMax(cols, -1.0);
        QVector<char> colType(cols, '?');
        for (int i = i0; i < i1 && i < b.value.size(); ++i) {
          const int c = int(xToPx(g, b.x[i]) - plot.left());
          if (c < 0 || c >= cols) continue;
          if (b.value[i] > colMax[c]) {
            colMax[c] = b.value[i];
            colType[c] = i < b.type.size() ? b.type[i] : '?';
          }
        }
        for (int c = 0; c < cols; ++c) {
          if (colMax[c] < 0) continue;
          const double h = colMax[c] / barMax * 0.95 * plot.height();
          p.fillRect(QRectF(plot.left() + c, plot.bottom() - h, 1.0, h), typeColor(colType[c], b.light));
        }
      }
    }
  }

  // ---- lines
  p.setRenderHint(QPainter::Antialiasing, true);
  for (const LineSeries& l : lines_) {
    double lo = axisLo, hi = axisHi;
    double top = plot.top(), bottom = plot.bottom();
    if (l.scaleGroup != 0) {
      groupRange(l.scaleGroup, false, g, &lo, &hi);
      if (hi - lo < 1e-12) {
        lo -= 1;
        hi += 1;
      }
      top = plot.top() + plot.height() * 0.06;
      bottom = plot.bottom() - plot.height() * 0.04;
    }
    auto yOf = [&](double v) { return bottom - (v - lo) / (hi - lo) * (bottom - top); };
    const int i0 = qMax(0, lowerIndex(l.x, g.v0) - 1);
    const int i1 = qMin(int(l.x.size()), lowerIndex(l.x, g.v1) + 1);
    const int n = i1 - i0;
    p.setPen(QPen(l.color, 1.6));
    const double half = slot_ / 2.0;  // lines go through the slot centres (on top of the bars)
    if (n > plot.width() * 3) {
      // min/max per pixel column
      const int cols = int(plot.width()) + 2;
      QVector<double> mn(cols, std::numeric_limits<double>::max()), mx(cols, std::numeric_limits<double>::lowest());
      for (int i = i0; i < i1 && i < l.y.size(); ++i) {
        if (!std::isfinite(l.y[i])) continue;
        const int c = int(xToPx(g, l.x[i] + half) - plot.left());
        if (c < 0 || c >= cols) continue;
        mn[c] = std::min(mn[c], l.y[i]);
        mx[c] = std::max(mx[c], l.y[i]);
      }
      QPainterPath path;
      bool started = false;
      for (int c = 0; c < cols; ++c) {
        if (mn[c] > mx[c]) continue;
        const double x = plot.left() + c;
        if (!started) {
          path.moveTo(x, yOf(mn[c]));
          started = true;
        } else {
          path.lineTo(x, yOf(mn[c]));
        }
        path.lineTo(x, yOf(mx[c]));
      }
      p.drawPath(path);
    } else {
      QPainterPath path;
      bool penDown = false;
      for (int i = i0; i < i1 && i < l.y.size(); ++i) {
        const double v = l.y[i];
        if (!std::isfinite(v)) {
          penDown = false;
          continue;
        }
        const QPointF pt(xToPx(g, l.x[i] + half), yOf(v));
        if (!penDown) {
          path.moveTo(pt);
          penDown = true;
        } else {
          path.lineTo(pt);
        }
      }
      p.drawPath(path);
      if (n > 0 && plot.width() / n >= 8) {
        p.setBrush(l.color);
        for (int i = i0; i < i1 && i < l.y.size(); ++i)
          if (std::isfinite(l.y[i])) p.drawEllipse(QPointF(xToPx(g, l.x[i] + half), yOf(l.y[i])), 2.0, 2.0);
        p.setBrush(Qt::NoBrush);
      }
    }
  }
  p.setRenderHint(QPainter::Antialiasing, false);

  // ---- cursor
  if (std::isfinite(cursor_)) {
    const double x = xToPx(g, cursor_ + slot_ / 2.0);
    p.setPen(QPen(tm.foreground(), 2));
    p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
  }
  // ---- hover line
  if (hover_ && plot.contains(hoverPos_)) {
    p.setPen(QPen(tm.mutedForeground(), 1, Qt::DashLine));
    p.drawLine(QPointF(hoverPos_.x(), plot.top()), QPointF(hoverPos_.x(), plot.bottom()));
  }
  p.restore();

  // ---- legend (top, inside the header gap)
  if (legendVisible_) {
    double x = plot.left() + 4;
    const double y = g.headerH + 2;
    for (const LineSeries& l : lines_) {
      double mn = std::numeric_limits<double>::max(), mxv = std::numeric_limits<double>::lowest();
      for (double v : l.y)
        if (std::isfinite(v)) {
          mn = std::min(mn, v);
          mxv = std::max(mxv, v);
        }
      const QString t = mn <= mxv ? QStringLiteral("%1 [%2 : %3]").arg(l.name, valueText(mn, l.decimals), valueText(mxv, l.decimals)) : l.name;
      const int w = fm.horizontalAdvance(t) + 14;
      if (x + w > width()) break;
      p.setPen(QPen(l.color, 2));
      p.drawLine(QPointF(x, y + fm.height() - 1), QPointF(x + w - 10, y + fm.height() - 1));
      p.setPen(l.color);
      p.drawText(QRectF(x, y, w, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, t);
      x += w + 8;
    }
    if (barsShown) {
      for (const BarSeries& b : bars_) {
        const QString t = b.name;
        const int w = fm.horizontalAdvance(t) + 16;
        if (x + w > width()) break;
        p.fillRect(QRectF(x, y + 3, 8, fm.height() - 6), typeColor('I', b.light));
        p.setPen(tm.mutedForeground());
        p.drawText(QRectF(x + 11, y, w, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, t);
        x += w + 8;
      }
    }
  }

  // ---- hover read-out
  if (hover_ && plot.contains(hoverPos_)) {
    const double hx = pxToX(g, hoverPos_.x());
    QStringList rows;
    rows << (xFormat_ == XFormat::Time ? formatTime(hx) : tr("frame %1").arg(qint64(std::floor(hx))));
    for (const BarSeries& b : bars_) {
      const int i = lowerIndex(b.x, hx + 1e-9) - 1;
      if (i >= 0 && i < b.value.size() && hx < b.x[i] + slot_)
        rows << QStringLiteral("%1: %2 (%3)").arg(b.name, valueText(b.value[i], 0)).arg(QLatin1Char(i < b.type.size() ? b.type[i] : '?'));
    }
    for (const LineSeries& l : lines_) {
      const int i = lowerIndex(l.x, hx + 1e-9) - 1;
      if (i >= 0 && i < l.y.size() && hx < l.x[i] + slot_)
        rows << QStringLiteral("%1: %2%3").arg(l.name, valueText(l.y[i], l.decimals), l.unit.isEmpty() ? QString() : QLatin1Char(' ') + l.unit);
    }
    int w = 0;
    for (const QString& r : rows) w = qMax(w, fm.horizontalAdvance(r));
    w += 12;
    const int h = compat::count(rows) * fm.height() + 8;
    double bx = hoverPos_.x() + 12;
    if (bx + w > width()) bx = hoverPos_.x() - 12 - w;
    double by = plot.top() + 4;
    QColor bg = tm.panel();
    bg.setAlpha(235);
    p.fillRect(QRectF(bx, by, w, h), bg);
    p.setPen(tm.grid());
    p.drawRect(QRectF(bx, by, w, h));
    p.setPen(tm.foreground());
    for (const QString& r : rows) {
      p.drawText(QRectF(bx + 6, by + 4, w - 8, fm.height()), Qt::AlignLeft | Qt::AlignVCenter, r);
      by += fm.height();
    }
  }
}

void VqFrameChart::applyView(double x0, double x1, bool emitSignal) {
  double d0 = 0, d1 = 1;
  dataRange(&d0, &d1);
  const double minSpan = slot_ * 4;
  if (x1 - x0 < minSpan) {
    const double c = (x0 + x1) / 2;
    x0 = c - minSpan / 2;
    x1 = c + minSpan / 2;
  }
  const double span = std::min(x1 - x0, d1 - d0);
  if (x0 < d0) x0 = d0;
  x1 = x0 + span;
  if (x1 > d1) {
    x1 = d1;
    x0 = x1 - span;
  }
  view0_ = x0;
  view1_ = x1;
  update();
  if (emitSignal) Q_EMIT viewChanged(x0, x1);
}

void VqFrameChart::mousePressEvent(QMouseEvent* e) {
  Q_EMIT activated();
  if (e->button() != Qt::LeftButton) return;
  const Geometry g = geometry();
  pressed_ = true;
  panning_ = false;
  pressPos_ = compat::pos(e);
  pressV0_ = g.v0;
  pressV1_ = g.v1;
}

void VqFrameChart::mouseMoveEvent(QMouseEvent* e) {
  hover_ = true;
  hoverPos_ = compat::pos(e);
  if (pressed_) {
    const double dx = hoverPos_.x() - pressPos_.x();
    if (!panning_ && std::fabs(dx) > 4) panning_ = true;
    if (panning_) {
      const Geometry g = geometry();
      const double shift = -dx / g.plot.width() * (pressV1_ - pressV0_);
      applyView(pressV0_ + shift, pressV1_ + shift, true);
      return;
    }
  }
  update();
}

void VqFrameChart::mouseReleaseEvent(QMouseEvent* e) {
  if (e->button() != Qt::LeftButton || !pressed_) return;
  pressed_ = false;
  if (!panning_) {
    const Geometry g = geometry();
    const QPointF pt = compat::pos(e);
    if (pt.y() >= g.headerH && pt.x() >= g.plot.left() && pt.x() <= g.plot.right()) {
      const double x = pxToX(g, pt.x());
      // snap to the slot containing x
      Q_EMIT cursorRequested(std::floor(x / slot_ + 1e-9) * slot_);
    }
  }
  panning_ = false;
}

void VqFrameChart::mouseDoubleClickEvent(QMouseEvent*) {
  double d0 = 0, d1 = 1;
  dataRange(&d0, &d1);
  applyView(d0, d1, true);
}

void VqFrameChart::wheelEvent(QWheelEvent* e) {
  const Geometry g = geometry();
  const double steps = e->angleDelta().y() / 120.0;
  if (steps == 0) return;
  const double factor = std::pow(0.8, steps);
  const double mx = pxToX(g, compat::pos(e).x());
  applyView(mx - (mx - g.v0) * factor, mx + (g.v1 - mx) * factor, true);
  e->accept();
}

void VqFrameChart::leaveEvent(QEvent*) {
  hover_ = false;
  update();
}

}  // namespace mats::gui
