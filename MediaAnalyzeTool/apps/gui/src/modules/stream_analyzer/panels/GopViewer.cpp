#include "modules/stream_analyzer/panels/GopViewer.h"

#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "modules/stream_analyzer/panels/PanelUtil.h"
#include "widgets/PlotWidget.h"

namespace mats::gui::sa {

namespace {
QColor typeColor(char t) {
  switch (t) {
    case 'I': return QColor(0xef, 0x44, 0x44);
    case 'P': return QColor(0x63, 0x66, 0xf1);
    case 'B': return QColor(0x22, 0xc5, 0x5e);
    default: break;
  }
  return QColor(0x9c, 0xa3, 0xaf);
}

QString formatSize(double bytes) {
  if (bytes >= 1024.0) return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
  return QStringLiteral("%1 byte").arg(bytes, 0, 'f', 0);
}

constexpr int kLeft = 64, kRight = 12, kTop = 56, kBottom = 46;
constexpr double kBarStep = 7.0;
}  // namespace

// ------------------------------------------------------------------------------------------- chart

GopChart::GopChart(QWidget* parent) : QWidget(parent) { setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding); }

void GopChart::setPictures(const QVector<GopPicture>& pictures, bool presentationOrder, double frameRate, const QString& title) {
  all_ = pictures;
  presentation_ = presentationOrder;
  frameRate_ = frameRate > 0 ? frameRate : 25.0;
  title_ = title;
  fit();
  update();
}

void GopChart::resizeEvent(QResizeEvent*) { fit(); }

void GopChart::fit() {
  const int capacity = qMax(1, int((width() - kLeft - kRight) / kBarStep));
  // Start the window on a random access point so the first group is complete when possible.
  int start = qMax(0, int(all_.size()) - capacity);
  for (int i = start; i < all_.size() && i < start + capacity / 3; ++i)
    if (all_[i].randomAccess) {
      start = i;
      break;
    }
  visible_ = all_.mid(start);
  if (presentation_)
    std::stable_sort(visible_.begin(), visible_.end(), [](const GopPicture& a, const GopPicture& b) { return a.presentationIndex < b.presentationIndex; });
}

