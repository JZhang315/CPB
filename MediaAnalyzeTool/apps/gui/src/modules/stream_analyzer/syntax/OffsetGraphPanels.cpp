#include "modules/stream_analyzer/syntax/OffsetGraphPanels.h"

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "mats/ts/StreamIndex.h"
#include "mats/ts/TsAnalyzer.h"
#include "widgets/SaOffsetPlot.h"

namespace mats::gui::sa {

namespace {
using ST = mats::ts::OffsetSeriesType;

struct TypeDef {
  ST type;
  const char* name;
  const char* unit;
};
const TypeDef kTypes[] = {{ST::Pts, "PTS", "90 kHz"},          {ST::Dts, "DTS", "90 kHz"},          {ST::Pcr, "PCR", "90 kHz"},
                          {ST::PcrAccuracy, "PCR accuracy", "ns"}, {ST::PcrInterval, "PCR interval", "ms"}, {ST::PtsMinusPcr, "PTS-PCR", "ms"},
                          {ST::Bitrate, "Bitrate", "bit/s"}};

const TypeDef& typeDef(ST t) {
  for (const TypeDef& d : kTypes)
    if (d.type == t) return d;
  return kTypes[0];
}

QToolButton* toolButton(QWidget* parent, const QString& icon, const QString& tip) {
  auto* b = new QToolButton(parent);
  b->setIcon(Icons::icon(icon));
  b->setToolTip(tip);
  b->setAutoRaise(true);
  return b;
}

QVector<QPointF> toPoints(const std::vector<mats::ts::OffsetSample>& s, double scale = 1.0) {
  QVector<QPointF> out;
  out.reserve(int(s.size()));
  for (const mats::ts::OffsetSample& x : s) out.append(QPointF(double(x.offset), x.value * scale));
  return out;
}
}  // namespace

// ================================================================================================ graphics

GraphicsPanel::GraphicsPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  typeCombo_ = new QComboBox(this);
  for (const TypeDef& d : kTypes) typeCombo_->addItem(QLatin1String(d.name), int(d.type));
  typeCombo_->setToolTip(tr("Series type (x axis: byte offset)"));
  pidCombo_ = new QComboBox(this);
  pidCombo_->setMinimumContentsLength(14);
  pidCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  QToolButton* add = toolButton(this, QStringLiteral("add"), tr("Add the series to the plot"));
  QToolButton* fit = toolButton(this, QStringLiteral("zoom_fit"), tr("Fit (double click in the plot)"));
  QToolButton* zin = toolButton(this, QStringLiteral("zoom_in"), tr("Zoom in (mouse wheel)"));
  QToolButton* zout = toolButton(this, QStringLiteral("zoom_out"), tr("Zoom out"));
  bar->addWidget(typeCombo_);
  bar->addWidget(pidCombo_);
  bar->addWidget(add);
  bar->addSpacing(8);
  bar->addWidget(fit);
  bar->addWidget(zin);
  bar->addWidget(zout);
  bar->addStretch(1);
  v->addLayout(bar);
  // legend chips (click removes a series); scrollable so long ranges never widen the dock
  auto* chipScroll = new QScrollArea(this);
  chipScroll->setFrameShape(QFrame::NoFrame);
  chipScroll->setWidgetResizable(true);
  chipScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  chipScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  auto* chipHost = new QWidget(chipScroll);
  chips_ = new QHBoxLayout(chipHost);
  chips_->setContentsMargins(0, 0, 0, 0);
  chips_->setSpacing(6);
  chips_->addStretch(1);
  chipScroll->setWidget(chipHost);
  chipScroll->setFixedHeight(fontMetrics().height() + 14);
  v->addWidget(chipScroll);
  plot_ = new SaOffsetPlot(this);
  plot_->setEmptyText(tr("Add PTS / PCR / bitrate series of a PID (x = byte offset)"));
  v->addWidget(plot_, 1);
  connect(typeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refillPids(); });
  connect(add, &QToolButton::clicked, this, [this]() {
    if (pidCombo_->currentIndex() >= 0) addSeries(ST(typeCombo_->currentData().toInt()), pidCombo_->currentData().toInt());
  });
  connect(fit, &QToolButton::clicked, plot_, &SaOffsetPlot::fitAll);
  connect(zin, &QToolButton::clicked, this, [this]() { plot_->zoom(2.0); });
  connect(zout, &QToolButton::clicked, this, [this]() { plot_->zoom(0.5); });
  connect(plot_, &SaOffsetPlot::viewChanged, this, [this](double, double, int) { redecimate(); });
  connect(plot_, &SaOffsetPlot::clicked, this, [this](double x) { Q_EMIT offsetClicked(qint64(x)); });
  plot_->setHoverFormatter([this](int id, double x, double y) {
    for (const Entry& e : series_)
      if (e.plotId == id) {
        const TypeDef& d = typeDef(e.type);
        QString value = QString::number(y, 'f', (e.type == ST::Pts || e.type == ST::Dts || e.type == ST::Pcr || e.type == ST::Bitrate) ? 0 : 2);
        if (e.type == ST::Pts || e.type == ST::Dts || e.type == ST::Pcr) value = QString::fromStdString(mats::ts::formatPtsValue(int64_t(y)));
        return QStringLiteral("%1(0x%2) @ %3: %4 %5").arg(QLatin1String(d.name)).arg(e.pid, 4, 16, QLatin1Char('0')).arg(SaOffsetPlot::hexOffset(x), value, QLatin1String(d.unit));
      }
    return QString();
  });
  refillPids();
}

