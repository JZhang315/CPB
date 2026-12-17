#include "widgets/HistogramWidget.h"

#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>
#include <cmath>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"

namespace mats::gui {

HistogramWidget::HistogramWidget(QWidget* parent) : QWidget(parent) {
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void HistogramWidget::setBins(const QVector<Bin>& bins) {
  bins_ = bins;
  if (hover_ >= bins_.size()) hover_ = -1;
  update();
}

void HistogramWidget::clear() {
  bins_.clear();
  hover_ = -1;
  update();
}

void HistogramWidget::setTitle(const QString& title) {
  title_ = title;
  update();
}

void HistogramWidget::setPlaceholderText(const QString& text) {
  placeholder_ = text;
  update();
}

void HistogramWidget::setLogScale(bool log) {
  log_ = log;
  update();
}

void HistogramWidget::setBarColor(const QColor& color) {
  barColor_ = color;
  update();
}

QRectF HistogramWidget::plotRect() const {
  const QFontMetrics fm = fontMetrics();
  const double top = (title_.isEmpty() ? 4.0 : fm.height() + 6.0);
  const double left = fm.horizontalAdvance(QStringLiteral("00000")) + 8.0;
  const double bottom = fm.height() + 6.0;
  return QRectF(left, top, qMax(10.0, width() - left - 6.0), qMax(10.0, height() - top - bottom));
}

int HistogramWidget::binAt(double x) const {
  const QRectF r = plotRect();
  if (bins_.isEmpty() || x < r.left() || x >= r.right()) return -1;
  const int i = int((x - r.left()) / (r.width() / bins_.size()));
  return i >= 0 && i < bins_.size() ? i : -1;
}

void HistogramWidget::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing, false);
  const ThemeManager& tm = ThemeManager::instance();
  p.fillRect(rect(), tm.background());
  const QFontMetrics fm = fontMetrics();
  if (!title_.isEmpty()) {
    QFont f = font();
    f.setBold(true);
    p.setFont(f);
    p.setPen(tm.foreground());
    p.drawText(QRect(4, 2, width() - 8, fm.height() + 2), Qt::AlignLeft | Qt::AlignVCenter, title_);
    p.setFont(font());
  }
  const QRectF r = plotRect();
  double maxCount = 0;
  for (const Bin& b : bins_) maxCount = qMax(maxCount, b.count);
  p.setPen(tm.grid());
  p.drawLine(QPointF(r.left(), r.bottom()), QPointF(r.right(), r.bottom()));
  p.drawLine(QPointF(r.left(), r.top()), QPointF(r.left(), r.bottom()));
  if (bins_.isEmpty() || maxCount <= 0) {
    p.setPen(tm.mutedForeground());
    p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, placeholder_.isEmpty() ? tr("No data") : placeholder_);
    return;
  }
  auto scaled = [this](double v) { return log_ ? std::log10(1.0 + v) : v; };
  const double top = scaled(maxCount);
  // y axis: max label + mid grid line
  p.setPen(tm.mutedForeground());
  const QString maxLabel = maxCount >= 1e6 ? QString::number(maxCount / 1e6, 'f', 1) + QLatin1Char('M')
                           : maxCount >= 1e4 ? QString::number(maxCount / 1e3, 'f', 0) + QLatin1Char('k')
                                             : QString::number(maxCount, 'f', 0);
  p.drawText(QRectF(0, r.top() - fm.height() / 2.0, r.left() - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter, maxLabel);
  p.drawText(QRectF(0, r.bottom() - fm.height() / 2.0, r.left() - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter,
             QStringLiteral("0"));
  if (log_) p.drawText(QRectF(0, r.center().y() - fm.height() / 2.0, r.left() - 4, fm.height()), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("log"));
  QPen gridPen(tm.grid());
  gridPen.setStyle(Qt::DotLine);
  p.setPen(gridPen);
  p.drawLine(QPointF(r.left(), r.top()), QPointF(r.right(), r.top()));
  p.drawLine(QPointF(r.left(), r.center().y()), QPointF(r.right(), r.center().y()));

  const double bw = r.width() / double(bins_.size());
  const QColor def = barColor_.isValid() ? barColor_ : tm.accent();
  for (int i = 0; i < bins_.size(); ++i) {
    const Bin& b = bins_[i];
    if (b.count <= 0) continue;
    const double h = r.height() * scaled(b.count) / top;
    QColor c = b.color.isValid() ? b.color : def;
    if (i == hover_) c = c.lighter(130);
    const double gap = bw > 6 ? qMin(3.0, bw * 0.15) : 0.0;
    p.fillRect(QRectF(r.left() + i * bw + gap / 2, r.bottom() - h, qMax(1.0, bw - gap), h), c);
  }
  // x labels, thinned so they do not overlap
  int maxLabelW = 8;
  for (const Bin& b : bins_) maxLabelW = qMax(maxLabelW, fm.horizontalAdvance(b.label) + 6);
  const int step = qMax(1, int(std::ceil(maxLabelW / qMax(1.0, bw))));
  p.setPen(tm.mutedForeground());
  for (int i = 0; i < bins_.size(); i += step) {
    const double cx = r.left() + (i + 0.5) * bw;
    p.drawText(QRectF(cx - maxLabelW / 2.0, r.bottom() + 2, maxLabelW, fm.height() + 2), Qt::AlignHCenter | Qt::AlignTop,
               bins_[i].label);
  }
}

void HistogramWidget::mouseMoveEvent(QMouseEvent* e) {
  const QPointF pos = compat::pos(e);
  const int i = binAt(pos.x());
  if (i != hover_) {
    hover_ = i;
    update();
  }
  if (i >= 0) {
    const Bin& b = bins_[i];
    const QString tip = b.tooltip.isEmpty() ? QStringLiteral("%1: %2").arg(b.label).arg(b.count, 0, 'f', 0) : b.tooltip;
    QToolTip::showText(compat::globalPos(e).toPoint(), tip, this);
  } else {
    QToolTip::hideText();
  }
}

void HistogramWidget::leaveEvent(QEvent* e) {
  hover_ = -1;
  update();
  QWidget::leaveEvent(e);
}

}  // namespace mats::gui
