#include "widgets/TimelineWidget.h"

#include <QFontMetrics>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <QWheelEvent>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "widgets/PlotWidget.h"

namespace mats::gui {

namespace {
constexpr int kAxisHeight = 20;
}

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void TimelineWidget::setDuration(double seconds) {
  duration_ = qMax(0.0, seconds);
  update();
}

int TimelineWidget::addLane(const QString& name) {
  lanes_ << name;
  const QFontMetrics fm(font());
  labelWidth_ = qMax(labelWidth_, fm.horizontalAdvance(name) + 12);
  updateGeometry();
  update();
  return lanes_.size() - 1;
}

int TimelineWidget::laneIndex(const QString& name) const { return lanes_.indexOf(name); }

void TimelineWidget::setLanes(const QStringList& names) {
  lanes_.clear();
  labelWidth_ = 70;
  for (const auto& n : names) addLane(n);
}

void TimelineWidget::addSegment(const QString& lane, double start, double end, const QColor& color, const QString& tooltip) {
  int idx = laneIndex(lane);
  if (idx < 0) idx = addLane(lane);
  addSegment(idx, start, end, color, tooltip);
}

void TimelineWidget::addSegment(int lane, double start, double end, const QColor& color, const QString& tooltip) {
  if (lane < 0 || lane >= lanes_.size()) return;
  Segment s;
  s.lane = lane;
  s.start = qMin(start, end);
  s.end = qMax(start, end);
  s.color = color;
  s.tooltip = tooltip;
  segments_.append(s);
  if (duration_ < s.end) duration_ = s.end;
  update();
}

void TimelineWidget::clearSegments() {
  segments_.clear();
  update();
}

void TimelineWidget::setLaneHeight(int px) {
  laneHeight_ = qBound(8, px, 60);
  updateGeometry();
  update();
}

void TimelineWidget::setVisibleRange(double start, double end) {
  if (end <= start) return;
  view0_ = qMax(0.0, start);
  view1_ = qMin(duration_ > 0 ? duration_ : end, end);
  if (view1_ - view0_ < 1e-3) view1_ = view0_ + 1e-3;
  update();
  Q_EMIT visibleRangeChanged(view0_, view1_);
}

void TimelineWidget::resetZoom() {
  view0_ = 0;
  view1_ = 0;
  update();
  Q_EMIT visibleRangeChanged(0, duration_);
}

void TimelineWidget::setPosition(double seconds) {
  position_ = qBound(0.0, seconds, qMax(duration_, seconds));
  update();
}

QSize TimelineWidget::sizeHint() const { return QSize(600, kAxisHeight + qMax(1, int(lanes_.size())) * laneHeight_ + 6); }

QSize TimelineWidget::minimumSizeHint() const { return QSize(200, kAxisHeight + qMax(1, int(lanes_.size())) * laneHeight_ + 6); }

QRectF TimelineWidget::laneArea() const {
  return QRectF(labelWidth_, kAxisHeight, qMax(1, width() - labelWidth_ - 8), qMax(1, int(lanes_.size())) * laneHeight_);
}

double TimelineWidget::xToTime(double x) const {
  const QRectF a = laneArea();
  const double v0 = view0_, v1 = view1_ > 0 ? view1_ : qMax(duration_, 1e-3);
  return v0 + (x - a.left()) / a.width() * (v1 - v0);
}

double TimelineWidget::timeToX(double t) const {
  const QRectF a = laneArea();
  const double v0 = view0_, v1 = view1_ > 0 ? view1_ : qMax(duration_, 1e-3);
  return a.left() + (t - v0) / (v1 - v0) * a.width();
}

int TimelineWidget::laneAt(double y) const {
  const QRectF a = laneArea();
  if (y < a.top() || y > a.bottom()) return -1;
  const int lane = int((y - a.top()) / laneHeight_);
  return lane < lanes_.size() ? lane : -1;
}

const TimelineWidget::Segment* TimelineWidget::segmentAt(const QPointF& pos) const {
  const int lane = laneAt(pos.y());
  if (lane < 0) return nullptr;
  const double t = xToTime(pos.x());
  const double tol = (xToTime(pos.x() + 2) - t);
  for (int i = int(segments_.size()) - 1; i >= 0; --i) {
    const Segment& s = segments_[i];
    if (s.lane == lane && t >= s.start - tol && t <= s.end + tol) return &s;
  }
  return nullptr;
}

void TimelineWidget::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& th = ThemeManager::instance();
  p.fillRect(rect(), th.panel());
  const QRectF a = laneArea();
  const QFontMetrics fm(font());
  const double v0 = view0_, v1 = view1_ > 0 ? view1_ : qMax(duration_, 1e-3);

