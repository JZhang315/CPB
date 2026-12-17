#include "modules/stream_analyzer/panels/ThumbnailOverview.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>
#include <functional>

#include "app/Icons.h"
#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/panels/PanelUtil.h"

namespace mats::gui::sa {

// Painted card grid (no Q_OBJECT: notifications go through std::function callbacks).
class ThumbnailCanvas : public QWidget {
 public:
  ThumbnailCanvas(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) { setMouseTracking(false); }

  ThumbnailOverview::DisplayType type = ThumbnailOverview::DisplayType::LargeGrid;
  std::function<void(int)> onSelected, onActivated;

  void relayout() {
    const QSize cell = cellSize();
    const int n = int(model_->services().size());
    const int cols = type == ThumbnailOverview::DisplayType::List ? 1 : qMax(1, (width() - kGap) / (cell.width() + kGap));
    const int rows = (n + cols - 1) / cols;
    const int h = kGap + rows * (cell.height() + kGap);
    if (minimumHeight() != h) setMinimumHeight(h);
    update();
  }

 protected:
  void resizeEvent(QResizeEvent*) override { relayout(); }

  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    const ThemeManager& tm = ThemeManager::instance();
    p.fillRect(rect(), tm.background());
    const QVector<ServiceInfo>& svcs = model_->services();
    if (svcs.isEmpty()) {
      p.setPen(tm.mutedForeground());
      p.drawText(rect(), Qt::AlignCenter, tr("No services"));
      return;
    }
    for (int i = 0; i < svcs.size(); ++i) paintCard(p, cardRect(i), svcs[i]);
  }