void GraphicsPanel::setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer) {
  analyzer_ = std::move(analyzer);
  while (!series_.empty()) removeEntry(series_.back().plotId);
  refillPids();
}

void GraphicsPanel::refillPids() {
  const QVariant cur = pidCombo_->currentData();
  pidCombo_->clear();
  if (!analyzer_) return;
  const ST t = ST(typeCombo_->currentData().toInt());
  if (t == ST::Bitrate) pidCombo_->addItem(tr("total mux"), -1);
  for (int pid : analyzer_->offsetSeriesPids(t)) {
    if (t == ST::Bitrate && pid < 0) continue;
    pidCombo_->addItem(QStringLiteral("PID 0x%1 (%2)").arg(pid, 4, 16, QLatin1Char('0')).arg(pid), pid);
  }
  const int idx = pidCombo_->findData(cur);
  if (idx >= 0) pidCombo_->setCurrentIndex(idx);
}

bool GraphicsPanel::addSeries(mats::ts::OffsetSeriesType type, int pid) {
  if (!analyzer_) return false;
  for (const Entry& e : series_)
    if (e.type == type && e.pid == pid) return true;
  Entry e;
  e.type = type;
  e.pid = pid;
  e.samples = analyzer_->offsetSeries(type, pid);
  if (e.samples.empty()) return false;
  const ThemeManager& tm = ThemeManager::instance();
  const QColor color = tm.seriesColor(colorIndex_++ % 8);
  e.plotId = plot_->addSeries(QStringLiteral("%1(0x%2)").arg(QLatin1String(typeDef(type).name)).arg(pid, 4, 16, QLatin1Char('0')), color);
  e.chip = makeChip(e);
  series_.push_back(std::move(e));
  updateChip(series_.back());
  updateUnits();
  refresh();
  return true;
}

void GraphicsPanel::addDefaultSeries() {
  if (!analyzer_ || !series_.empty()) return;
  const mats::ts::TsSnapshot snap = analyzer_->snapshot(false, false);
  for (const mats::ts::ServiceInfo& s : snap.services) {
    for (const mats::ts::ServiceComponent& c : s.components)
      if (c.kind == mats::ts::PidKind::Video) {
        addSeries(ST::Pts, c.pid);
        break;
      }
    if (s.pcrPid != 0x1FFF) addSeries(ST::Pcr, s.pcrPid);
    if (!series_.empty()) return;
  }
  const std::vector<int> pts = analyzer_->offsetSeriesPids(ST::Pts);
  if (!pts.empty()) addSeries(ST::Pts, pts.front());
}

