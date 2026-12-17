#include "modules/monitor/pages/MonitorPages.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/monitor/model/MonitorModel.h"
#include "widgets/Etr290GridWidget.h"
#include "widgets/GaugeWidget.h"
#include "widgets/PlotWidget.h"
#include "widgets/TableWidgetBase.h"
#include "widgets/VideoView.h"

namespace mats::gui::monitor {

// =========================================================================================== Thumbs

class ThumbCanvas : public QWidget {
 public:
  ThumbCanvas(MonitorModel* model, QWidget* parent) : QWidget(parent), model_(model) {}
  int columns = 4;
  QString search;
  std::function<void(const QString&, int)> onActivated;

  void relayout() {
    entries_.clear();
    for (const InputStatus& in : model_->inputs())
      for (const ProgramStatus& p : in.programs) {
        if (p.radio) continue;
        if (!search.isEmpty() && !p.name.contains(search, Qt::CaseInsensitive) && !in.name.contains(search, Qt::CaseInsensitive)) continue;
        entries_.append({in.id, p.programNumber});
      }
    const int cw = cellWidth();
    const int ch = cw * 9 / 16 + 20;
    const int rows = (int(entries_.size()) + columns - 1) / qMax(1, columns);
    setMinimumHeight(rows * (ch + kGap) + kGap);
    update();
  }
  int count() const { return int(entries_.size()); }

 protected:
  void resizeEvent(QResizeEvent*) override { relayout(); }
  void paintEvent(QPaintEvent* e) override {
    QPainter p(this);
    const ThemeManager& tm = ThemeManager::instance();
    p.fillRect(rect(), tm.background());
    for (int i = 0; i < entries_.size(); ++i) {
      const QRect r = cellRect(i);
      if (!r.intersects(e->rect())) continue;
      const InputStatus* in = model_->input(entries_[i].first);
      if (!in) continue;
      for (const ProgramStatus& prog : in->programs) {
        if (prog.programNumber != entries_[i].second) continue;
        const QRect pic(r.left(), r.top(), r.width(), r.width() * 9 / 16);
        if (prog.thumbnail.isNull())
          p.fillRect(pic, Qt::black);
        else
          p.drawImage(pic, prog.thumbnail);
        if (prog.state != State::Ok) {
          p.setPen(QPen(stateColor(prog.state), 3));
          p.drawRect(pic.adjusted(1, 1, -2, -2));
        }
        p.setPen(tm.foreground());
        p.drawText(QRect(r.left(), pic.bottom() + 2, r.width(), 18), Qt::AlignCenter,
                   fontMetrics().elidedText(prog.name, Qt::ElideRight, r.width()));
      }
    }
  }
  void mouseDoubleClickEvent(QMouseEvent* e) override {
    const QPoint pt = compat::pos(e).toPoint();
    for (int i = 0; i < entries_.size(); ++i)
      if (cellRect(i).contains(pt) && onActivated) onActivated(entries_[i].first, entries_[i].second);
  }

