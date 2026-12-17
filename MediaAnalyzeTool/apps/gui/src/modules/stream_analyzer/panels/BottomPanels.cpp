#include "modules/stream_analyzer/panels/BottomPanels.h"

#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QScrollArea>
#include <QSplitter>
#include <QVBoxLayout>

#include "app/ThemeManager.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "widgets/Etr290GridWidget.h"
#include "widgets/PlotWidget.h"
#include "widgets/TableWidgetBase.h"

namespace mats::gui::sa {

namespace {
// Short inputs (files) are shown completely; long ones scroll with a fixed span.
void fitSpan(PlotWidget* plot, double firstT, double lastT, double span) { plot->setVisibleSpan(lastT - firstT < span ? 0.0 : span); }
}  // namespace


// ------------------------------------------------------------------------------------------- EIT now/next

EitNowNextPanel::EitNowNextPanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("TS-ID:"), this));
  tsCombo_ = new QComboBox(this);
  tsCombo_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(tsCombo_);
  bar->addStretch(1);
  v->addLayout(bar);
  table_ = new TableWidgetBase({tr("Channel"), tr("Start"), tr("Duration"), tr("State"), tr("Description")}, this);
  table_->setSortingEnabled(false);
  v->addWidget(table_, 1);
  connect(tsCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { rebuild(); });
  connect(model_, &AnalyzerModel::epgChanged, this, [this]() {
    tsCombo_->blockSignals(true);
    tsCombo_->clear();
    tsCombo_->addItem(tr("%1 (Current)").arg(model_->tsId()), model_->tsId());
    tsCombo_->addItem(tr("All"), -1);
    tsCombo_->blockSignals(false);
    rebuild();
  });
  connect(model_, &AnalyzerModel::cleared, this, &EitNowNextPanel::rebuild);
  connect(table_, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
    QTableWidgetItem* it = table_->item(row, 0);
    if (it) Q_EMIT eventActivated(it->data(Qt::UserRole).toInt(), it->data(Qt::UserRole + 1).toInt());
  });
  rebuild();
}

int EitNowNextPanel::rowCount() const { return table_->rowCount(); }

void EitNowNextPanel::rebuild() {
  table_->removeAllRows();
  const int ts = tsCombo_->currentData().isValid() ? tsCombo_->currentData().toInt() : -1;
  const ThemeManager& tm = ThemeManager::instance();
  for (const EpgEvent& e : model_->epg()) {
    if (!e.presentFollowing) continue;
    if (ts >= 0 && e.tsId != ts) continue;
    const int dur = e.durationSec;
    const int row = table_->appendRow({model_->serviceName(e.serviceId), e.start.toLocalTime().toString(QStringLiteral("HH:mm:ss")),
                                       QStringLiteral("%1:%2:%3").arg(dur / 3600, 2, 10, QLatin1Char('0')).arg((dur / 60) % 60, 2, 10, QLatin1Char('0')).arg(dur % 60, 2, 10, QLatin1Char('0')),
                                       e.following ? tr("Next") : tr("Running"), e.title});
    if (QTableWidgetItem* it = table_->item(row, 0)) {
      it->setData(Qt::UserRole, e.serviceId);
      it->setData(Qt::UserRole + 1, e.eventId);
    }
    if (QTableWidgetItem* it = table_->item(row, 3)) it->setForeground(e.following ? tm.info() : tm.ok());
  }
}

// ------------------------------------------------------------------------------------------- bitrate

BitratePanel::BitratePanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  plot_ = new PlotWidget(this);
  plot_->setXAxisTime(true);
  plot_->setYLabel(tr("bitrate"), QStringLiteral("Mbit/s"));
  plot_->setVisibleSpan(600);
  const ThemeManager& tm = ThemeManager::instance();
  ts_ = plot_->addSeries(tr("TS bitrate"), tm.seriesColor(0));
  payload_ = plot_->addSeries(tr("Payload bitrate"), tm.seriesColor(3));
  stuffing_ = plot_->addSeries(tr("Stuffing bitrate"), tm.seriesColor(2));
  v->addWidget(plot_);
  connect(model_, &AnalyzerModel::bitrateSampleAdded, this, &BitratePanel::append);
  connect(model_, &AnalyzerModel::cleared, this, &BitratePanel::reload);
  reload();
}