QWidget* GraphicsPanel::makeChip(Entry& e) {
  auto* chip = new QToolButton(chips_->parentWidget());
  chip->setAutoRaise(true);
  chip->setToolTip(tr("Click to remove the series from the plot"));
  const int id = e.plotId;
  connect(chip, &QToolButton::clicked, this, [this, id]() { removeEntry(id); });
  chips_->insertWidget(chips_->count() - 1, chip);
  return chip;
}

void GraphicsPanel::updateChip(Entry& e) {
  auto* chip = qobject_cast<QToolButton*>(e.chip);
  if (!chip) return;
  QString range;
  if (!e.samples.empty()) {
    double lo = e.samples.front().value, hi = lo;
    for (const mats::ts::OffsetSample& s : e.samples) {
      lo = std::min(lo, s.value);
      hi = std::max(hi, s.value);
    }
    const double scale = e.type == ST::Pcr ? 1.0 / 300.0 : 1.0;
    range = QStringLiteral(" [%1:%2]").arg(qlonglong(std::llround(lo * scale))).arg(qlonglong(std::llround(hi * scale)));
  }
  chip->setText(QStringLiteral("%1(0x%2)%3  ×").arg(QLatin1String(typeDef(e.type).name)).arg(e.pid, 4, 16, QLatin1Char('0')).arg(range));
  const QColor c = plot_->seriesColor(e.plotId);
  chip->setStyleSheet(QStringLiteral("QToolButton { color: %1; border-bottom: 2px solid %1; padding: 1px 4px; }").arg(c.name()));
}

void GraphicsPanel::removeEntry(int plotId) {
  for (size_t i = 0; i < series_.size(); ++i) {
    if (series_[i].plotId != plotId) continue;
    plot_->removeSeries(plotId);
    if (series_[i].chip) series_[i].chip->deleteLater();
    series_.erase(series_.begin() + long(i));
    break;
  }
  updateUnits();
  redecimate();
}

void GraphicsPanel::updateUnits() {
  QString unit;
  bool mixed = false;
  for (const Entry& e : series_) {
    const QString u = QLatin1String(typeDef(e.type).unit);
    if (unit.isEmpty())
      unit = u;
    else if (u != unit)
      mixed = true;
  }
  plot_->setNormalized(mixed);
  plot_->setYUnit(mixed ? QString() : unit == QLatin1String("90 kHz") ? QString() : unit);
}

void GraphicsPanel::refresh() {
  if (!analyzer_) return;
  double x0 = 0, x1 = 1;
  bool any = false;
  for (Entry& e : series_) {
    e.samples = analyzer_->offsetSeries(e.type, e.pid);
    updateChip(e);
    if (e.samples.empty()) continue;
    if (!any) {
      x0 = double(e.samples.front().offset);
      x1 = double(e.samples.back().offset);
      any = true;
    }
    x0 = std::min(x0, double(e.samples.front().offset));
    x1 = std::max(x1, double(e.samples.back().offset));
  }
  if (pidCombo_->count() == 0) refillPids();
  if (any) plot_->setDataRange(x0, x1);
  redecimate();
}

void GraphicsPanel::redecimate() {
  const int w = std::max(50, plot_->plotWidthPx());
  for (const Entry& e : series_) {
    const std::vector<mats::ts::OffsetSample> d = mats::ts::decimateMinMax(e.samples, size_t(w), int64_t(plot_->viewX0()), int64_t(std::ceil(plot_->viewX1())));
    plot_->setSeriesPoints(e.plotId, toPoints(d, e.type == ST::Pcr ? 1.0 / 300.0 : 1.0));  // PCR in 90 kHz units: comparable with PTS
  }
}

// ================================================================================================ time dynamics