 private:
  static constexpr int kGap = 8;
  int cellWidth() const { return qMax(40, (width() - kGap * (columns + 1)) / qMax(1, columns)); }
  QRect cellRect(int i) const {
    const int cw = cellWidth();
    const int ch = cw * 9 / 16 + 20;
    return QRect(kGap + (i % columns) * (cw + kGap), kGap + (i / columns) * (ch + kGap), cw, ch);
  }
  MonitorModel* model_;
  QVector<QPair<QString, int>> entries_;
};

ThumbsPage::ThumbsPage(MonitorModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Grid:"), this));
  grid_ = new QSlider(Qt::Horizontal, this);
  grid_->setRange(1, 10);
  grid_->setValue(4);
  grid_->setMaximumWidth(160);
  gridLabel_ = new QLabel(QStringLiteral("4"), this);
  search_ = new QLineEdit(this);
  search_->setPlaceholderText(tr("Search service / input..."));
  search_->setClearButtonEnabled(true);
  search_->setMaximumWidth(260);
  bar->addWidget(grid_);
  bar->addWidget(gridLabel_);
  bar->addStretch(1);
  bar->addWidget(new QLabel(tr("Search:"), this));
  bar->addWidget(search_);
  v->addLayout(bar);
  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  canvas_ = new ThumbCanvas(model_, scroll);
  canvas_->onActivated = [this](const QString& in, int prog) { Q_EMIT programActivated(in, prog); };
  scroll->setWidget(canvas_);
  v->addWidget(scroll, 1);
  connect(grid_, &QSlider::valueChanged, this, &ThumbsPage::setColumns);
  connect(search_, &QLineEdit::textChanged, this, [this](const QString& t) {
    canvas_->search = t.trimmed();
    canvas_->relayout();
  });
  connect(model_, &MonitorModel::inputsChanged, canvas_, [this]() { canvas_->relayout(); });
  connect(model_, &MonitorModel::inputChanged, canvas_, [this](const QString&) { canvas_->update(); });
  connect(model_, &MonitorModel::thumbnailChanged, canvas_, [this](const QString&, int) {
    if (isVisible()) canvas_->update();
  });
}

void ThumbsPage::setColumns(int columns) {
  canvas_->columns = qBound(1, columns, 10);
  gridLabel_->setText(QString::number(canvas_->columns));
  if (grid_->value() != canvas_->columns) grid_->setValue(canvas_->columns);
  canvas_->relayout();
}

int ThumbsPage::visibleCount() const { return canvas_->count(); }

// =========================================================================================== Video quality

VideoQualityPage::VideoQualityPage(MonitorModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Service:"), this));
  program_ = new QComboBox(this);
  program_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(program_);
  title_ = new QLabel(this);
  title_->setObjectName(QStringLiteral("sectionTitle"));
  bar->addSpacing(12);
  bar->addWidget(title_, 1);
  v->addLayout(bar);
  auto* split = new QSplitter(Qt::Vertical, this);
  auto* plots = new QWidget(split);
  auto* pv = new QVBoxLayout(plots);
  pv->setContentsMargins(0, 0, 0, 0);
  const ThemeManager& tm = ThemeManager::instance();
  vqPlot_ = new PlotWidget(plots);
  vqPlot_->setTitle(tr("No-reference video quality"));
  vqPlot_->setYLabel(tr("artefacts"), QStringLiteral("%"));
  vqPlot_->setXAxisTime(true);
  vqPlot_->setYRange(0, 100);
  sBlocking_ = vqPlot_->addSeries(tr("Blocking"), tm.error());
  sBlurring_ = vqPlot_->addSeries(tr("Blurring"), tm.ok());
  sRinging_ = vqPlot_->addSeries(tr("Ringing"), tm.seriesColor(0));
  bitratePlot_ = new PlotWidget(plots);
  bitratePlot_->setYLabel(tr("bitrate"), QStringLiteral("Mbit/s"));
  bitratePlot_->setXAxisTime(true);
  sBitrate_ = bitratePlot_->addSeries(tr("Bitrate"), tm.seriesColor(4), PlotWidget::Style::Area);
  pv->addWidget(vqPlot_, 3);
  pv->addWidget(bitratePlot_, 2);
  split->addWidget(plots);
  auto* lower = new QWidget(split);
  auto* lh = new QHBoxLayout(lower);
  lh->setContentsMargins(0, 0, 0, 0);
  auto gauge = [lower](const QString& title, double warn, double err) {
    auto* g = new GaugeWidget(lower);
    g->setTitle(title);
    g->setUnit(QStringLiteral("%"));
    g->setRange(0, 100);
    g->setZones(warn, err);
    return g;
  };
  blurring_ = gauge(tr("Blurring"), 40, 70);
  ringing_ = gauge(tr("Ringing"), 20, 50);
  blocking_ = gauge(tr("Blocking"), 30, 60);
  lh->addWidget(blurring_, 1);
  lh->addWidget(ringing_, 1);
  lh->addWidget(blocking_, 1);
  auto* tv = new QVBoxLayout();
  thumb_ = new VideoView(lower);
  thumb_->setMinimumSize(200, 112);
  thumbInfo_ = new QLabel(lower);
  thumbInfo_->setObjectName(QStringLiteral("statusLabel"));
  thumbInfo_->setAlignment(Qt::AlignCenter);
  tv->addWidget(thumb_, 1);
  tv->addWidget(thumbInfo_);
  lh->addLayout(tv, 1);
  split->addWidget(lower);
  split->setStretchFactor(0, 3);
  split->setStretchFactor(1, 2);
  v->addWidget(split, 1);
  connect(program_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { reload(); });
  connect(model_, &MonitorModel::inputsChanged, this, &VideoQualityPage::refreshPrograms);
  connect(model_, &MonitorModel::inputChanged, this, [this](const QString&) {  // programs discovered later (live inputs)
    QStringList keys;
    for (const InputStatus& in : model_->inputs())
      for (const ProgramStatus& p : in.programs)
        if (!p.radio) keys << QStringLiteral("%1/%2|%3").arg(in.id).arg(p.programNumber).arg(p.name);
    QStringList cur;
    for (int i = 0; i < program_->count(); ++i)
      cur << program_->itemData(i).toString() + QLatin1Char('|') + program_->itemText(i).section(QStringLiteral(" - "), 0, 0);
    if (keys != cur) refreshPrograms();
  });
  connect(model_, &MonitorModel::vqSampleAdded, this, &VideoQualityPage::addSample);
  connect(model_, &MonitorModel::thumbnailChanged, this, [this](const QString& in, int prog) {
    if (in != currentInput() || prog != currentProgram()) return;
    if (const InputStatus* i = model_->input(in))
      for (const ProgramStatus& p : i->programs)
        if (p.programNumber == prog) {
          thumb_->setImage(p.thumbnail);
          thumbInfo_->setText(tr("Resolution: %1, Bitrate: %2 Mbps").arg(p.resolution).arg(p.bitrateBps / 1e6, 0, 'f', 3));
        }
  });
  refreshPrograms();
}

QString VideoQualityPage::currentInput() const { return program_->currentData().toString().section(QLatin1Char('/'), 0, 0); }

int VideoQualityPage::currentProgram() const { return program_->currentData().toString().section(QLatin1Char('/'), 1, 1).toInt(); }

void VideoQualityPage::refreshPrograms() {
  const QString prev = program_->currentData().toString();
  program_->blockSignals(true);
  program_->clear();
  for (const InputStatus& in : model_->inputs())
    for (const ProgramStatus& p : in.programs)
      if (!p.radio) program_->addItem(QStringLiteral("%1 - %2").arg(p.name, in.name), QStringLiteral("%1/%2").arg(in.id).arg(p.programNumber));
  const int idx = program_->findData(prev);
  program_->setCurrentIndex(idx >= 0 ? idx : 0);
  program_->blockSignals(false);
  reload();
}

void VideoQualityPage::selectProgram(const QString& inputId, int program) {
  const int idx = program_->findData(QStringLiteral("%1/%2").arg(inputId).arg(program));
  if (idx >= 0) program_->setCurrentIndex(idx);
}

void VideoQualityPage::reload() {
  const QVector<VqSample> hist = model_->vqHistory(currentInput(), currentProgram());
  QVector<QPointF> a, b, c, d;
  for (const VqSample& s : hist) {
    a.append(QPointF(s.timeSec, s.blocking));
    b.append(QPointF(s.timeSec, s.blurring));
    c.append(QPointF(s.timeSec, s.ringing));
    d.append(QPointF(s.timeSec, s.bitrateMbps));
  }
  vqPlot_->setSeriesData(sBlocking_, a);
  vqPlot_->setSeriesData(sBlurring_, b);
  vqPlot_->setSeriesData(sRinging_, c);
  bitratePlot_->setSeriesData(sBitrate_, d);
  for (GaugeWidget* g : {blurring_, ringing_, blocking_}) g->resetMinMax();
  for (const VqSample& s : hist) {
    blurring_->setValue(s.blurring);
    ringing_->setValue(s.ringing);
    blocking_->setValue(s.blocking);
  }
  const InputStatus* in = model_->input(currentInput());
  thumb_->clearImage();
  thumbInfo_->clear();
  title_->clear();
  if (!in) return;
  for (const ProgramStatus& p : in->programs) {
    if (p.programNumber != currentProgram()) continue;
    title_->setText(tr("%1 (PID: %2) on %3").arg(p.name).arg(p.videoPid).arg(in->title()));
    if (!p.thumbnail.isNull()) thumb_->setImage(p.thumbnail);
    thumbInfo_->setText(tr("Resolution: %1, Bitrate: %2 Mbps").arg(p.resolution).arg(p.bitrateBps / 1e6, 0, 'f', 3));
  }
}

void VideoQualityPage::addSample(const QString& inputId, int program, const VqSample& s) {
  if (inputId != currentInput() || program != currentProgram()) return;
  vqPlot_->appendPoint(sBlocking_, s.timeSec, s.blocking);
  vqPlot_->appendPoint(sBlurring_, s.timeSec, s.blurring);
  vqPlot_->appendPoint(sRinging_, s.timeSec, s.ringing);
  bitratePlot_->appendPoint(sBitrate_, s.timeSec, s.bitrateMbps);
  blurring_->setValue(s.blurring);
  ringing_->setValue(s.ringing);
  blocking_->setValue(s.blocking);
}

// =========================================================================================== Loudness

LoudnessPage::LoudnessPage(MonitorModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* bar = new QHBoxLayout();
  auto spin = [this](double lo, double hi, double val, const QString& suffix) {
    auto* s = new QDoubleSpinBox(this);
    s->setRange(lo, hi);
    s->setDecimals(1);
    s->setValue(val);
    s->setSuffix(suffix);
    connect(s, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { reload(); });
    return s;
  };
  target_ = spin(-40, -10, -23, tr(" LUFS"));
  tolerance_ = spin(0.1, 6, 1, tr(" LU"));
  truePeak_ = spin(-10, 0, -1, tr(" dBTP"));
  bar->addWidget(new QLabel(tr("Target:"), this));
  bar->addWidget(target_);
  bar->addWidget(new QLabel(tr("+/-"), this));
  bar->addWidget(tolerance_);
  bar->addWidget(new QLabel(tr("Max true peak:"), this));
  bar->addWidget(truePeak_);
  summary_ = new QLabel(this);
  summary_->setObjectName(QStringLiteral("statusLabel"));
  bar->addStretch(1);
  bar->addWidget(summary_);
  v->addLayout(bar);
  table_ = new TableWidgetBase({tr("Input"), tr("Program"), tr("Service"), tr("Audio PID"), tr("Lang"), tr("M (LUFS)"), tr("S (LUFS)"), tr("I (LUFS)"),
                                tr("LRA (LU)"), tr("True peak (dBTP)")},
                               this);
  table_->setSortingEnabled(false);
  v->addWidget(table_, 1);
  connect(model_, &MonitorModel::loudnessChanged, this, &LoudnessPage::reload);
  connect(model_, &MonitorModel::inputsChanged, this, &LoudnessPage::reload);
  reload();
}

void LoudnessPage::setTarget(double lufs, double toleranceLu, double maxTruePeak) {
  target_->setValue(lufs);
  tolerance_->setValue(toleranceLu);
  truePeak_->setValue(maxTruePeak);
}

int LoudnessPage::rowCount() const { return table_->rowCount(); }

void LoudnessPage::reload() {
  const QVector<LoudnessEntry>& rows = model_->loudness();
  if (table_->rowCount() != rows.size()) {
    table_->removeAllRows();
    for (int i = 0; i < rows.size(); ++i) table_->appendRow(QStringList(), {1, 3, 5, 6, 7, 8, 9});
  }
  const QColor good(0x22, 0xc5, 0x5e, 70), bad(0xef, 0x44, 0x44, 90);
  const double target = target_->value(), tol = tolerance_->value(), tp = truePeak_->value();
  outOfTolerance_ = 0;
  for (int r = 0; r < rows.size(); ++r) {
    const LoudnessEntry& l = rows[r];
    const InputStatus* in = model_->input(l.inputId);
    table_->setRowValues(r, {in ? in->name : l.inputId, QString::number(l.program), l.service, QString::number(l.pid), l.language,
                             QString::number(l.momentary, 'f', 1), QString::number(l.shortTerm, 'f', 1), QString::number(l.integrated, 'f', 1),
                             QString::number(l.range, 'f', 1), QString::number(l.truePeak, 'f', 1)});
    const bool iOk = std::fabs(l.integrated - target) <= tol;
    const bool sOk = std::fabs(l.shortTerm - target) <= tol * 3;
    const bool mOk = std::fabs(l.momentary - target) <= tol * 5;
    const bool tpOk = l.truePeak <= tp;
    const bool cells[] = {mOk, sOk, iOk, true, tpOk};
    for (int k = 0; k < 5; ++k)
      if (QTableWidgetItem* it = table_->item(r, 5 + k)) it->setBackground(k == 3 ? QBrush() : QBrush(cells[k] ? good : bad));
    if (!iOk || !tpOk) ++outOfTolerance_;
  }
  summary_->setText(tr("%1 audio PIDs, %2 out of tolerance").arg(rows.size()).arg(outOfTolerance_));
}

// =========================================================================================== ETR 290

Etr290Page::Etr290Page(MonitorModel* model, QWidget* parent) : QWidget(parent), model_(model) {
  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(2, 2, 2, 2);
  auto* bar = new QHBoxLayout();
  bar->addWidget(new QLabel(tr("Input:"), this));
  input_ = new QComboBox(this);
  input_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(input_);
  bar->addStretch(1);
  v->addLayout(bar);
  stack_ = new QStackedWidget(this);
  v->addWidget(stack_, 1);
  connect(input_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    if (Etr290GridWidget* g = grid(input_->currentData().toString())) stack_->setCurrentWidget(g);
  });
  connect(model_, &MonitorModel::inputsChanged, this, &Etr290Page::refreshInputs);
  connect(model_, &MonitorModel::etr290Changed, this, &Etr290Page::apply);
  refreshInputs();
}