void GopChart::paintEvent(QPaintEvent*) {
  QPainter p(this);
  const ThemeManager& tm = ThemeManager::instance();
  p.fillRect(rect(), tm.background());
  const QRectF plot(kLeft, kTop, width() - kLeft - kRight, height() - kTop - kBottom);
  // title + legend
  QFont bold = font();
  bold.setBold(true);
  bold.setPointSizeF(bold.pointSizeF() * 1.15);
  p.setFont(bold);
  p.setPen(tm.foreground());
  p.drawText(QRect(8, 4, width() / 2, 20), Qt::AlignLeft | Qt::AlignVCenter, tr("Picture sizes"));
  p.setFont(font());
  p.setPen(tm.mutedForeground());
  p.drawText(QRect(110, 4, 200, 20), Qt::AlignLeft | Qt::AlignVCenter, presentation_ ? tr("presentation order") : tr("decode order"));
  p.drawText(QRect(width() / 2, 4, width() / 2 - 10, 20), Qt::AlignRight | Qt::AlignVCenter, title_);
  {
    qreal x = 8;
    const qreal y = 24;
    auto legend = [&](const QColor& c, const QString& text, int shape) {
      p.setRenderHint(QPainter::Antialiasing, true);
      p.setPen(Qt::NoPen);
      p.setBrush(c);
      if (shape == 0)
        p.drawRect(QRectF(x, y + 3, 8, 8));
      else if (shape == 1) {
        QPolygonF tri;
        tri << QPointF(x, y + 11) << QPointF(x + 8, y + 11) << QPointF(x + 4, y + 3);
        p.setPen(QPen(c, 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(tri);
      } else if (shape == 2) {
        QPolygonF tri;
        tri << QPointF(x, y + 3) << QPointF(x + 8, y + 3) << QPointF(x + 4, y + 11);
        p.setPen(QPen(c, 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(tri);
      } else {
        QPolygonF dia;
        dia << QPointF(x + 4, y + 2) << QPointF(x + 8, y + 7) << QPointF(x + 4, y + 12) << QPointF(x, y + 7);
        p.drawPolygon(dia);
      }
      p.setRenderHint(QPainter::Antialiasing, false);
      p.setPen(tm.foreground());
      const qreal w = p.fontMetrics().horizontalAdvance(text);
      p.drawText(QRectF(x + 12, y, w + 4, 14), Qt::AlignLeft | Qt::AlignVCenter, text);
      x += w + 28;
    };
    legend(typeColor('I'), tr("I-Picture"), 0);
    legend(typeColor('P'), tr("P-Picture"), 0);
    legend(typeColor('B'), tr("B-Picture"), 0);
    legend(tm.foreground(), tr("Top field"), 1);
    legend(tm.foreground(), tr("Bottom field"), 2);
    legend(QColor(0xfa, 0xcc, 0x15), tr("Random access"), 3);
  }
  if (visible_.isEmpty()) {
    p.setPen(tm.mutedForeground());
    p.drawText(plot, Qt::AlignCenter, tr("No pictures"));
    return;
  }
  // y scale
  int maxSize = 1;
  for (const GopPicture& g : visible_) maxSize = qMax(maxSize, g.sizeBytes);
  const double step = PlotWidget::niceStep(maxSize * 1.15, 4);
  const double yMax = std::ceil(maxSize * 1.15 / step) * step;
  p.setPen(tm.grid());
  for (double v = 0; v <= yMax + 0.5; v += step) {
    const qreal y = plot.bottom() - v / yMax * plot.height();
    p.setPen(tm.grid());
    p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
    p.setPen(tm.mutedForeground());
    p.drawText(QRectF(0, y - 8, kLeft - 6, 16), Qt::AlignRight | Qt::AlignVCenter, formatSize(v));
  }
  // bars
  const qreal barW = kBarStep - 2.0;
  const QColor raColor(0xfa, 0xcc, 0x15);
  QVector<int> separators;
  for (int i = 0; i < visible_.size(); ++i) {
    const GopPicture& g = visible_[i];
    const qreal x = plot.left() + i * kBarStep;
    const qreal h = qMax(1.0, g.sizeBytes / yMax * plot.height());
    p.fillRect(QRectF(x, plot.bottom() - h, barW, h), typeColor(g.type));
    p.setRenderHint(QPainter::Antialiasing, true);
    if (g.structure == 1 || g.structure == 2) {
      QPolygonF tri;
      const qreal ty = plot.bottom() - h - 9;
      if (g.structure == 1)
        tri << QPointF(x, ty + 6) << QPointF(x + barW, ty + 6) << QPointF(x + barW / 2, ty);
      else
        tri << QPointF(x, ty) << QPointF(x + barW, ty) << QPointF(x + barW / 2, ty + 6);
      p.setPen(QPen(tm.mutedForeground(), 1));
      p.setBrush(Qt::NoBrush);
      p.drawPolygon(tri);
    }
    if (g.randomAccess) {
      const qreal cy = plot.bottom() - h - (g.structure ? 18 : 8);
      QPolygonF dia;
      dia << QPointF(x + barW / 2, cy - 4) << QPointF(x + barW / 2 + 4, cy) << QPointF(x + barW / 2, cy + 4) << QPointF(x + barW / 2 - 4, cy);
      p.setPen(Qt::NoPen);
      p.setBrush(raColor);
      p.drawPolygon(dia);
      separators.append(i);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
  }
  // GOP separators + labels
  QFont small = font();
  small.setPointSizeF(small.pointSizeF() * 0.85);
  p.setFont(small);
  for (int k = 0; k < separators.size(); ++k) {
    const int i = separators[k];
    const int end = k + 1 < int(separators.size()) ? separators[k + 1] : int(visible_.size());
    const int count = end - i;
    const qreal x = plot.left() + i * kBarStep - 1;
    p.setPen(QPen(tm.mutedForeground(), 1, Qt::DashLine));
    p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom() + 6));
    const GopPicture& g = visible_[i];
    const double durMs = count * 1000.0 / frameRate_ / (g.structure ? 2.0 : 1.0);
    p.setPen(tm.foreground());
    p.drawText(QRectF(x + 2, plot.bottom() + 6, 200, 16), Qt::AlignLeft | Qt::AlignVCenter,
               g.wallTime.isValid() ? g.wallTime.toLocalTime().toString(QStringLiteral("HH:mm:ss.zzz")) : QString::number(g.ptsSec, 'f', 3));
    p.setPen(tm.mutedForeground());
    p.drawText(QRectF(x + 2, plot.bottom() + 22, 200, 16), Qt::AlignLeft | Qt::AlignVCenter,
               end < visible_.size() ? tr("%1 pictures, %2 ms").arg(count).arg(durMs, 0, 'f', 0) : tr("%1 pictures (open)").arg(count));
  }
  p.setFont(font());
  p.setPen(tm.grid());
  p.drawLine(plot.bottomLeft(), plot.bottomRight());
}

// ------------------------------------------------------------------------------------------- viewer

GopViewer::GopViewer(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(4);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Service:"), this));
  serviceCombo_ = new QComboBox(this);
  serviceCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(serviceCombo_);
  startButton_ = new QPushButton(Icons::icon(QStringLiteral("run")), tr("Start"), this);
  stopButton_ = new QPushButton(Icons::icon(QStringLiteral("stop")), tr("Stop"), this);
  bar->addWidget(startButton_);
  bar->addWidget(stopButton_);
  bar->addSpacing(12);
  bar->addWidget(new QLabel(tr("Picture order:"), this));
  orderCombo_ = new QComboBox(this);
  orderCombo_->addItems({tr("Presentation"), tr("Decode")});
  bar->addWidget(orderCombo_);
  bar->addStretch(1);
  v->addLayout(bar);
  chart_ = new GopChart(this);
  v->addWidget(chart_, 1);
  auto* statsFrame = new QFrame(this);
  statsFrame->setFrameShape(QFrame::StyledPanel);
  auto* g = new QGridLayout(statsFrame);
  g->setContentsMargins(8, 4, 8, 4);
  const QStringList names = {tr("GROUPS"), tr("PICTURES"), tr("LARGEST"), tr("SMALLEST"), tr("GROUP"), tr("RANDOM ACCESS")};
  for (int i = 0; i < 6; ++i) {
    auto* n = new QLabel(names[i], statsFrame);
    n->setObjectName(QStringLiteral("statusLabel"));
    stats_[i] = new QLabel(QStringLiteral("-"), statsFrame);
    QFont f = stats_[i]->font();
    f.setBold(true);
    f.setPointSizeF(f.pointSizeF() * 1.3);
    stats_[i]->setFont(f);
    statsSub_[i] = new QLabel(statsFrame);
    statsSub_[i]->setObjectName(QStringLiteral("placeholderNote"));
    g->addWidget(n, 0, i);
    g->addWidget(stats_[i], 1, i);
    g->addWidget(statsSub_[i], 2, i);
  }
  v->addWidget(statsFrame);
  connect(serviceCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refresh(); });
  connect(orderCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refresh(); });
  connect(startButton_, &QPushButton::clicked, this, [this]() { setRunning(true); });
  connect(stopButton_, &QPushButton::clicked, this, [this]() { setRunning(false); });
  connect(model_, &AnalyzerModel::servicesChanged, this, &GopViewer::refreshServices);
  connect(model_, &AnalyzerModel::cleared, this, &GopViewer::refreshServices);
  connect(model_, &AnalyzerModel::gopChanged, this, [this](int sid) {
    if (running_ && sid == service() && isVisible()) refresh();
  });
  refreshServices();
  setRunning(true);
}

void GopViewer::refreshServices() {
  const int prev = service();
  serviceCombo_->blockSignals(true);
  serviceCombo_->clear();
  for (const ServiceInfo& s : model_->services())
    if (!s.isRadio()) serviceCombo_->addItem(kindIcon(PidKind::Video), QStringLiteral("%1 (%2)").arg(s.name, s.codec.isEmpty() ? tr("video") : s.codec), s.programNumber);
  const int idx = serviceCombo_->findData(prev);
  serviceCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  serviceCombo_->blockSignals(false);
  refresh();
}

void GopViewer::setService(int programNumber) {
  const int idx = serviceCombo_->findData(programNumber);
  if (idx >= 0) serviceCombo_->setCurrentIndex(idx);
  refresh();
}

void GopViewer::showEvent(QShowEvent* e) {
  QWidget::showEvent(e);
  if (running_) refresh();
}

int GopViewer::service() const { return serviceCombo_->currentData().isValid() ? serviceCombo_->currentData().toInt() : -1; }

void GopViewer::setRunning(bool running) {
  running_ = running;
  startButton_->setEnabled(!running);
  stopButton_->setEnabled(running);
  if (running) refresh();
}

void GopViewer::refresh() {
  const int sid = service();
  const ServiceInfo* s = model_->service(sid);
  const QString title = s ? tr("%1 (%2)  PID %3  %4 %5").arg(s->name, s->codec).arg(s->videoPid).arg(s->resolution).arg(s->profileLevel) : QString();
  chart_->setPictures(model_->gop(sid), orderCombo_->currentIndex() == 0, s ? s->frameRate : 25.0, title);
  updateStats();
}

void GopViewer::updateStats() {
  const QVector<GopPicture>& pics = chart_->visiblePictures();
  int groups = 0, ra = 0;
  const GopPicture* largest = nullptr;
  const GopPicture* smallest = nullptr;
  QVector<int> groupLens;
  int curLen = 0;
  for (const GopPicture& g : pics) {
    if (g.randomAccess) {
      ++ra;
      ++groups;
      if (curLen > 0) groupLens.append(curLen);
      curLen = 0;
    }
    ++curLen;
    if (!largest || g.sizeBytes > largest->sizeBytes) largest = &g;
    if (!smallest || g.sizeBytes < smallest->sizeBytes) smallest = &g;
  }
  const ServiceInfo* s = model_->service(service());
  const double fps = s && s->frameRate > 0 ? s->frameRate : 25.0;
  stats_[0]->setText(QString::number(groups));
  statsSub_[0]->setText(tr("in view"));
  stats_[1]->setText(QString::number(pics.size()));
  statsSub_[1]->setText(groupLens.size() > 1 && *std::min_element(groupLens.begin(), groupLens.end()) != *std::max_element(groupLens.begin(), groupLens.end())
                            ? tr("groups differ")
                            : tr("groups equal"));
  stats_[2]->setText(largest ? formatSize(largest->sizeBytes) : QStringLiteral("-"));
  statsSub_[2]->setText(largest ? tr("%1-picture").arg(QLatin1Char(largest->type)) : QString());
  stats_[3]->setText(smallest ? formatSize(smallest->sizeBytes) : QStringLiteral("-"));
  statsSub_[3]->setText(smallest ? tr("%1-picture").arg(QLatin1Char(smallest->type)) : QString());
  if (!groupLens.isEmpty()) {
    const int len = groupLens.first();
    const bool fields = !pics.isEmpty() && pics.first().structure != 0;
    stats_[4]->setText(QStringLiteral("%1 ms").arg(len * 1000.0 / fps / (fields ? 2.0 : 1.0), 0, 'f', 0));
    statsSub_[4]->setText(tr("%1 at %2 Hz").arg(len).arg(fps, 0, 'f', 2));
  } else {
    stats_[4]->setText(QStringLiteral("-"));
    statsSub_[4]->clear();
  }
  stats_[5]->setText(QString::number(ra));
  statsSub_[5]->setText(tr("announced points"));
}

}  // namespace mats::gui::sa