  // lanes background + labels
  for (int i = 0; i < qMax(1, int(lanes_.size())); ++i) {
    const QRectF lr(a.left(), a.top() + i * laneHeight_, a.width(), laneHeight_);
    p.fillRect(lr, (i % 2) ? th.background() : th.background().lighter(th.isDark() ? 108 : 98));
    p.setPen(th.mutedForeground());
    if (i < lanes_.size())
      p.drawText(QRectF(4, lr.top(), labelWidth_ - 8, laneHeight_), Qt::AlignLeft | Qt::AlignVCenter, lanes_[i]);
  }
  // axis ticks
  const double span = v1 - v0;
  static const double steps[] = {0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200};
  double step = steps[sizeof(steps) / sizeof(steps[0]) - 1];
  const double raw = span / qMax(2, int(a.width() / 90));
  for (double s : steps) {
    if (s >= raw) {
      step = s;
      break;
    }
  }
  p.setPen(th.grid());
  p.drawLine(QPointF(a.left(), kAxisHeight - 1), QPointF(a.right(), kAxisHeight - 1));
  for (double t = std::ceil(v0 / step) * step; t <= v1 + 1e-9; t += step) {
    const double x = timeToX(t);
    p.setPen(th.grid());
    p.drawLine(QPointF(x, kAxisHeight - 5), QPointF(x, a.bottom()));
    p.setPen(th.mutedForeground());
    const QString label = PlotWidget::formatTime(t, span < 5);
    p.drawText(QRectF(x - 40, 2, 80, fm.height()), Qt::AlignCenter, label);
  }
  // segments
  p.setPen(Qt::NoPen);
  for (const Segment& s : segments_) {
    if (s.end < v0 || s.start > v1) continue;
    const double x0 = qMax(a.left(), timeToX(s.start));
    const double x1 = qMin(a.right(), timeToX(s.end));
    const QRectF r(x0, a.top() + s.lane * laneHeight_ + 2, qMax(1.5, x1 - x0), laneHeight_ - 4);
    p.setBrush(s.color);
    p.drawRoundedRect(r, 2, 2);
  }
  // playhead
  if (duration_ > 0 && position_ >= v0 && position_ <= v1) {
    const double x = timeToX(position_);
    p.setPen(QPen(th.accent(), 2));
    p.drawLine(QPointF(x, 2), QPointF(x, a.bottom()));
    p.setBrush(th.accent());
    p.setPen(Qt::NoPen);
    QPolygonF tri;
    tri << QPointF(x - 5, 2) << QPointF(x + 5, 2) << QPointF(x, 9);
    p.drawPolygon(tri);
  }
  p.setPen(th.grid());
  p.setBrush(Qt::NoBrush);
  p.drawRect(a);
}

void TimelineWidget::mousePressEvent(QMouseEvent* e) {
  const QPointF pos = compat::pos(e);
  if (e->button() == Qt::LeftButton && laneArea().contains(pos)) {
    if (const Segment* s = segmentAt(pos)) Q_EMIT segmentClicked(s->lane, s->start, s->end);
    const double t = qBound(0.0, xToTime(pos.x()), qMax(duration_, 0.0));
    setPosition(t);
    Q_EMIT positionClicked(t);
  } else if (e->button() == Qt::MiddleButton) {
    dragging_ = true;
    dragStart_ = pos;
    dragView0_ = view0_;
    dragView1_ = view1_ > 0 ? view1_ : duration_;
  }
  QWidget::mousePressEvent(e);
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* e) {
  if (dragging_) {
    const QRectF a = laneArea();
    const double dt = -(compat::pos(e).x() - dragStart_.x()) / a.width() * (dragView1_ - dragView0_);
    double n0 = dragView0_ + dt, n1 = dragView1_ + dt;
    if (n0 < 0) {
      n1 -= n0;
      n0 = 0;
    }
    if (n1 > duration_) {
      n0 -= n1 - duration_;
      n1 = duration_;
    }
    setVisibleRange(qMax(0.0, n0), n1);
  }
  QWidget::mouseMoveEvent(e);
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent* e) {
  dragging_ = false;
  QWidget::mouseReleaseEvent(e);
}

void TimelineWidget::wheelEvent(QWheelEvent* e) {
  const int delta = e->angleDelta().y();
  if (delta == 0 || duration_ <= 0) return;
  const QPointF pos = compat::pos(e);
  const double at = xToTime(pos.x());
  const double v0 = view0_, v1 = view1_ > 0 ? view1_ : duration_;
  const double factor = delta > 0 ? 1.0 / 1.25 : 1.25;
  double n0 = at - (at - v0) * factor, n1 = at + (v1 - at) * factor;
  if (n1 - n0 >= duration_) {
    resetZoom();
  } else {
    if (n0 < 0) n0 = 0;
    if (n1 > duration_) n1 = duration_;
    setVisibleRange(n0, n1);
  }
  e->accept();
}

bool TimelineWidget::event(QEvent* e) {
  if (e->type() == QEvent::ToolTip) {
    auto* he = static_cast<QHelpEvent*>(e);
    if (const Segment* s = segmentAt(QPointF(he->pos()))) {
      QString text = s->tooltip;
      if (text.isEmpty()) text = lanes_.value(s->lane);
      text += QStringLiteral("\n%1 - %2 (%3 s)")
                  .arg(PlotWidget::formatTime(s->start, true), PlotWidget::formatTime(s->end, true),
                       QString::number(s->end - s->start, 'f', 2));
      QToolTip::showText(he->globalPos(), text, this);
    } else {
      QToolTip::showText(he->globalPos(), PlotWidget::formatTime(xToTime(he->pos().x()), true), this);
    }
    return true;
  }
  return QWidget::event(e);
}

}  // namespace mats::gui
