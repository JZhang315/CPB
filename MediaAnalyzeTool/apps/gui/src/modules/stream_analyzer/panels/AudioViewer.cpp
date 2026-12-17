#include "modules/stream_analyzer/panels/AudioViewer.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QScrollArea>
#include <QVBoxLayout>

#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/panels/PanelUtil.h"

namespace mats::gui::sa {

class AudioCanvas : public QWidget {
 public:
  AudioCanvas(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {}
  int serviceId = -1;

  void relayout() {
    int h = 8;
    for (const AudioInfo& a : model_->audio())
      if (a.serviceId == serviceId) h += kHeader + a.channels.size() * kChannel + 12;
    setMinimumHeight(qMax(h, 60));
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    const ThemeManager& tm = ThemeManager::instance();
    p.fillRect(rect(), tm.background());
    int y = 6;
    bool any = false;
    QFont bold = font();
    bold.setBold(true);
    QFont big = bold;
    big.setPointSizeF(big.pointSizeF() * 1.25);
    for (const AudioInfo& a : model_->audio()) {
      if (a.serviceId != serviceId) continue;
      any = true;
      const int w = width() - 16;
      // header: title + badges
      p.setFont(bold);
      p.setPen(tm.foreground());
      const QString title = a.language.isEmpty() ? tr("PID %1  %2").arg(a.pid).arg(a.codec) : tr("PID %1  %2  (%3)").arg(a.pid).arg(a.codec, a.language);
      p.drawText(QRect(8, y, w, 22), Qt::AlignLeft | Qt::AlignVCenter, title);
      qreal bx = 8 + p.fontMetrics().horizontalAdvance(title) + 12;
      bx += paintBadge(p, QPointF(bx, y + 3), QStringLiteral("%1 kHz").arg(a.sampleRate / 1000.0, 0, 'f', 1), tm.info()) + 4;
      bx += paintBadge(p, QPointF(bx, y + 3), AnalyzerModel::formatBitrate(a.bitrateBps), tm.info()) + 4;
      bx += paintBadge(p, QPointF(bx, y + 3), tr("%1 ch").arg(a.channels.size()), tm.info()) + 4;
      paintBadge(p, QPointF(bx + 6, y + 1), a.running ? tr("RUNNING") : tr("STOPPED"), a.running ? tm.ok() : tm.mutedForeground(), 20);
      p.setFont(font());
      p.setPen(tm.mutedForeground());
      const QString loud = tr("M %1   S %2   I %3 LUFS")
                               .arg(a.momentary, 0, 'f', 1)
                               .arg(a.shortTerm, 0, 'f', 1)
                               .arg(a.integrated, 0, 'f', 1);
      p.drawText(QRect(8, y + 22, w, 18), Qt::AlignLeft | Qt::AlignVCenter, loud);
      y += kHeader;
      for (const AudioChannel& ch : a.channels) {
        const QRect box(8, y, w, kChannel - 6);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(tm.grid(), 1));
        p.setBrush(tm.panel());
        p.drawRoundedRect(QRectF(box).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setFont(big);
        p.setPen(tm.foreground());
        p.drawText(QRect(box.left() + 10, box.top(), 60, box.height()), Qt::AlignLeft | Qt::AlignVCenter, ch.label);
        p.drawText(QRect(box.left() + 70, box.top(), 70, box.height()), Qt::AlignRight | Qt::AlignVCenter,
                   ch.levelDb <= -89.f ? QStringLiteral("-inf") : QString::number(double(ch.levelDb), 'f', 1));
        p.setFont(font());
        const QRect bar(box.left() + 152, box.top() + box.height() / 2 - 7, box.width() - 210, 14);
        p.fillRect(bar, tm.isDark() ? QColor(0x14, 0x16, 0x1a) : QColor(0xe5, 0xe7, 0xeb));
        const double v = qBound(0.0, (double(ch.levelDb) + 60.0) / 60.0, 1.0);
        QLinearGradient g(bar.topLeft(), bar.topRight());
        g.setColorAt(0.0, tm.ok());
        g.setColorAt(0.70, tm.ok());
        g.setColorAt(0.85, tm.warning());
        g.setColorAt(1.0, tm.error());
        p.fillRect(QRectF(bar.left(), bar.top(), bar.width() * v, bar.height()), g);
        const double pk = qBound(0.0, (double(ch.peakDb) + 60.0) / 60.0, 1.0);
        p.fillRect(QRectF(bar.left() + bar.width() * pk - 1, bar.top() - 2, 2, bar.height() + 4), tm.foreground());
        // scale ticks
        p.setPen(tm.mutedForeground());
        for (int db = -60; db <= 0; db += 10) {
          const int x = bar.left() + int(bar.width() * (db + 60) / 60.0);
          p.drawLine(x, bar.bottom() + 1, x, bar.bottom() + 3);
        }
        p.drawText(QRect(bar.right() + 6, box.top(), 50, box.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("pk %1").arg(double(ch.peakDb), 0, 'f', 1));
        y += kChannel;
      }
      y += 12;
    }
    if (!any) {
      p.setPen(tm.mutedForeground());
      p.drawText(rect(), Qt::AlignCenter, tr("No audio PIDs for this service"));
    }
  }

 private:
  static constexpr int kHeader = 44;
  static constexpr int kChannel = 40;
  AnalyzerModel* model_;
};

AudioViewer::AudioViewer(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Service:"), this));
  serviceCombo_ = new QComboBox(this);
  serviceCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(serviceCombo_);
  auto* hint = new QLabel(tr("levels in dBFS, peak hold 12 dB/s decay"), this);
  hint->setObjectName(QStringLiteral("placeholderNote"));
  bar->addStretch(1);
  bar->addWidget(hint);
  v->addLayout(bar);
  scroll_ = new QScrollArea(this);
  scroll_->setFrameShape(QFrame::NoFrame);
  scroll_->setWidgetResizable(true);
  canvas_ = new AudioCanvas(model_, scroll_);
  scroll_->setWidget(canvas_);
  v->addWidget(scroll_, 1);
  connect(serviceCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    canvas_->serviceId = service();
    canvas_->relayout();
    Q_EMIT serviceChanged(service());
  });
  connect(model_, &AnalyzerModel::servicesChanged, this, &AudioViewer::refreshServices);
  connect(model_, &AnalyzerModel::cleared, this, &AudioViewer::refreshServices);
  connect(model_, &AnalyzerModel::audioChanged, this, [this](int sid) {
    if (!isVisible()) return;
    if (sid < 0)
      canvas_->relayout();
    else if (sid == canvas_->serviceId)
      canvas_->update();
  });
  refreshServices();
}

void AudioViewer::refreshServices() {
  const int prev = service();
  serviceCombo_->blockSignals(true);
  serviceCombo_->clear();
  for (const ServiceInfo& s : model_->services()) serviceCombo_->addItem(serviceIcon(s.isRadio()), QStringLiteral("%1 (%2)").arg(s.name).arg(s.programNumber), s.programNumber);
  const int idx = serviceCombo_->findData(prev);
  serviceCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  serviceCombo_->blockSignals(false);
  canvas_->serviceId = service();
  canvas_->relayout();
  if (service() != prev) Q_EMIT serviceChanged(service());
}

void AudioViewer::setService(int programNumber) {
  const int idx = serviceCombo_->findData(programNumber);
  if (idx >= 0) serviceCombo_->setCurrentIndex(idx);
}

void AudioViewer::showEvent(QShowEvent* e) {
  QWidget::showEvent(e);
  canvas_->relayout();
}

int AudioViewer::service() const { return serviceCombo_->currentData().isValid() ? serviceCombo_->currentData().toInt() : -1; }

}  // namespace mats::gui::sa