Etr290GridWidget* Etr290Page::grid(const QString& inputId) {
  if (inputId.isEmpty()) return nullptr;
  if (Etr290GridWidget* g = grids_.value(inputId)) return g;
  auto* g = new Etr290GridWidget(stack_);
  stack_->addWidget(g);
  grids_.insert(inputId, g);
  const QHash<QString, Etr290Counter> counters = model_->etr290(inputId);
  for (auto it = counters.begin(); it != counters.end(); ++it) g->setCheck(it.key(), it->count, it->last, it->active, it->implemented);
  return g;
}

void Etr290Page::apply(const QString& inputId, const QString& code) {
  Etr290GridWidget* g = grid(inputId);
  const QHash<QString, Etr290Counter> counters = model_->etr290(inputId);
  const auto it = counters.find(code);
  if (g && it != counters.end()) g->setCheck(code, it->count, it->last, it->active, it->implemented);
}

void Etr290Page::refreshInputs() {
  const QString prev = input_->currentData().toString();
  input_->blockSignals(true);
  input_->clear();
  for (const InputStatus& in : model_->inputs()) input_->addItem(in.title(), in.id);
  for (auto it = grids_.begin(); it != grids_.end();) {
    if (!model_->input(it.key())) {
      stack_->removeWidget(it.value());
      it.value()->deleteLater();
      it = grids_.erase(it);
    } else {
      ++it;
    }
  }
  const int idx = input_->findData(prev);
  input_->setCurrentIndex(idx >= 0 ? idx : 0);
  input_->blockSignals(false);
  if (Etr290GridWidget* g = grid(input_->currentData().toString())) stack_->setCurrentWidget(g);
}