  void mousePressEvent(QMouseEvent* e) override {
    const int i = cardAt(compat::pos(e).toPoint());
    if (i < 0) return;
    selected_ = model_->services()[i].programNumber;
    update();
    if (onSelected) onSelected(selected_);
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override {
    const int i = cardAt(compat::pos(e).toPoint());
    if (i >= 0 && onActivated) onActivated(model_->services()[i].programNumber);
  }

 private:
  static constexpr int kGap = 8;

  QSize cellSize() const {
    switch (type) {
      case ThumbnailOverview::DisplayType::LargeGrid: return QSize(300, 300);
      case ThumbnailOverview::DisplayType::SmallGrid: return QSize(184, 150);
      case ThumbnailOverview::DisplayType::List: break;
    }
    return QSize(qMax(300, width() - 2 * kGap), 66);
  }

  QRect cardRect(int i) const {
    const QSize cell = cellSize();
    const int cols = type == ThumbnailOverview::DisplayType::List ? 1 : qMax(1, (width() - kGap) / (cell.width() + kGap));
    return QRect(kGap + (i % cols) * (cell.width() + kGap), kGap + (i / cols) * (cell.height() + kGap), cell.width(), cell.height());
  }

  int cardAt(const QPoint& pt) const {
    for (int i = 0; i < model_->services().size(); ++i)
      if (cardRect(i).contains(pt)) return i;
    return -1;
  }

  void paintMeters(QPainter& p, const QRect& r, int serviceId) const {
    const AudioInfo* audio = nullptr;
    for (const AudioInfo& a : model_->audio())
      if (a.serviceId == serviceId) {
        audio = &a;
        break;
      }
    const ThemeManager& tm = ThemeManager::instance();
    p.fillRect(r, tm.isDark() ? QColor(0x14, 0x16, 0x1a) : QColor(0xe5, 0xe7, 0xeb));
    if (!audio || audio->channels.isEmpty()) return;
    const int n = qMin(2, int(audio->channels.size()));
    const qreal bw = (r.width() - 1.0 - n) / n;
    for (int c = 0; c < n; ++c) {
      const double v = qBound(0.0, (audio->channels[c].levelDb + 60.0) / 60.0, 1.0);
      const QRectF bar(r.left() + 1 + c * (bw + 1), r.bottom() - v * r.height(), bw, v * r.height());
      QLinearGradient g(QPointF(0, r.bottom()), QPointF(0, r.top()));
      g.setColorAt(0.0, tm.ok());
      g.setColorAt(0.7, tm.ok());
      g.setColorAt(0.85, tm.warning());
      g.setColorAt(1.0, tm.error());
      p.fillRect(bar, g);
      const double pk = qBound(0.0, (audio->channels[c].peakDb + 60.0) / 60.0, 1.0);
      p.fillRect(QRectF(r.left() + 1 + c * (bw + 1), r.bottom() - pk * r.height(), bw, 1.5), tm.foreground());
    }
  }

  void paintCard(QPainter& p, const QRect& r, const ServiceInfo& s) const {
    const ThemeManager& tm = ThemeManager::instance();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(s.programNumber == selected_ ? tm.accent() : tm.grid(), s.programNumber == selected_ ? 2 : 1));
    p.setBrush(tm.panel());
    p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
    p.setRenderHint(QPainter::Antialiasing, false);
    const QImage thumb = model_->thumbnail(s.programNumber);
    QFont f = font();
    QFont bold = f;
    bold.setBold(true);
    const auto drawThumb = [&p, &thumb, &tm](const QRect& thumbRect) {
      if (thumb.isNull()) {
        p.fillRect(thumbRect, Qt::black);
        p.setPen(tm.mutedForeground());
        p.drawText(thumbRect, Qt::AlignCenter, QObject::tr("no picture"));
      } else {
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.drawImage(thumbRect, thumb);
      }
    };
    const QColor badge = tm.accent();
    if (type == ThumbnailOverview::DisplayType::List) {
      const QRect thumbRect(r.left() + 6, r.top() + 6, 96, 54);
      drawThumb(thumbRect);
      paintMeters(p, QRect(thumbRect.right() + 3, thumbRect.top(), 8, thumbRect.height()), s.programNumber);
      int x = thumbRect.right() + 18;
      p.setFont(bold);
      p.setPen(tm.foreground());
      p.drawText(QRect(x, r.top() + 6, 220, 18), Qt::AlignLeft | Qt::AlignVCenter, s.name);
      p.setFont(f);
      qreal bx = x;
      for (const QString& b : {s.codec, s.resolution, AnalyzerModel::formatBitrate(s.videoBitrateBps), QStringLiteral("%1 fps").arg(s.frameRate)})
        bx += paintBadge(p, QPointF(bx, r.top() + 30), b, badge) + 4;
      const int nx = qMax(x + 380, r.left() + r.width() / 2);
      p.setPen(tm.foreground());
      p.drawText(QRect(nx, r.top() + 8, r.right() - nx - 8, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("NOW  %1").arg(s.nowTitle));
      p.setPen(tm.mutedForeground());
      p.drawText(QRect(nx, r.top() + 30, r.right() - nx - 8, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("NEXT %1").arg(s.nextTitle));
      return;
    }
    const bool large = type == ThumbnailOverview::DisplayType::LargeGrid;
    const int pad = 6;
    p.setFont(bold);
    p.setPen(tm.foreground());
    p.drawText(QRect(r.left() + pad, r.top() + 3, r.width() - 2 * pad, 18), Qt::AlignLeft | Qt::AlignVCenter, s.name);
    p.setFont(f);
    const int meterW = large ? 12 : 8;
    const int tw = r.width() - 2 * pad - meterW - 3;
    const QRect thumbRect(r.left() + pad, r.top() + 23, tw, tw * 9 / 16);
    drawThumb(thumbRect);
    paintMeters(p, QRect(thumbRect.right() + 3, thumbRect.top(), meterW, thumbRect.height()), s.programNumber);
    qreal bx = r.left() + pad;
    qreal by = thumbRect.bottom() + 6;
    QStringList badges = {s.codec, s.resolution};
    if (large) badges << AnalyzerModel::formatBitrate(s.videoBitrateBps) << QStringLiteral("%1 fps").arg(s.frameRate);
    for (const QString& b : badges) {
      if (b.isEmpty()) continue;
      bx += paintBadge(p, QPointF(bx, by), b, badge) + 4;
    }
    if (!large) {
      p.setPen(tm.mutedForeground());
      p.drawText(QRect(r.left() + pad, int(by) + 20, r.width() - 2 * pad, 16), Qt::AlignLeft | Qt::AlignVCenter,
                 fontMetrics().elidedText(s.nowTitle, Qt::ElideRight, r.width() - 2 * pad));
      return;
    }
    by += 22;
    p.setPen(tm.mutedForeground());
    p.drawText(QRect(r.left() + pad, int(by), r.width() - 2 * pad, 16), Qt::AlignLeft | Qt::AlignVCenter,
               tr("Profile/level %1   %2   PID %3").arg(s.profileLevel, s.chroma).arg(s.videoPid));
    by += 20;
    const QString nowText = fontMetrics().elidedText(s.nowTitle, Qt::ElideRight, r.width() - 2 * pad - 44);
    const QString nextText = fontMetrics().elidedText(s.nextTitle, Qt::ElideRight, r.width() - 2 * pad - 44);
    p.setPen(tm.ok());
    p.drawText(QRect(r.left() + pad, int(by), 40, 16), Qt::AlignLeft | Qt::AlignVCenter, tr("NOW"));
    p.setPen(tm.foreground());
    p.drawText(QRect(r.left() + pad + 44, int(by), r.width() - 2 * pad - 44, 16), Qt::AlignLeft | Qt::AlignVCenter, nowText);
    by += 18;
    p.setPen(tm.info());
    p.drawText(QRect(r.left() + pad, int(by), 40, 16), Qt::AlignLeft | Qt::AlignVCenter, tr("NEXT"));
    p.setPen(tm.foreground());
    p.drawText(QRect(r.left() + pad + 44, int(by), r.width() - 2 * pad - 44, 16), Qt::AlignLeft | Qt::AlignVCenter, nextText);
  }

  AnalyzerModel* model_;
  int selected_ = -1;
};

ThumbnailOverview::ThumbnailOverview(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Display type:"), this));
  auto* group = new QButtonGroup(this);
  const char* icons[3] = {"grid", "mosaic", "blocks"};
  const QStringList tips = {tr("Large grid"), tr("Small grid"), tr("List")};
  for (int i = 0; i < 3; ++i) {
    typeButtons_[i] = new QToolButton(this);
    typeButtons_[i]->setIcon(Icons::icon(QLatin1String(icons[i])));
    typeButtons_[i]->setToolTip(tips[i]);
    typeButtons_[i]->setCheckable(true);
    group->addButton(typeButtons_[i], i);
    bar->addWidget(typeButtons_[i]);
    connect(typeButtons_[i], &QToolButton::clicked, this, [this, i]() { setDisplayType(DisplayType(i)); });
  }
  typeButtons_[0]->setChecked(true);
  info_ = new QLabel(this);
  info_->setObjectName(QStringLiteral("statusLabel"));
  bar->addStretch(1);
  bar->addWidget(info_);
  v->addLayout(bar);
  scroll_ = new QScrollArea(this);
  scroll_->setWidgetResizable(true);
  scroll_->setFrameShape(QFrame::NoFrame);
  canvas_ = new ThumbnailCanvas(model_, scroll_);
  canvas_->onSelected = [this](int prog) { Q_EMIT serviceSelected(prog); };
  canvas_->onActivated = [this](int prog) { Q_EMIT serviceActivated(prog); };
  scroll_->setWidget(canvas_);
  v->addWidget(scroll_, 1);
  auto refresh = [this]() {
    canvas_->relayout();
    info_->setText(tr("%1 services, double click opens the GOP viewer").arg(model_->services().size()));
  };
  connect(model_, &AnalyzerModel::servicesChanged, this, refresh);
  connect(model_, &AnalyzerModel::epgChanged, canvas_, QOverload<>::of(&QWidget::update));
  connect(model_, &AnalyzerModel::thumbnailChanged, canvas_, [this](int) { canvas_->update(); });
  connect(model_, &AnalyzerModel::audioChanged, canvas_, [this](int) {
    if (isVisible()) canvas_->update();
  });
  connect(model_, &AnalyzerModel::cleared, this, refresh);
  refresh();
}

void ThumbnailOverview::setDisplayType(DisplayType type) {
  canvas_->type = type;
  typeButtons_[int(type)]->setChecked(true);
  canvas_->relayout();
}

ThumbnailOverview::DisplayType ThumbnailOverview::displayType() const { return canvas_->type; }

}  // namespace mats::gui::sa