TimeDynamicsPanel::TimeDynamicsPanel(QWidget* parent) : QWidget(parent) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  v->setSpacing(2);
  auto* bar = new QHBoxLayout();
  modeCombo_ = new QComboBox(this);
  modeCombo_->addItem(tr("PTS only"), int(Mode::PtsOnly));
  modeCombo_->addItem(tr("PTS/DTS dynamics"), int(Mode::PtsDtsDynamics));
  modeCombo_->addItem(tr("PTS - PCR"), int(Mode::PtsMinusPcr));
  modeCombo_->setToolTip(tr("PTS only: PTS(n) - PTS(n-1) in presentation order\nPTS/DTS dynamics: PTS - DTS of every PES\nPTS - PCR: decoder buffer delay at PES arrival"));
  pidCombo_ = new QComboBox(this);
  pidCombo_->setMinimumContentsLength(14);
  pidCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  QToolButton* fit = toolButton(this, QStringLiteral("zoom_fit"), tr("Fit"));
  QToolButton* zin = toolButton(this, QStringLiteral("zoom_in"), tr("Zoom in"));
  QToolButton* zout = toolButton(this, QStringLiteral("zoom_out"), tr("Zoom out"));
  bar->addWidget(modeCombo_);
  bar->addWidget(pidCombo_);
  bar->addSpacing(8);
  bar->addWidget(fit);
  bar->addWidget(zin);
  bar->addWidget(zout);
  stats_ = new QLabel(this);
  stats_->setObjectName(QStringLiteral("statusLabel"));
  stats_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  stats_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  bar->addWidget(stats_, 1);
  v->addLayout(bar);
  plot_ = new SaOffsetPlot(this);
  plot_->setYUnit(QStringLiteral("ms"));
  plot_->setEmptyText(tr("No PES timing yet"));
  plotId_ = plot_->addSeries(tr("delta"), ThemeManager::instance().seriesColor(0), SaOffsetPlot::Style::Impulses);
  plot_->setHoverFormatter([this](int, double x, double y) { return hoverText(x, y); });
  v->addWidget(plot_, 1);
  connect(modeCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { reload(); });
  connect(pidCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { reload(); });
  connect(fit, &QToolButton::clicked, plot_, &SaOffsetPlot::fitAll);
  connect(zin, &QToolButton::clicked, this, [this]() { plot_->zoom(2.0); });
  connect(zout, &QToolButton::clicked, this, [this]() { plot_->zoom(0.5); });
  connect(plot_, &SaOffsetPlot::viewChanged, this, [this](double, double, int) { redecimate(); });
  connect(plot_, &SaOffsetPlot::clicked, this, [this](double x) { Q_EMIT offsetClicked(qint64(x)); });
}

void TimeDynamicsPanel::setAnalyzer(std::shared_ptr<mats::ts::TsAnalyzer> analyzer) {
  analyzer_ = std::move(analyzer);
  values_.clear();
  pts_.clear();
  refillPids();
  reload();
}

void TimeDynamicsPanel::setMode(Mode m) { modeCombo_->setCurrentIndex(int(m)); }

bool TimeDynamicsPanel::selectPid(int pid) {
  const int idx = pidCombo_->findData(pid);
  if (idx < 0) return false;
  pidCombo_->setCurrentIndex(idx);
  return true;
}

void TimeDynamicsPanel::refillPids() {
  const QVariant cur = pidCombo_->currentData();
  const QSignalBlocker block(pidCombo_);
  pidCombo_->clear();
  if (!analyzer_) return;
  const mats::ts::TsSnapshot snap = analyzer_->snapshot(false, false);
  for (int pid : analyzer_->offsetSeriesPids(ST::Pts)) {
    QString label = QStringLiteral("PID 0x%1").arg(pid, 4, 16, QLatin1Char('0'));
    if (const mats::ts::PidInfo* p = snap.findPid(uint16_t(pid))) {
      if (!p->serviceIds.empty()) label = QStringLiteral("#%1 ").arg(p->serviceIds.front()) + label;
      label += QStringLiteral(" %1").arg(QString::fromStdString(p->codec));
    }
    pidCombo_->addItem(label, pid);
  }
  int idx = pidCombo_->findData(cur);
  if (idx < 0) {
    // default: first video PID
    for (int i = 0; i < pidCombo_->count(); ++i) {
      const mats::ts::PidInfo* p = snap.findPid(uint16_t(pidCombo_->itemData(i).toInt()));
      if (p && p->kind == mats::ts::PidKind::Video) {
        idx = i;
        break;
      }
    }
  }
  pidCombo_->setCurrentIndex(std::max(0, idx));
}