void Etr290Page::selectInput(const QString& inputId) {
  const int idx = input_->findData(inputId);
  if (idx >= 0) input_->setCurrentIndex(idx);
}

// =========================================================================================== Settings

QJsonObject MonitorSettings::toJson() const {
  QJsonObject o;
  o.insert(QStringLiteral("snmpEnabled"), snmpEnabled);
  QJsonArray t;
  for (const SnmpTarget& s : targets) {
    QJsonObject j;
    j.insert(QStringLiteral("host"), s.host);
    j.insert(QStringLiteral("port"), s.port);
    j.insert(QStringLiteral("community"), s.community);
    t.append(j);
  }
  o.insert(QStringLiteral("snmpTargets"), t);
  o.insert(QStringLiteral("heartbeat"), heartbeatSec);
  o.insert(QStringLiteral("blurring"), blurringThreshold);
  o.insert(QStringLiteral("ringing"), ringingThreshold);
  o.insert(QStringLiteral("blocking"), blockingThreshold);
  o.insert(QStringLiteral("loudnessTarget"), loudnessTarget);
  o.insert(QStringLiteral("loudnessTolerance"), loudnessTolerance);
  o.insert(QStringLiteral("maxTruePeak"), maxTruePeak);
  o.insert(QStringLiteral("silence"), silenceSec);
  o.insert(QStringLiteral("freeze"), freezeSec);
  o.insert(QStringLiteral("black"), blackSec);
  o.insert(QStringLiteral("webEnabled"), webEnabled);
  o.insert(QStringLiteral("webPort"), webPort);
  o.insert(QStringLiteral("webBind"), webBind);
  return o;
}

