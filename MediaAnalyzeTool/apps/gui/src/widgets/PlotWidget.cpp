#include "widgets/PlotWidget.h"

#include <QFontMetrics>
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
constexpr double kEps = 1e-12;

struct LessX {
  bool operator()(const QPointF& a, double x) const { return a.x() < x; }
  bool operator()(double x, const QPointF& a) const { return x < a.x(); }
};
}  // namespace

PlotWidget::PlotWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setMinimumHeight(80);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  setFocusPolicy(Qt::WheelFocus);
}

PlotWidget::~PlotWidget() = default;

// ---------------------------------------------------------------------------------------------- series

int PlotWidget::addSeries(const QString& name, const QColor& color, Style style) {
  Series s;
  s.id = nextSeriesId_++;
  s.name = name;
  s.color = color.isValid() ? color : ThemeManager::instance().seriesColor(series_.size());
  s.style = style;
  series_.append(s);
  update();
  return s.id;
}

void PlotWidget::removeSeries(int id) {
  for (int i = 0; i < series_.size(); ++i) {
    if (series_[i].id == id) {
      series_.remove(i);
      update();
      return;
    }
  }
}

PlotWidget::Series* PlotWidget::findSeries(int id) {
  for (auto& s : series_)
    if (s.id == id) return &s;
  return nullptr;
}

const PlotWidget::Series* PlotWidget::findSeries(int id) const {
  for (const auto& s : series_)
    if (s.id == id) return &s;
  return nullptr;
}