void TimeDynamicsPanel::refresh() {
  if (!analyzer_) return;
  if (pidCombo_->count() == 0 || pidCombo_->count() != int(analyzer_->offsetSeriesPids(ST::Pts).size())) refillPids();
  reload();
}

void TimeDynamicsPanel::reload() {
  values_.clear();
  pts_.clear();
  if (analyzer_ && pidCombo_->currentIndex() >= 0) {
    const int pid = pidCombo_->currentData().toInt();
    pts_ = analyzer_->offsetSeries(ST::Pts, pid);
    switch (Mode(modeCombo_->currentData().toInt())) {
      case Mode::PtsOnly: values_ = analyzer_->offsetSeries(ST::PtsDelta, pid); break;
      case Mode::PtsMinusPcr: values_ = analyzer_->offsetSeries(ST::PtsMinusPcr, pid); break;
      case Mode::PtsDtsDynamics: {
        const std::vector<mats::ts::OffsetSample> dts = analyzer_->offsetSeries(ST::Dts, pid);
        // PTS - DTS per PES (same offset); PES without DTS have PTS == DTS
        size_t k = 0;
        for (const mats::ts::OffsetSample& p : pts_) {
          while (k < dts.size() && dts[k].offset < p.offset) ++k;
          mats::ts::OffsetSample s = p;
          s.value = (k < dts.size() && dts[k].offset == p.offset) ? double(mats::ptsDiff(int64_t(p.value), int64_t(dts[k].value))) / 90.0 : 0.0;
          values_.push_back(s);
        }
        break;
      }
    }
  }
  if (!values_.empty()) {
    double lo = values_.front().value, hi = lo, sum = 0;
    for (const mats::ts::OffsetSample& s : values_) {
      lo = std::min(lo, s.value);
      hi = std::max(hi, s.value);
      sum += s.value;
    }
    stats_->setText(tr("%1 PES, min %2 / avg %3 / max %4 ms").arg(values_.size()).arg(lo, 0, 'f', 1).arg(sum / double(values_.size()), 0, 'f', 1).arg(hi, 0, 'f', 1));
    plot_->setDataRange(double(values_.front().offset), double(values_.back().offset));
  } else {
    stats_->setText(analyzer_ ? tr("no samples") : QString());
  }
  redecimate();
}

void TimeDynamicsPanel::redecimate() {
  const int w = std::max(50, plot_->plotWidthPx());
  plot_->setSeriesPoints(plotId_, toPoints(mats::ts::decimateMinMax(values_, size_t(w), int64_t(plot_->viewX0()), int64_t(std::ceil(plot_->viewX1())))));
}

QString TimeDynamicsPanel::hoverText(double x, double y) const {
  QString pts;
  auto it = std::lower_bound(pts_.begin(), pts_.end(), int64_t(x), [](const mats::ts::OffsetSample& s, int64_t o) { return s.offset < o; });
  if (it != pts_.end() && it->offset == int64_t(x)) pts = QString::fromStdString(mats::ts::formatPtsValue(int64_t(it->value)));
  return tr("Offset: %1\nPTS: %2\nDelta: %3 ms (%4)").arg(SaOffsetPlot::hexOffset(x), pts.isEmpty() ? QStringLiteral("-") : pts).arg(y, 0, 'f', 3).arg(qlonglong(std::llround(y * 90.0)));
}

}  // namespace mats::gui::sa