void BitratePanel::reload() {
  QVector<QPointF> a, b, c;
  for (const BitrateSample& s : model_->bitrateHistory()) {
    a.append(QPointF(s.timeSec, s.tsBps / 1e6));
    b.append(QPointF(s.timeSec, s.payloadBps / 1e6));
    c.append(QPointF(s.timeSec, s.stuffingBps / 1e6));
  }
  if (!model_->bitrateHistory().isEmpty()) fitSpan(plot_, model_->bitrateHistory().first().timeSec, model_->bitrateHistory().last().timeSec, 600);
  plot_->setSeriesData(ts_, a);
  plot_->setSeriesData(payload_, b);
  plot_->setSeriesData(stuffing_, c);
}

void BitratePanel::append(const BitrateSample& s) {
  if (!model_->bitrateHistory().isEmpty()) fitSpan(plot_, model_->bitrateHistory().first().timeSec, s.timeSec, 600);
  plot_->appendPoint(ts_, s.timeSec, s.tsBps / 1e6);
  plot_->appendPoint(payload_, s.timeSec, s.payloadBps / 1e6);
  plot_->appendPoint(stuffing_, s.timeSec, s.stuffingBps / 1e6);
}

// ------------------------------------------------------------------------------------------- PCR

PcrPanel::PcrPanel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* split = new QSplitter(Qt::Horizontal, this);
  const ThemeManager& tm = ThemeManager::instance();
  interval_ = new PlotWidget(split);
  interval_->setTitle(tr("PCR repetition interval"));
  interval_->setYLabel(tr("interval"), QStringLiteral("ms"));
  interval_->setXAxisTime(true);
  interval_->setVisibleSpan(60);
  intervalSeries_ = interval_->addSeries(tr("interval"), tm.seriesColor(0), PlotWidget::Style::Points);
  interval_->addThreshold(40.0, tm.error(), tr("40 ms (ETR 290 2.3a)"));
  accuracy_ = new PlotWidget(split);
  accuracy_->setTitle(tr("PCR accuracy"));
  accuracy_->setYLabel(tr("accuracy"), QStringLiteral("ns"));
  accuracy_->setXAxisTime(true);
  accuracy_->setVisibleSpan(60);
  accuracySeries_ = accuracy_->addSeries(tr("PCR_AC"), tm.seriesColor(1), PlotWidget::Style::Points);
  accuracy_->addThreshold(500.0, tm.error(), tr("+500 ns"));
  accuracy_->addThreshold(-500.0, tm.error(), tr("-500 ns"));
  split->addWidget(interval_);
  split->addWidget(accuracy_);
  v->addWidget(split);
  connect(model_, &AnalyzerModel::pcrSampleAdded, this, [this](double t, double iv, double acc) {
    if (!model_->pcrHistory().isEmpty()) {
      fitSpan(interval_, model_->pcrHistory().first().first, t, 60);
      fitSpan(accuracy_, model_->pcrHistory().first().first, t, 60);
    }
    interval_->appendPoint(intervalSeries_, t, iv);
    accuracy_->appendPoint(accuracySeries_, t, acc);
  });
  connect(model_, &AnalyzerModel::cleared, this, &PcrPanel::reload);
  reload();
}

void PcrPanel::reload() {
  QVector<QPointF> a, b;
  for (const auto& s : model_->pcrHistory()) {
    a.append(QPointF(s.first, s.second.first));
    b.append(QPointF(s.first, s.second.second));
  }
  interval_->setSeriesData(intervalSeries_, a);
  accuracy_->setSeriesData(accuracySeries_, b);
}

// ------------------------------------------------------------------------------------------- ETR 290

Etr290Panel::Etr290Panel(AnalyzerModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* scroll = new QScrollArea(this);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidgetResizable(true);
  grid_ = new Etr290GridWidget(scroll);
  grid_->setCompact(true);
  scroll->setWidget(grid_);
  v->addWidget(scroll);
  connect(model_, &AnalyzerModel::etr290Changed, this, [this](const QString& code) {
    const auto it = model_->etr290().find(code);
    if (it != model_->etr290().end()) grid_->setCheck(it->code, it->count, it->last, it->active, it->implemented);
  });
  connect(model_, &AnalyzerModel::cleared, this, &Etr290Panel::reload);
  reload();
}

void Etr290Panel::reload() {
  grid_->reset();
  for (const Etr290State& s : model_->etr290()) grid_->setCheck(s.code, s.count, s.last, s.active, s.implemented);
}

}  // namespace mats::gui::sa