void PlotWidget::setSeriesData(int id, const QVector<QPointF>& points) {
  Series* s = findSeries(id);
  if (!s) return;
  s->pts = points;
  bool sorted = true;
  for (int i = 1; i < s->pts.size(); ++i) {
    if (s->pts[i].x() < s->pts[i - 1].x()) {
      sorted = false;
      break;
    }
  }
  if (!sorted) std::stable_sort(s->pts.begin(), s->pts.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
  if (s->pts.size() > maxPoints_) s->pts.remove(0, s->pts.size() - maxPoints_);
  update();
}

void PlotWidget::appendPoint(int id, double x, double y) {
  Series* s = findSeries(id);
  if (!s) return;
  if (!s->pts.isEmpty() && x < s->pts.last().x()) x = s->pts.last().x();
  s->pts.append(QPointF(x, y));
  if (s->pts.size() > maxPoints_) {
    // drop 10 % at once to keep the amortised cost low
    const int drop = qMax(1, maxPoints_ / 10);
    s->pts.remove(0, qMin(drop, int(s->pts.size())));
  }
  update();
}

void PlotWidget::setSeriesVisible(int id, bool visible) {
  if (Series* s = findSeries(id)) {
    s->visible = visible;
    update();
  }
}

bool PlotWidget::isSeriesVisible(int id) const {
  const Series* s = findSeries(id);
  return s ? s->visible : false;
}

void PlotWidget::setSeriesStyle(int id, Style style) {
  if (Series* s = findSeries(id)) {
    s->style = style;
    update();
  }
}

void PlotWidget::setSeriesName(int id, const QString& name) {
  if (Series* s = findSeries(id)) {
    s->name = name;
    update();
  }
}

QString PlotWidget::seriesName(int id) const {
  const Series* s = findSeries(id);
  return s ? s->name : QString();
}

QColor PlotWidget::seriesColor(int id) const {
  const Series* s = findSeries(id);
  return s ? s->color : QColor();
}

int PlotWidget::seriesPointCount(int id) const {
  const Series* s = findSeries(id);
  return s ? s->pts.size() : 0;
}

QList<int> PlotWidget::seriesIds() const {
  QList<int> ids;
  for (const auto& s : series_) ids.append(s.id);
  return ids;
}

void PlotWidget::setMaxPoints(int perSeries) {
  maxPoints_ = qMax(16, perSeries);
  for (auto& s : series_)
    if (s.pts.size() > maxPoints_) s.pts.remove(0, s.pts.size() - maxPoints_);
  update();
}

void PlotWidget::setStacked(bool stacked) {
  stacked_ = stacked;
  update();
}

// ---------------------------------------------------------------------------------------------- axes

void PlotWidget::setTitle(const QString& title) {
  title_ = title;
  update();
}

void PlotWidget::setXLabel(const QString& label, const QString& unit) {
  xLabel_ = label;
  xUnit_ = unit;
  update();
}

void PlotWidget::setYLabel(const QString& label, const QString& unit) {
  yLabel_ = label;
  yUnit_ = unit;
  update();
}

void PlotWidget::setXAxisTime(bool timeFormat) {
  xTime_ = timeFormat;
  update();
}

void PlotWidget::setYRange(double minY, double maxY) {
  if (maxY <= minY) maxY = minY + 1.0;
  fixedY0_ = minY;
  fixedY1_ = maxY;
  autoY_ = false;
  update();
}

void PlotWidget::setAutoScaleY(bool enabled) {
  autoY_ = enabled;
  update();
}

void PlotWidget::setYIncludeZero(bool include) {
  yIncludeZero_ = include;
  update();
}

void PlotWidget::setXRange(double minX, double maxX) {
  if (maxX <= minX) maxX = minX + 1.0;
  zoomed_ = true;
  setView(minX, maxX);
}

void PlotWidget::resetZoom() {
  zoomed_ = false;
  update();
  Layout lay;
  computeLayout(&lay, rect());
  Q_EMIT viewRangeChanged(lay.x0, lay.x1);
}

void PlotWidget::setVisibleSpan(double seconds) {
  visibleSpan_ = qMax(0.0, seconds);
  update();
}

QRectF PlotWidget::viewRange() const {
  Layout lay;
  computeLayout(&lay, rect());
  return QRectF(lay.x0, lay.y0, lay.x1 - lay.x0, lay.y1 - lay.y0);
}

void PlotWidget::setView(double x0, double x1) {
  viewX0_ = x0;
  viewX1_ = x1;
  update();
  Q_EMIT viewRangeChanged(x0, x1);
}

// ---------------------------------------------------------------------------------------------- thresholds

int PlotWidget::addThreshold(double y, const QColor& color, const QString& label) {
  Threshold t;
  t.id = nextThresholdId_++;
  t.y = y;
  t.color = color;
  t.label = label;
  thresholds_.append(t);
  update();
  return t.id;
}

void PlotWidget::removeThreshold(int id) {
  for (int i = 0; i < thresholds_.size(); ++i) {
    if (thresholds_[i].id == id) {
      thresholds_.remove(i);
      update();
      return;
    }
  }
}

void PlotWidget::clearThresholds() {
  thresholds_.clear();
  update();
}

void PlotWidget::setLegendVisible(bool visible) {
  legend_ = visible;
  update();
}

void PlotWidget::setGridVisible(bool visible) {
  grid_ = visible;
  update();
}

void PlotWidget::setCrosshairEnabled(bool enabled) {
  crosshair_ = enabled;
  update();
}

void PlotWidget::clear() {
  for (auto& s : series_) s.pts.clear();
  zoomed_ = false;
  update();
}

void PlotWidget::clearAll() {
  series_.clear();
  thresholds_.clear();
  zoomed_ = false;
  update();
}

// ---------------------------------------------------------------------------------------------- export

QImage PlotWidget::renderToImage(const QSize& sizeIn) const {
  const QSize size = sizeIn.isValid() ? sizeIn : (this->size().isEmpty() ? QSize(800, 400) : this->size());
  QImage img(size, QImage::Format_ARGB32_Premultiplied);
  img.fill(ThemeManager::instance().background());
  QPainter p(&img);
  p.setFont(font());
  paintTo(p, QRectF(QPointF(0, 0), QSizeF(size)), false);
  return img;
}

bool PlotWidget::exportPng(const QString& path, const QSize& size) const { return renderToImage(size).save(path, "PNG"); }

// ---------------------------------------------------------------------------------------------- formatting

QString PlotWidget::formatTime(double seconds, bool withMillis) {
  const bool neg = seconds < 0;
  double s = std::fabs(seconds);
  const qint64 whole = qint64(std::floor(s));
  const int ms = int(std::lround((s - double(whole)) * 1000.0));
  const qint64 h = whole / 3600, m = (whole / 60) % 60, sec = whole % 60;
  QString out = QStringLiteral("%1%2:%3:%4")
                    .arg(neg ? QStringLiteral("-") : QString())
                    .arg(h, 2, 10, QLatin1Char('0'))
                    .arg(m, 2, 10, QLatin1Char('0'))
                    .arg(sec, 2, 10, QLatin1Char('0'));
  if (withMillis) out += QStringLiteral(".%1").arg(ms, 3, 10, QLatin1Char('0'));
  return out;
}

double PlotWidget::niceStep(double range, int targetTicks) {
  if (range <= 0 || targetTicks <= 0) return 1.0;
  const double raw = range / double(targetTicks);
  const double mag = std::pow(10.0, std::floor(std::log10(raw)));
  const double norm = raw / mag;
  double nice = 1;
  if (norm >= 5)
    nice = 10;
  else if (norm >= 2)
    nice = 5;
  else if (norm >= 1)
    nice = 2;
  return nice * mag;
}

QString PlotWidget::formatX(double x, double span) const {
  if (xTime_) return formatTime(x, span < 10.0);
  if (std::fabs(x) >= 1e5 || (std::fabs(x) < 1e-3 && x != 0)) return QString::number(x, 'g', 4);
  const int decimals = span < 1 ? 3 : (span < 10 ? 2 : (span < 100 ? 1 : 0));
  return QString::number(x, 'f', decimals);
}

QString PlotWidget::formatY(double y) const {
  if (yDecimals_ >= 0) return QString::number(y, 'f', yDecimals_);
  const double a = std::fabs(y);
  if (a >= 1e6 || (a < 1e-3 && y != 0)) return QString::number(y, 'g', 4);
  if (a >= 1000) return QString::number(y, 'f', 0);
  if (a >= 10) return QString::number(y, 'f', 1);
  return QString::number(y, 'f', 2);
}

// ---------------------------------------------------------------------------------------------- layout

void PlotWidget::dataRangeX(double* minX, double* maxX) const {
  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  for (const auto& s : series_) {
    if (!s.visible || s.pts.isEmpty()) continue;
    lo = qMin(lo, s.pts.first().x());
    hi = qMax(hi, s.pts.last().x());
  }
  if (!(lo < hi)) {
    if (std::isfinite(lo)) {
      hi = lo + 1.0;
    } else {
      lo = 0.0;
      hi = visibleSpan_ > 0 ? visibleSpan_ : 60.0;
    }
  }
  *minX = lo;
  *maxX = hi;
}

void PlotWidget::visibleYRange(const Layout& lay, double* y0, double* y1) const {
  if (!autoY_) {
    *y0 = fixedY0_;
    *y1 = fixedY1_;
    return;
  }
  double lo = std::numeric_limits<double>::infinity(), hi = -lo;
  if (stacked_) {
    // Stacked: estimate by summing per-series maxima in the view (upper bound) and 0 as minimum.
    double sum = 0;
    for (const auto& s : series_) {
      if (!s.visible || s.pts.isEmpty()) continue;
      auto it = std::lower_bound(s.pts.begin(), s.pts.end(), lay.x0, LessX());
      auto end = std::upper_bound(s.pts.begin(), s.pts.end(), lay.x1, LessX());
      if (it != s.pts.begin()) --it;
      double m = 0;
      for (; it != end; ++it) m = qMax(m, it->y());
      sum += m;
    }
    lo = 0;
    hi = sum;
  } else {
    for (const auto& s : series_) {
      if (!s.visible || s.pts.isEmpty()) continue;
      auto it = std::lower_bound(s.pts.begin(), s.pts.end(), lay.x0, LessX());
      auto end = std::upper_bound(s.pts.begin(), s.pts.end(), lay.x1, LessX());
      if (it != s.pts.begin()) --it;
      if (end != s.pts.end()) ++end;
      for (; it != end; ++it) {
        lo = qMin(lo, it->y());
        hi = qMax(hi, it->y());
      }
    }
  }
  for (const auto& t : thresholds_) {
    lo = qMin(lo, t.y);
    hi = qMax(hi, t.y);
  }
  if (!std::isfinite(lo) || !std::isfinite(hi)) {
    lo = 0;
    hi = 1;
  }
  if (yIncludeZero_) {
    lo = qMin(lo, 0.0);
    hi = qMax(hi, 0.0);
  }
  if (hi - lo < kEps) {
    hi = lo + (std::fabs(lo) > kEps ? std::fabs(lo) * 0.1 : 1.0);
  }
  const double pad = (hi - lo) * 0.08;
  *y0 = (yIncludeZero_ && lo >= 0) ? 0.0 : lo - pad;
  *y1 = hi + pad;
}

void PlotWidget::computeLayout(Layout* lay, const QRectF& area) const {
  const QFontMetrics fm(font());
  const int lineH = fm.height();
  double left = 8 + fm.horizontalAdvance(QStringLiteral("-00000.0")) + 4;
  if (!yLabel_.isEmpty()) left += lineH + 2;
  double bottom = lineH + 6 + (xLabel_.isEmpty() && xUnit_.isEmpty() ? 0 : lineH + 2);
  double top = title_.isEmpty() ? 8 : lineH + 8;
  double right = xTime_ ? fm.horizontalAdvance(QStringLiteral("00:00:00.000")) / 2.0 : 12;
  lay->plot = QRectF(area.left() + left, area.top() + top, qMax(10.0, area.width() - left - right),
                     qMax(10.0, area.height() - top - bottom));

  double dx0, dx1;
  dataRangeX(&dx0, &dx1);
  if (zoomed_) {
    lay->x0 = viewX0_;
    lay->x1 = viewX1_;
  } else if (visibleSpan_ > 0) {
    lay->x1 = dx1;
    lay->x0 = dx1 - visibleSpan_;
  } else {
    lay->x0 = dx0;
    lay->x1 = dx1;
  }
  if (lay->x1 - lay->x0 < kEps) lay->x1 = lay->x0 + 1.0;
  visibleYRange(*lay, &lay->y0, &lay->y1);
}

// ---------------------------------------------------------------------------------------------- painting

void PlotWidget::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), ThemeManager::instance().background());
  paintTo(p, rect(), true);
}