MonitorSettings MonitorSettings::fromJson(const QJsonObject& o) {
  MonitorSettings s;
  s.snmpEnabled = o.value(QStringLiteral("snmpEnabled")).toBool(s.snmpEnabled);
  for (const QJsonValue& v : o.value(QStringLiteral("snmpTargets")).toArray()) {
    const QJsonObject j = v.toObject();
    s.targets.append({j.value(QStringLiteral("host")).toString(), j.value(QStringLiteral("port")).toInt(162),
                      j.value(QStringLiteral("community")).toString(QStringLiteral("public"))});
  }
  s.heartbeatSec = o.value(QStringLiteral("heartbeat")).toInt(s.heartbeatSec);
  s.blurringThreshold = o.value(QStringLiteral("blurring")).toDouble(s.blurringThreshold);
  s.ringingThreshold = o.value(QStringLiteral("ringing")).toDouble(s.ringingThreshold);
  s.blockingThreshold = o.value(QStringLiteral("blocking")).toDouble(s.blockingThreshold);
  s.loudnessTarget = o.value(QStringLiteral("loudnessTarget")).toDouble(s.loudnessTarget);
  s.loudnessTolerance = o.value(QStringLiteral("loudnessTolerance")).toDouble(s.loudnessTolerance);
  s.maxTruePeak = o.value(QStringLiteral("maxTruePeak")).toDouble(s.maxTruePeak);
  s.silenceSec = o.value(QStringLiteral("silence")).toDouble(s.silenceSec);
  s.freezeSec = o.value(QStringLiteral("freeze")).toDouble(s.freezeSec);
  s.blackSec = o.value(QStringLiteral("black")).toDouble(s.blackSec);
  s.webEnabled = o.value(QStringLiteral("webEnabled")).toBool(s.webEnabled);
  s.webPort = o.value(QStringLiteral("webPort")).toInt(s.webPort);
  s.webBind = o.value(QStringLiteral("webBind")).toString(s.webBind);
  return s;
}

