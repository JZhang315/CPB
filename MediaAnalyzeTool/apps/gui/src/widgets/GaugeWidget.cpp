#include "widgets/GaugeWidget.h"

#include <QPainter>
#include <QPainterPath>
#include <QtMath>
#include <cmath>

#include "app/ThemeManager.h"

namespace mats::gui {

GaugeWidget::GaugeWidget(QWidget* parent) : QWidget(parent) {
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString&) { update(); });
}

void GaugeWidget::setTitle(const QString& title) {
  title_ = title;
  update();
}

void GaugeWidget::setUnit(const QString& unit) {
  unit_ = unit;
  update();
}

void GaugeWidget::setRange(double minValue, double maxValue) {
  min_ = minValue;
  max_ = maxValue > minValue ? maxValue : minValue + 1.0;
  update();
}

void GaugeWidget::setZones(double warningFrom, double errorFrom) {
  warn_ = warningFrom;
  error_ = errorFrom;
  update();
}

void GaugeWidget::setDecimals(int decimals) {
  decimals_ = qBound(0, decimals, 6);
  update();
}

void GaugeWidget::setValue(double v) {
  value_ = v;
  if (!hasValue_) {
    obsMin_ = obsMax_ = v;
    hasValue_ = true;
  } else {
    obsMin_ = qMin(obsMin_, v);
    obsMax_ = qMax(obsMax_, v);
  }
  update();
}

void GaugeWidget::resetMinMax() {
  hasValue_ = false;
  obsMin_ = obsMax_ = value_;
  update();
}

QColor GaugeWidget::colorFor(double v) const {
  const ThemeManager& tm = ThemeManager::instance();
  if (v >= error_) return tm.error();
  if (v >= warn_) return tm.warning();
  return tm.ok();
}

void GaugeWidget::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, true);
  const ThemeManager& tm = ThemeManager::instance();
  const int titleH = title_.isEmpty() ? 0 : fontMetrics().height() + 4;
  const int captionH = fontMetrics().height() + 4;
  const double availW = width() - 16.0;
  const double availH = height() - titleH - captionH - 8.0;
  const double radius = qMax(10.0, qMin(availW / 2.0, availH));
  const QPointF center(width() / 2.0, titleH + 4 + radius);
  const double thick = qMax(6.0, radius * 0.22);
  const QRectF arcRect(center.x() - radius + thick / 2, center.y() - radius + thick / 2, 2 * radius - thick, 2 * radius - thick);
  auto angleOf = [this](double v) {  // 180 deg (left) .. 0 deg (right)
    const double f = qBound(0.0, (v - min_) / (max_ - min_), 1.0);
    return 180.0 - 180.0 * f;
  };
  if (!title_.isEmpty()) {
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    p.setPen(tm.foreground());
    p.drawText(QRect(0, 2, width(), titleH), Qt::AlignCenter, title_);
    p.setFont(font());
  }
  // background track with zone tint
  p.setPen(QPen(tm.grid(), thick, Qt::SolidLine, Qt::FlatCap));
  p.drawArc(arcRect, 0, 180 * 16);
  auto zone = [&](double from, double to, QColor c) {
    from = qBound(min_, from, max_);
    to = qBound(min_, to, max_);
    if (to <= from) return;
    c.setAlpha(70);
    p.setPen(QPen(c, thick * 0.35, Qt::SolidLine, Qt::FlatCap));
    const double a0 = angleOf(from), a1 = angleOf(to);
    const QRectF outer = arcRect.adjusted(-thick * 0.55, -thick * 0.55, thick * 0.55, thick * 0.55);
    p.drawArc(outer, int(a1 * 16), int((a0 - a1) * 16));
  };
  zone(min_, warn_, tm.ok());
  zone(warn_, error_, tm.warning());
  zone(error_, max_, tm.error());
  // value arc
  if (hasValue_) {
    p.setPen(QPen(colorFor(value_), thick, Qt::SolidLine, Qt::FlatCap));
    const double a = angleOf(value_);
    p.drawArc(arcRect, int(a * 16), int((180.0 - a) * 16));
    // min / max ticks
    p.setPen(QPen(tm.foreground(), 2));
    for (double m : {obsMin_, obsMax_}) {
      const double rad = qDegreesToRadians(angleOf(m));
      const QPointF dir(std::cos(rad), -std::sin(rad));
      p.drawLine(center + dir * (radius - thick - 2), center + dir * (radius + 2));
    }
  }
  // scale labels
  p.setPen(tm.mutedForeground());
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.8);
  p.setFont(small);
  for (int i = 0; i <= 4; ++i) {
    const double v = min_ + (max_ - min_) * i / 4.0;
    const double rad = qDegreesToRadians(angleOf(v));
    const QPointF pt = center + QPointF(std::cos(rad), -std::sin(rad)) * (radius - thick - 12);
    p.drawText(QRectF(pt.x() - 16, pt.y() - 8, 32, 16), Qt::AlignCenter, QString::number(v, 'f', 0));
  }
  // value text
  QFont big = font();
  big.setBold(true);
  big.setPointSizeF(qMax(8.0, radius / 5.0));
  p.setFont(big);
  p.setPen(tm.foreground());
  p.drawText(QRectF(center.x() - radius, center.y() - radius * 0.45, 2 * radius, radius * 0.45), Qt::AlignCenter,
             hasValue_ ? QStringLiteral("%1 %2").arg(value_, 0, 'f', decimals_).arg(unit_) : QStringLiteral("-"));
  p.setFont(font());
  p.setPen(tm.mutedForeground());
  p.drawText(QRect(0, int(center.y()) + 4, width(), captionH), Qt::AlignCenter,
             hasValue_ ? tr("Min: %1 %3  Max: %2 %3").arg(obsMin_, 0, 'f', decimals_).arg(obsMax_, 0, 'f', decimals_).arg(unit_) : QString());
}

}  // namespace mats::gui