void PlotWidget::paintTo(QPainter& p, const QRectF& area, bool interactive) const {
  Layout lay;
  computeLayout(&lay, area);
  lastLayout_ = lay;
  const ThemeManager& th = ThemeManager::instance();

  p.setRenderHint(QPainter::Antialiasing, false);
  p.fillRect(lay.plot, th.isDark() ? th.background().darker(105) : th.background());
  if (!title_.isEmpty()) {
    p.setPen(th.foreground());
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    p.drawText(QRectF(area.left(), area.top(), area.width(), lay.plot.top() - area.top()), Qt::AlignCenter, title_);
    p.setFont(font());
  }
  drawGrid(p, lay);

  p.save();
  p.setClipRect(lay.plot.adjusted(0, -1, 0, 1));
  p.setRenderHint(QPainter::Antialiasing, true);
  if (stacked_) {
    drawStacked(p, lay);
  } else {
    for (const auto& s : series_)
      if (s.visible) drawSeries(p, lay, s);
  }
  drawThresholds(p, lay);
  p.restore();

  p.setPen(th.grid().darker(th.isDark() ? 80 : 120));
  p.drawRect(lay.plot);
  if (legend_) drawLegend(p, lay);
  if (interactive && hover_ && crosshair_ && lay.plot.contains(hoverPos_)) drawCrosshair(p, lay);
}