SettingsPage::SettingsPage(QWidget* parent) : QWidget(parent) {
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* scroll = new QScrollArea(this);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget(scroll);
  auto* grid = new QGridLayout(body);
  scroll->setWidget(body);
  outer->addWidget(scroll);

  auto dspin = [body, this](double lo, double hi, double val, const QString& suffix) {
    auto* s = new QDoubleSpinBox(body);
    s->setRange(lo, hi);
    s->setDecimals(1);
    s->setValue(val);
    s->setSuffix(suffix);
    connect(s, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) { changed(); });
    return s;
  };

  // SNMP
  auto* snmp = new QGroupBox(tr("SNMP v2c traps"), body);
  auto* sv = new QVBoxLayout(snmp);
  snmpEnabled_ = new QCheckBox(tr("Send traps on alarm raise / clear (MATS-MIB)"), snmp);
  sv->addWidget(snmpEnabled_);
  targets_ = new QTableWidget(0, 3, snmp);
  targets_->setHorizontalHeaderLabels({tr("Host"), tr("Port"), tr("Community")});
  targets_->horizontalHeader()->setStretchLastSection(true);
  targets_->verticalHeader()->setVisible(false);
  targets_->setMinimumHeight(110);
  sv->addWidget(targets_);
  auto* tb = new QHBoxLayout();
  auto* add = new QPushButton(tr("Add target"), snmp);
  auto* remove = new QPushButton(tr("Remove"), snmp);
  auto* test = new QPushButton(tr("Send test trap"), snmp);
  heartbeat_ = new QSpinBox(snmp);
  heartbeat_->setRange(0, 3600);
  heartbeat_->setSuffix(tr(" s"));
  heartbeat_->setSpecialValueText(tr("off"));
  tb->addWidget(add);
  tb->addWidget(remove);
  tb->addWidget(test);
  tb->addStretch(1);
  tb->addWidget(new QLabel(tr("Heartbeat:"), snmp));
  tb->addWidget(heartbeat_);
  sv->addLayout(tb);
  grid->addWidget(snmp, 0, 0);
  connect(snmpEnabled_, &QCheckBox::toggled, this, [this](bool) { changed(); });
  connect(heartbeat_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { changed(); });
  connect(targets_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem*) { changed(); });
  connect(add, &QPushButton::clicked, this, [this]() {
    const int r = targets_->rowCount();
    targets_->insertRow(r);
    targets_->setItem(r, 0, new QTableWidgetItem(QStringLiteral("127.0.0.1")));
    targets_->setItem(r, 1, new QTableWidgetItem(QStringLiteral("162")));
    targets_->setItem(r, 2, new QTableWidgetItem(QStringLiteral("public")));
    changed();
  });
  connect(remove, &QPushButton::clicked, this, [this]() {
    if (targets_->currentRow() >= 0) targets_->removeRow(targets_->currentRow());
    changed();
  });
  connect(test, &QPushButton::clicked, this, &SettingsPage::testTrapRequested);

  // Thresholds
  auto* th = new QGroupBox(tr("Alarm thresholds"), body);
  auto* tf = new QFormLayout(th);
  blurring_ = dspin(0, 100, 40, tr(" %"));
  ringing_ = dspin(0, 100, 20, tr(" %"));
  blocking_ = dspin(0, 100, 30, tr(" %"));
  loudTarget_ = dspin(-40, -10, -23, tr(" LUFS"));
  loudTol_ = dspin(0.1, 6, 1, tr(" LU"));
  truePeak_ = dspin(-10, 0, -1, tr(" dBTP"));
  silence_ = dspin(0.1, 120, 3, tr(" s"));
  freeze_ = dspin(0.1, 120, 2, tr(" s"));
  black_ = dspin(0.1, 120, 2, tr(" s"));
  tf->addRow(tr("VQ blurring:"), blurring_);
  tf->addRow(tr("VQ ringing:"), ringing_);
  tf->addRow(tr("VQ blocking:"), blocking_);
  tf->addRow(tr("Loudness target:"), loudTarget_);
  tf->addRow(tr("Loudness tolerance:"), loudTol_);
  tf->addRow(tr("Max true peak:"), truePeak_);
  tf->addRow(tr("Silence after:"), silence_);
  tf->addRow(tr("Freeze after:"), freeze_);
  tf->addRow(tr("Black after:"), black_);
  grid->addWidget(th, 0, 1, 2, 1);

  // Web dashboard
  auto* web = new QGroupBox(tr("Web dashboard"), body);
  auto* wf = new QFormLayout(web);
  webEnabled_ = new QCheckBox(tr("Serve the web dashboard (mats_monitor HTTP server)"), web);
  webPort_ = new QSpinBox(web);
  webPort_->setRange(1, 65535);
  webPort_->setValue(1570);
  webBind_ = new QLineEdit(QStringLiteral("0.0.0.0"), web);
  webUrl_ = new QLabel(web);
  webUrl_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  auto* open = new QPushButton(tr("Open in browser"), web);
  wf->addRow(webEnabled_);
  wf->addRow(tr("Port:"), webPort_);
  wf->addRow(tr("Bind address:"), webBind_);
  wf->addRow(tr("URL:"), webUrl_);
  wf->addRow(QString(), open);
  grid->addWidget(web, 1, 0);
  connect(webEnabled_, &QCheckBox::toggled, this, [this](bool) { changed(); });
  connect(webPort_, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { changed(); });
  connect(webBind_, &QLineEdit::editingFinished, this, &SettingsPage::changed);
  connect(open, &QPushButton::clicked, this, [this]() { QDesktopServices::openUrl(QUrl(dashboardUrl())); });
  auto* note = new QLabel(tr("While monitoring runs, mats_monitor serves the web dashboard and sends SNMP traps with these settings "
                             "(changes apply immediately); the test trap is sent even when monitoring is stopped."),
                          body);
  note->setObjectName(QStringLiteral("placeholderNote"));
  note->setWordWrap(true);
  grid->addWidget(note, 2, 0, 1, 2);
  grid->setRowStretch(3, 1);
  setSettings(MonitorSettings());
}

