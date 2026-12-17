#include "modules/stream_analyzer/panels/AnalyzerStatusBar.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QTimer>

#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "widgets/LedIndicator.h"

namespace mats::gui::sa {

AnalyzerStatusBar::AnalyzerStatusBar(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* h = new QHBoxLayout(this);
  h->setContentsMargins(4, 0, 4, 0);
  h->setSpacing(10);
  state_ = new QLabel(this);
  input_ = new QLabel(this);
  packets_ = new QLabel(this);
  gauge_ = new QProgressBar(this);
  gauge_->setRange(0, 100);
  gauge_->setMaximumWidth(110);
  gauge_->setMaximumHeight(14);
  gauge_->setFormat(QStringLiteral("%p%"));
  gauge_->setToolTip(tr("Utilisation of the channel capacity"));
  bitrate_ = new QLabel(this);
  pcrLed_ = new LedIndicator(LedIndicator::State::Off, this);
  pcrLed_->setDiameter(10);
  auto* pcrLabel = new QLabel(tr("PCR"), this);
  clock_ = new QLabel(this);
  for (QLabel* l : {state_, input_, packets_, bitrate_, clock_}) l->setObjectName(QStringLiteral("statusLabel"));
  h->addWidget(state_);
  h->addStretch(1);
  h->addWidget(input_);
  h->addWidget(packets_);
  h->addWidget(gauge_);
  h->addWidget(bitrate_);
  h->addWidget(pcrLabel);
  h->addWidget(pcrLed_);
  h->addWidget(clock_);
  clockTimer_ = new QTimer(this);
  clockTimer_->setInterval(1000);
  connect(clockTimer_, &QTimer::timeout, this, [this]() {
    clock_->setText(QDateTime::currentDateTime().toString(QStringLiteral("dd/MM/yyyy HH:mm:ss")));
  });
  clockTimer_->start();
  clock_->setText(QDateTime::currentDateTime().toString(QStringLiteral("dd/MM/yyyy HH:mm:ss")));
  connect(model_, &AnalyzerModel::statusChanged, this, &AnalyzerStatusBar::refresh);
  connect(model_, &AnalyzerModel::cleared, this, &AnalyzerStatusBar::refresh);
  refresh();
}

void AnalyzerStatusBar::refresh() {
  const AnalyzerStatus& s = model_->status();
  const ThemeManager& tm = ThemeManager::instance();
  QString state = s.running ? (s.paused ? tr("PAUSED") : tr("RUNNING")) : tr("STOPPED");
  if (s.recording) state += tr(" + REC");
  state_->setText(QStringLiteral("<b style='color:%1'>%2</b>  %3").arg((s.running ? (s.paused ? tm.warning() : tm.ok()) : tm.mutedForeground()).name(), state, s.mode));
  input_->setText(s.inputAddress.isEmpty() ? tr("no input") : QStringLiteral("%1: %2").arg(s.inputType, s.inputAddress));
  input_->setToolTip(s.qos.isEmpty() ? QString() : tr("Input QoS: %1").arg(s.qos));
  if (!s.qos.isEmpty()) input_->setText(input_->text() + QStringLiteral("  [%1]").arg(s.qos));
  packets_->setText(s.packets > 0 ? tr("%1 pkts (%2 pkts/s)").arg(QLocale().toString(s.packets), QLocale().toString(qint64(s.packetsPerSecond)))
                                  : tr("%1 pkts/s").arg(QLocale().toString(qint64(s.packetsPerSecond))));
  if (s.progress >= 0) {
    // files: the gauge shows the read position
    gauge_->setFormat(tr("%p% read"));
    gauge_->setToolTip(tr("File analysis progress"));
    gauge_->setValue(qBound(0, int(s.progress * 100.0 + 0.5), 100));
    gauge_->setVisible(true);
  } else {
    const int util = s.channelCapacityBps > 0 ? qBound(0, int(100.0 * s.tsBitrateBps / s.channelCapacityBps + 0.5), 100) : 0;
    gauge_->setFormat(QStringLiteral("%p%"));
    gauge_->setToolTip(tr("Utilisation of the channel capacity"));
    gauge_->setValue(util);
    gauge_->setVisible(s.channelCapacityBps > 0);
  }
  bitrate_->setText(tr("%1 bps").arg(QLocale().toString(qint64(s.tsBitrateBps))));
  pcrLed_->setState(s.tsBitrateBps <= 0 ? LedIndicator::State::Off : (s.pcrOk ? LedIndicator::State::Ok : LedIndicator::State::Error));
  pcrLed_->setToolTip(s.pcrOk ? tr("PCR OK") : tr("PCR problem (repetition / accuracy)"));
}

}  // namespace mats::gui::sa