void PlotWidget::drawGrid(QPainter& p, const Layout& lay) const {
  const ThemeManager& th = ThemeManager::instance();
  const QFontMetrics fm(font());
  const QRectF& r = lay.plot;
  // Y ticks
  const int yTicks = qBound(2, int(r.height() / 36), 10);
  const double ys = niceStep(lay.y1 - lay.y0, yTicks);
  const double yStart = std::ceil(lay.y0 / ys) * ys;
  for (double y = yStart; y <= lay.y1 + kEps; y += ys) {
    const double py = r.bottom() - (y - lay.y0) / (lay.y1 - lay.y0) * r.height();
    if (grid_) {
      p.setPen(QPen(th.grid(), 1, Qt::DotLine));
      p.drawLine(QPointF(r.left(), py), QPointF(r.right(), py));
    }
    p.setPen(th.mutedForeground());
    p.drawText(QRectF(0, py - fm.height() / 2.0, r.left() - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
               formatY(std::fabs(y) < ys * 1e-6 ? 0.0 : y));
  }
  // X ticks
  const double span = lay.x1 - lay.x0;
  const int xTicks = qBound(2, int(r.width() / 90), 12);
  double xs = niceStep(span, xTicks);
  if (xTime_) {
    static const double steps[] = {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120,
                                   300,   600,   900,   1800, 3600, 7200, 10800, 21600, 43200, 86400};
    const double raw = span / xTicks;
    xs = steps[sizeof(steps) / sizeof(steps[0]) - 1];
    for (double st : steps) {
      if (st >= raw) {
        xs = st;
        break;
      }
    }
  }
  const double xStart = std::ceil(lay.x0 / xs) * xs;
  for (double x = xStart; x <= lay.x1 + kEps; x += xs) {
    const double px = r.left() + (x - lay.x0) / span * r.width();
    if (grid_) {
      p.setPen(QPen(th.grid(), 1, Qt::DotLine));
      p.drawLine(QPointF(px, r.top()), QPointF(px, r.bottom()));
    }
    p.setPen(th.mutedForeground());
    const QString label = formatX(x, span);
    const int w = fm.horizontalAdvance(label) + 8;
    p.drawText(QRectF(px - w / 2.0, r.bottom() + 3, w, fm.height()), Qt::AlignCenter, label);
  }
  // axis labels
  p.setPen(th.mutedForeground());
  if (!xLabel_.isEmpty() || !xUnit_.isEmpty()) {
    QString l = xLabel_;
    if (!xUnit_.isEmpty()) l += QStringLiteral(" [%1]").arg(xUnit_);
    p.drawText(QRectF(r.left(), r.bottom() + 3 + fm.height(), r.width(), fm.height()), Qt::AlignCenter, l);
  }
  if (!yLabel_.isEmpty() || !yUnit_.isEmpty()) {
    QString l = yLabel_;
    if (!yUnit_.isEmpty()) l += QStringLiteral(" [%1]").arg(yUnit_);
    p.save();
    p.translate(4 + fm.height() / 2.0, r.center().y());
    p.rotate(-90);
    p.drawText(QRectF(-r.height() / 2.0, -fm.height() / 2.0, r.height(), fm.height()), Qt::AlignCenter, l);
    p.restore();
  }
}

void PlotWidget::downsample(const Series& s, const Layout& lay, QVector<QPointF>* out) const {
  out->clear();
  if (s.pts.isEmpty()) return;
  const QRectF& r = lay.plot;
  const double span = lay.x1 - lay.x0;
  const double sx = r.width() / span;
  const double sy = r.height() / (lay.y1 - lay.y0);
  auto toPx = [&](const QPointF& pt) {
    return QPointF(r.left() + (pt.x() - lay.x0) * sx, r.bottom() - (pt.y() - lay.y0) * sy);
  };
  auto begin = std::lower_bound(s.pts.begin(), s.pts.end(), lay.x0, LessX());
  auto end = std::upper_bound(s.pts.begin(), s.pts.end(), lay.x1, LessX());
  if (begin != s.pts.begin()) --begin;  // one point outside on each side for continuity
  if (end != s.pts.end()) ++end;
  const int n = int(end - begin);
  const int width = qMax(1, int(r.width()));
  if (n <= width * 2) {
    out->reserve(n);
    for (auto it = begin; it != end; ++it) out->append(toPx(*it));
    return;
  }
  // bucket per pixel column: enter, min, max, leave
  out->reserve(width * 4 + 8);
  int curCol = std::numeric_limits<int>::min();
  double cMin = 0, cMax = 0, cFirst = 0, cLast = 0, cMinX = 0, cMaxX = 0;
  bool have = false;
  auto flush = [&]() {
    if (!have) return;
    const double px = r.left() + (curCol + 0.5);
    out->append(QPointF(px, r.bottom() - (cFirst - lay.y0) * sy));
    if (cMinX <= cMaxX) {
      out->append(QPointF(px, r.bottom() - (cMin - lay.y0) * sy));
      out->append(QPointF(px, r.bottom() - (cMax - lay.y0) * sy));
    } else {
      out->append(QPointF(px, r.bottom() - (cMax - lay.y0) * sy));
      out->append(QPointF(px, r.bottom() - (cMin - lay.y0) * sy));
    }
    out->append(QPointF(px, r.bottom() - (cLast - lay.y0) * sy));
  };
  for (auto it = begin; it != end; ++it) {
    const int col = int(std::floor((it->x() - lay.x0) * sx));
    if (col != curCol) {
      flush();
      curCol = col;
      cMin = cMax = cFirst = cLast = it->y();
      cMinX = cMaxX = it->x();
      have = true;
      continue;
    }
    const double y = it->y();
    if (y < cMin) {
      cMin = y;
      cMinX = it->x();
    }
    if (y > cMax) {
      cMax = y;
      cMaxX = it->x();
    }
    cLast = y;
  }
  flush();
}

void PlotWidget::drawSeries(QPainter& p, const Layout& lay, const Series& s) const {
  QVector<QPointF> poly;
  downsample(s, lay, &poly);
  if (poly.isEmpty()) return;
  const QRectF& r = lay.plot;
  switch (s.style) {
    case Style::Points: {
      p.setPen(Qt::NoPen);
      p.setBrush(s.color);
      for (const auto& pt : poly) p.drawEllipse(pt, 2.0, 2.0);
      break;
    }
    case Style::Steps: {
      QVector<QPointF> steps;
      steps.reserve(poly.size() * 2);
      for (int i = 0; i < poly.size(); ++i) {
        if (i > 0) steps.append(QPointF(poly[i].x(), poly[i - 1].y()));
        steps.append(poly[i]);
      }
      p.setPen(QPen(s.color, 1.5));
      p.setBrush(Qt::NoBrush);
      p.drawPolyline(steps.constData(), steps.size());
      break;
    }
    case Style::Area: {
      QPainterPath path;
      path.moveTo(poly.first().x(), r.bottom());
      for (const auto& pt : poly) path.lineTo(pt);
      path.lineTo(poly.last().x(), r.bottom());
      path.closeSubpath();
      QColor fill = s.color;
      fill.setAlpha(70);
      p.fillPath(path, fill);
      p.setPen(QPen(s.color, 1.5));
      p.setBrush(Qt::NoBrush);
      p.drawPolyline(poly.constData(), poly.size());
      break;
    }
    case Style::Line:
    default: {
      p.setPen(QPen(s.color, 1.5));
      p.setBrush(Qt::NoBrush);
      p.drawPolyline(poly.constData(), poly.size());
      if (poly.size() <= 40) {
        p.setBrush(s.color);
        p.setPen(Qt::NoPen);
        for (const auto& pt : poly) p.drawEllipse(pt, 2.0, 2.0);
      }
      break;
    }
  }
}

void PlotWidget::drawStacked(QPainter& p, const Layout& lay) const {
  const QRectF& r = lay.plot;
  const int width = qMax(1, int(r.width()));
  const double span = lay.x1 - lay.x0;
  const double sx = r.width() / span;
  const double sy = r.height() / (lay.y1 - lay.y0);
  QVector<double> base(width, 0.0);  // cumulative value below the current series, per column
  QVector<double> sum(width);
  QVector<int> cnt(width);
  QVector<QPointF> top(width);
  for (const auto& s : series_) {
    if (!s.visible || s.pts.isEmpty()) continue;
    std::fill(sum.begin(), sum.end(), 0.0);
    std::fill(cnt.begin(), cnt.end(), 0);
    auto begin = std::lower_bound(s.pts.begin(), s.pts.end(), lay.x0, LessX());
    auto end = std::upper_bound(s.pts.begin(), s.pts.end(), lay.x1, LessX());
    double hold = (begin != s.pts.begin()) ? (begin - 1)->y() : (begin != end ? begin->y() : 0.0);
    for (auto it = begin; it != end; ++it) {
      const int c = qBound(0, int((it->x() - lay.x0) * sx), width - 1);
      sum[c] += it->y();
      cnt[c]++;
    }
    // polygon: top edge = base + value (mean per column, hold last value in empty columns), bottom edge = base
    QPainterPath poly;
    for (int c = 0; c < width; ++c) {
      if (cnt[c] > 0) hold = sum[c] / cnt[c];
      top[c] = QPointF(r.left() + c + 0.5, r.bottom() - (base[c] + hold - lay.y0) * sy);
      if (c == 0)
        poly.moveTo(top[c]);
      else
        poly.lineTo(top[c]);
    }
    for (int c = width - 1; c >= 0; --c) poly.lineTo(QPointF(r.left() + c + 0.5, r.bottom() - (base[c] - lay.y0) * sy));
    poly.closeSubpath();
    QColor fill = s.color;
    fill.setAlpha(110);
    p.fillPath(poly, fill);
    p.setPen(QPen(s.color, 1.2));
    p.setBrush(Qt::NoBrush);
    p.drawPolyline(top.constData(), top.size());
    for (int c = 0; c < width; ++c) base[c] = lay.y0 + (r.bottom() - top[c].y()) / sy;
  }
}

void PlotWidget::drawThresholds(QPainter& p, const Layout& lay) const {
  const QRectF& r = lay.plot;
  const QFontMetrics fm(font());
  for (const auto& t : thresholds_) {
    if (t.y < lay.y0 || t.y > lay.y1) continue;
    const double py = r.bottom() - (t.y - lay.y0) / (lay.y1 - lay.y0) * r.height();
    p.setPen(QPen(t.color, 1.2, Qt::DashLine));
    p.drawLine(QPointF(r.left(), py), QPointF(r.right(), py));
    if (!t.label.isEmpty()) {
      p.setPen(t.color);
      p.drawText(QRectF(r.left() + 6, py - fm.height() - 1, r.width() - 12, fm.height()), Qt::AlignLeft | Qt::AlignBottom,
                 t.label);
    }
  }
}

void PlotWidget::drawLegend(QPainter& p, const Layout& lay) const {
  int visible = 0;
  for (const auto& s : series_)
    if (s.visible) ++visible;
  if (visible == 0) return;
  const ThemeManager& th = ThemeManager::instance();
  const QFontMetrics fm(font());
  int w = 0;
  QStringList labels;
  for (const auto& s : series_) {
    if (!s.visible) continue;
    QString l = s.name;
    if (legendLastValue_ && !s.pts.isEmpty()) {
      l += QStringLiteral(": %1").arg(formatY(s.pts.last().y()));
      if (!yUnit_.isEmpty()) l += QLatin1Char(' ') + yUnit_;
    }
    labels << l;
    w = qMax(w, fm.horizontalAdvance(l));
  }
  const int rowH = fm.height() + 2;
  const int maxRows = qMax(1, int((lay.plot.height() - 8) / rowH));
  const int rows = qMin(int(labels.size()), maxRows);
  const QRectF box(lay.plot.right() - w - 30, lay.plot.top() + 4, w + 26, rows * rowH + 6);
  QColor bg = th.panel();
  bg.setAlpha(200);
  p.setPen(th.grid());
  p.setBrush(bg);
  p.drawRoundedRect(box, 3, 3);
  int i = 0;
  int li = 0;
  for (const auto& s : series_) {
    if (!s.visible) continue;
    if (i >= rows) break;
    const double y = box.top() + 3 + i * rowH;
    p.fillRect(QRectF(box.left() + 6, y + rowH / 2.0 - 2, 12, 4), s.color);
    p.setPen(th.foreground());
    p.drawText(QRectF(box.left() + 22, y, w + 4, rowH), Qt::AlignLeft | Qt::AlignVCenter, labels[li]);
    ++i;
    ++li;
  }
}

void PlotWidget::drawCrosshair(QPainter& p, const Layout& lay) const {
  const ThemeManager& th = ThemeManager::instance();
  const QRectF& r = lay.plot;
  const double x = lay.x0 + (hoverPos_.x() - r.left()) / r.width() * (lay.x1 - lay.x0);
  p.setPen(QPen(th.mutedForeground(), 1, Qt::DashLine));
  p.drawLine(QPointF(hoverPos_.x(), r.top()), QPointF(hoverPos_.x(), r.bottom()));
  p.drawLine(QPointF(r.left(), hoverPos_.y()), QPointF(r.right(), hoverPos_.y()));
  // nearest values
  QStringList lines;
  lines << formatX(x, lay.x1 - lay.x0) + (xUnit_.isEmpty() || xTime_ ? QString() : QLatin1Char(' ') + xUnit_);
  for (const auto& s : series_) {
    if (!s.visible || s.pts.isEmpty()) continue;
    auto it = std::lower_bound(s.pts.begin(), s.pts.end(), x, LessX());
    if (it == s.pts.end()) --it;
    if (it != s.pts.begin() && std::fabs((it - 1)->x() - x) < std::fabs(it->x() - x)) --it;
    const double py = r.bottom() - (it->y() - lay.y0) / (lay.y1 - lay.y0) * r.height();
    p.setPen(QPen(s.color, 1.5));
    p.setBrush(th.background());
    p.drawEllipse(QPointF(r.left() + (it->x() - lay.x0) / (lay.x1 - lay.x0) * r.width(), py), 3.5, 3.5);
    lines << QStringLiteral("%1: %2 %3").arg(s.name, formatY(it->y()), yUnit_).trimmed();
  }
  const QFontMetrics fm(font());
  int w = 0;
  for (const auto& l : lines) w = qMax(w, fm.horizontalAdvance(l));
  const int h = int(lines.size()) * fm.height() + 6;
  QPointF pos = hoverPos_ + QPointF(14, 10);
  if (pos.x() + w + 10 > r.right()) pos.setX(hoverPos_.x() - w - 24);
  if (pos.y() + h > r.bottom()) pos.setY(hoverPos_.y() - h - 10);
  const QRectF box(pos, QSizeF(w + 10, h));
  QColor bg = th.panel();
  bg.setAlpha(230);
  p.setPen(th.grid());
  p.setBrush(bg);
  p.drawRoundedRect(box, 3, 3);
  p.setPen(th.foreground());
  for (int i = 0; i < lines.size(); ++i)
    p.drawText(QRectF(box.left() + 5, box.top() + 3 + i * fm.height(), w, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
               lines[i]);
}

// ---------------------------------------------------------------------------------------------- interaction

void PlotWidget::mousePressEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton && lastLayout_.plot.contains(compat::pos(e))) {
    dragging_ = true;
    dragStart_ = compat::pos(e);
    dragX0_ = lastLayout_.x0;
    dragX1_ = lastLayout_.x1;
    setCursor(Qt::ClosedHandCursor);
  }
  QWidget::mousePressEvent(e);
}