QString SettingsPage::dashboardUrl() const {
  const QString host = webBind_->text().trimmed().isEmpty() || webBind_->text().trimmed() == QLatin1String("0.0.0.0") ? QStringLiteral("localhost")
                                                                                                                        : webBind_->text().trimmed();
  return QStringLiteral("http://%1:%2/#/Dashboard").arg(host).arg(webPort_->value());
}

void SettingsPage::changed() {
  webUrl_->setText(dashboardUrl());
  if (!loading_) Q_EMIT settingsChanged();
}

MonitorSettings SettingsPage::settings() const {
  MonitorSettings s;
  s.snmpEnabled = snmpEnabled_->isChecked();
  for (int r = 0; r < targets_->rowCount(); ++r) {
    MonitorSettings::SnmpTarget t;
    t.host = targets_->item(r, 0) ? targets_->item(r, 0)->text() : QString();
    t.port = targets_->item(r, 1) ? targets_->item(r, 1)->text().toInt() : 162;
    t.community = targets_->item(r, 2) ? targets_->item(r, 2)->text() : QStringLiteral("public");
    if (!t.host.isEmpty()) s.targets.append(t);
  }
  s.heartbeatSec = heartbeat_->value();
  s.blurringThreshold = blurring_->value();
  s.ringingThreshold = ringing_->value();
  s.blockingThreshold = blocking_->value();
  s.loudnessTarget = loudTarget_->value();
  s.loudnessTolerance = loudTol_->value();
  s.maxTruePeak = truePeak_->value();
  s.silenceSec = silence_->value();
  s.freezeSec = freeze_->value();
  s.blackSec = black_->value();
  s.webEnabled = webEnabled_->isChecked();
  s.webPort = webPort_->value();
  s.webBind = webBind_->text().trimmed();
  return s;
}