void PlotWidget::mouseMoveEvent(QMouseEvent* e) {
  const QPointF pos = compat::pos(e);
  if (dragging_) {
    const double dxPx = pos.x() - dragStart_.x();
    const double span = dragX1_ - dragX0_;
    const double dx = -dxPx / qMax(1.0, lastLayout_.plot.width()) * span;
    zoomed_ = true;
    setView(dragX0_ + dx, dragX1_ + dx);
    return;
  }
  hover_ = true;
  hoverPos_ = pos;
  if (lastLayout_.plot.contains(pos)) {
    const Layout& lay = lastLayout_;
    const double x = lay.x0 + (pos.x() - lay.plot.left()) / lay.plot.width() * (lay.x1 - lay.x0);
    // Q_EMIT nearest point of the first visible series
    for (const auto& s : series_) {
      if (!s.visible || s.pts.isEmpty()) continue;
      auto it = std::lower_bound(s.pts.begin(), s.pts.end(), x, LessX());
      if (it == s.pts.end()) --it;
      Q_EMIT pointHovered(s.id, it->x(), it->y());
      break;
    }
  }
  update();
}

void PlotWidget::mouseReleaseEvent(QMouseEvent* e) {
  if (dragging_ && e->button() == Qt::LeftButton) {
    dragging_ = false;
    setCursor(Qt::ArrowCursor);
    const QPointF pos = compat::pos(e);
    if ((pos - dragStart_).manhattanLength() < 3 && lastLayout_.plot.contains(pos)) {
      const Layout& lay = lastLayout_;
      const double x = lay.x0 + (pos.x() - lay.plot.left()) / lay.plot.width() * (lay.x1 - lay.x0);
      const double y = lay.y1 - (pos.y() - lay.plot.top()) / lay.plot.height() * (lay.y1 - lay.y0);
      Q_EMIT clicked(x, y);
    }
  }
  QWidget::mouseReleaseEvent(e);
}

void PlotWidget::mouseDoubleClickEvent(QMouseEvent* e) {
  if (e->button() == Qt::LeftButton) resetZoom();
  QWidget::mouseDoubleClickEvent(e);
}

void PlotWidget::wheelEvent(QWheelEvent* e) {
  const QPointF pos = compat::pos(e);
  if (!lastLayout_.plot.contains(pos)) {
    e->ignore();
    return;
  }
  const int delta = e->angleDelta().y();
  if (delta == 0) return;
  const double factor = delta > 0 ? 1.0 / 1.25 : 1.25;
  const Layout& lay = lastLayout_;
  const double xAt = lay.x0 + (pos.x() - lay.plot.left()) / lay.plot.width() * (lay.x1 - lay.x0);
  double nx0 = xAt - (xAt - lay.x0) * factor;
  double nx1 = xAt + (lay.x1 - xAt) * factor;
  double d0, d1;
  dataRangeX(&d0, &d1);
  const double fullSpan = qMax(d1 - d0, 1e-6);
  if (nx1 - nx0 >= fullSpan * 1.0001 && factor > 1.0) {
    resetZoom();
  } else {
    zoomed_ = true;
    setView(nx0, nx1);
  }
  e->accept();
}

void PlotWidget::leaveEvent(QEvent* e) {
  hover_ = false;
  update();
  QWidget::leaveEvent(e);
}

}  // namespace mats::gui