void SettingsPage::setSettings(const MonitorSettings& s) {
  loading_ = true;
  snmpEnabled_->setChecked(s.snmpEnabled);
  targets_->setRowCount(0);
  for (const MonitorSettings::SnmpTarget& t : s.targets) {
    const int r = targets_->rowCount();
    targets_->insertRow(r);
    targets_->setItem(r, 0, new QTableWidgetItem(t.host));
    targets_->setItem(r, 1, new QTableWidgetItem(QString::number(t.port)));
    targets_->setItem(r, 2, new QTableWidgetItem(t.community));
  }
  heartbeat_->setValue(s.heartbeatSec);
  blurring_->setValue(s.blurringThreshold);
  ringing_->setValue(s.ringingThreshold);
  blocking_->setValue(s.blockingThreshold);
  loudTarget_->setValue(s.loudnessTarget);
  loudTol_->setValue(s.loudnessTolerance);
  truePeak_->setValue(s.maxTruePeak);
  silence_->setValue(s.silenceSec);
  freeze_->setValue(s.freezeSec);
  black_->setValue(s.blackSec);
  webEnabled_->setChecked(s.webEnabled);
  webPort_->setValue(s.webPort);
  webBind_->setText(s.webBind);
  webUrl_->setText(dashboardUrl());
  loading_ = false;
}

}  // namespace mats::gui::monitor
