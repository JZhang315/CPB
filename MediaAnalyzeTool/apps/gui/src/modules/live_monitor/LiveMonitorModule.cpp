#include "modules/live_monitor/LiveMonitorModule.h"

#include <QAction>
#include <QDateTime>
#include <QFile>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMetaMethod>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <cmath>

#include "app/DummyData.h"
#include "app/ThemeManager.h"
#include "modules/live_monitor/LiveRuntime.h"
#include "widgets/JsonTreeView.h"
#include "widgets/PlotWidget.h"
#include "widgets/TableWidgetBase.h"
#include "widgets/VideoView.h"

namespace mats::gui {

namespace {
enum Col { CName = 0, CUrl, CProto, CState, CBitrate, CJitter, CLoss, CMdi, CMos };
constexpr int kMaxHistory = 3600;
enum Kpi { KBitrate = 0, KJitter, KLoss, KDf, KMlr, KMos };
}  // namespace

LiveMonitorModule::LiveMonitorModule(QWidget* parent) : ModuleWidget(parent) {
  startAction_ = makeAction(QStringLiteral("run"), tr("Start"), tr("Start receiving all inputs"));
  stopAction_ = makeAction(QStringLiteral("stop"), tr("Stop"));
  stopAction_->setEnabled(false);
  addAction_ = makeAction(QStringLiteral("add"), tr("Add input"), tr("Add a live input (File > Open URL offers all options)"));
  removeAction_ = makeAction(QStringLiteral("remove"), tr("Remove input"));
  simTimer_ = new QTimer(this);
  simTimer_->setInterval(200);
  connect(simTimer_, &QTimer::timeout, this, &LiveMonitorModule::simulateStep);
  runtime_ = new LiveRuntime(this);
  buildUi();
  connect(startAction_, &QAction::triggered, this, &LiveMonitorModule::onStart);
  connect(stopAction_, &QAction::triggered, this, [this]() {
    runtime_->stop();
    Q_EMIT stopRequested();
    setRunning(false);
  });
  connect(addAction_, &QAction::triggered, this, [this]() {
    const int n = int(inputs_.size()) + 1;
    table_->selectRow(addInput(tr("Input %1").arg(n), QStringLiteral("udp://239.2.0.%1:5000").arg(n)));
  });
  connect(removeAction_, &QAction::triggered, this, [this]() { removeInput(selectedInput()); });
}

QString LiveMonitorModule::description() const {
  return tr("Live UDP/RTP/SRT/HLS/DASH/RTMP/NDI/T2-MI inputs: QoS (jitter, loss, MDI DF:MLR), QoE and network-wide overview.");
}

QString LiveMonitorModule::protocolOf(const QString& url) {
  const QString scheme = QUrl(url).scheme().toLower();
  const QString l = url.toLower();
  if (l.contains(QLatin1String("t2mi")) || l.contains(QLatin1String("t2-mi"))) return QStringLiteral("T2-MI");
  if (scheme == QLatin1String("udp")) return QStringLiteral("UDP");
  if (scheme == QLatin1String("rtp")) return QStringLiteral("RTP");
  if (scheme == QLatin1String("srt")) return QStringLiteral("SRT");
  if (scheme == QLatin1String("rtmp") || scheme == QLatin1String("rtmps")) return QStringLiteral("RTMP");
  if (scheme == QLatin1String("ndi")) return QStringLiteral("NDI");
  if (scheme == QLatin1String("dvb")) return QStringLiteral("DVB");
  if (l.contains(QLatin1String(".mpd")) || scheme == QLatin1String("dash")) return QStringLiteral("DASH");
  if (l.contains(QLatin1String(".m3u8")) || scheme == QLatin1String("hls")) return QStringLiteral("HLS");
  if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) return QStringLiteral("HTTP");
  return QStringLiteral("File");
}

void LiveMonitorModule::buildUi() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  auto* split = new QSplitter(Qt::Vertical, this);
  table_ = new TableWidgetBase({tr("Input"), tr("URL"), tr("Protocol"), tr("State"), tr("Bitrate"), tr("Jitter"), tr("Loss"), tr("MDI DF:MLR"),
                                tr("QoE MOS")},
                               split);
  table_->setSortingEnabled(false);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->horizontalHeader()->setSectionResizeMode(CUrl, QHeaderView::Stretch);
  table_->horizontalHeader()->setStretchLastSection(false);
  connect(table_, &QTableWidget::itemSelectionChanged, this, [this]() { showInput(selectedInput()); });
  split->addWidget(table_);

  auto* detail = new QWidget(split);
  auto* dv = new QVBoxLayout(detail);
  dv->setContentsMargins(0, 0, 0, 0);
  auto* kpiRow = new QHBoxLayout();
  const QStringList kpiNames = {tr("Bitrate"), tr("Jitter"), tr("Packet loss"), tr("MDI DF"), tr("MDI MLR"), tr("QoE MOS")};
  for (int i = 0; i < 6; ++i) {
    auto* box = new QGroupBox(kpiNames[i], detail);
    auto* bl = new QVBoxLayout(box);
    kpi_[i] = new QLabel(QStringLiteral("-"), box);
    QFont f = kpi_[i]->font();
    f.setPointSizeF(f.pointSizeF() * 1.8);
    f.setBold(true);
    kpi_[i]->setFont(f);
    kpi_[i]->setAlignment(Qt::AlignCenter);
    bl->addWidget(kpi_[i]);
    kpiRow->addWidget(box, 1);
  }
  dv->addLayout(kpiRow);

  tabs_ = new QTabWidget(detail);
  // QoS
  {
    auto* w = new QWidget(tabs_);
    auto* g = new QGridLayout(w);
    g->setContentsMargins(2, 2, 2, 2);
    const ThemeManager& tm = ThemeManager::instance();
    auto mk = [w](const QString& title, const QString& label, const QString& unit) {
      auto* p = new PlotWidget(w);
      p->setTitle(title);
      p->setXAxisTime(true);
      p->setYLabel(label, unit);
      p->setVisibleSpan(300);
      return p;
    };
    bitratePlot_ = mk(tr("Bitrate"), tr("bitrate"), QStringLiteral("Mbit/s"));
    sBitrate_ = bitratePlot_->addSeries(tr("bitrate"), tm.seriesColor(0), PlotWidget::Style::Area);
    jitterPlot_ = mk(tr("Interarrival jitter"), tr("jitter"), QStringLiteral("ms"));
    sJitter_ = jitterPlot_->addSeries(tr("jitter"), tm.seriesColor(1));
    jitterPlot_->addThreshold(20.0, tm.warning(), tr("20 ms"));
    lossPlot_ = mk(tr("Packet loss"), tr("loss"), QStringLiteral("%"));
    sLoss_ = lossPlot_->addSeries(tr("loss"), tm.error(), PlotWidget::Style::Steps);
    mdiPlot_ = mk(tr("MDI (RFC 4445)"), tr("DF ms / MLR pkt/s"), QString());
    sDf_ = mdiPlot_->addSeries(tr("DF (ms)"), tm.seriesColor(2));
    sMlr_ = mdiPlot_->addSeries(tr("MLR (pkt/s)"), tm.seriesColor(3), PlotWidget::Style::Steps);
    mdiPlot_->addThreshold(50.0, tm.warning(), tr("DF 50 ms"));
    g->addWidget(bitratePlot_, 0, 0);
    g->addWidget(jitterPlot_, 0, 1);
    g->addWidget(lossPlot_, 1, 0);
    g->addWidget(mdiPlot_, 1, 1);
    tabs_->addTab(w, tr("QoS"));
  }
  // QoE
  {
    auto* w = new QWidget(tabs_);
    auto* h = new QHBoxLayout(w);
    auto* box = new QGroupBox(tr("Quality of experience"), w);
    qoeForm_ = new QFormLayout(box);
    const QStringList names = {tr("State"), tr("MOS estimate"), tr("Startup time"), tr("Stalls"), tr("Rebuffering ratio"),
                               tr("Current variant"), tr("Variant switches")};
    for (int i = 0; i < 7; ++i) {
      qoeLabels_[i] = new QLabel(QStringLiteral("-"), box);
      qoeForm_->addRow(names[i] + QLatin1Char(':'), qoeLabels_[i]);
    }
    auto* left = new QVBoxLayout();
    left->addWidget(box);
    left->addWidget(placeholderNote(tr("Measured: state, startup time (start to first picture), stalls (data interruptions) and "
                                       "rebuffering ratio. A MOS estimate and HLS/DASH variant tracking are not implemented (\"-\")."),
                                    w));
    left->addStretch(1);
    h->addLayout(left, 1);
    thumb_ = new VideoView(w);
    thumb_->setPlaceholderText(tr("no picture"));
    h->addWidget(thumb_, 2);
    tabs_->addTab(w, tr("QoE"));
  }
  protocolView_ = new JsonTreeView(tabs_);
  protocolView_->setAutoExpandDepth(2);
  tabs_->addTab(protocolView_, tr("Protocol"));
  dv->addWidget(tabs_, 1);
  split->addWidget(detail);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 3);
  split->setSizes({200, 520});
  layout->addWidget(split, 1);
}

// ---------------------------------------------------------------------------------------------- inputs

bool LiveMonitorModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  table_->selectRow(addInput(QString(), currentSource()));
  return true;
}

int LiveMonitorModule::addInput(const QString& name, const QString& url) {
  Input in;
  in.url = url;
  in.name = name.isEmpty() ? tr("%1 input %2").arg(protocolOf(url)).arg(inputs_.size() + 1) : name;
  in.state = tr("stopped");
  inputs_.append(in);
  const int idx = int(inputs_.size()) - 1;
  table_->appendRow({in.name, in.url, protocolOf(url), in.state, QString(), QString(), QString(), QString(), QString()},
                    {CBitrate, CJitter, CLoss, CMdi, CMos});
  refreshRow(idx);
  if (running_ && runtime_->isRunning()) {
    QStringList urls;
    for (const Input& i : inputs_) urls << i.url;
    runtime_->sync(urls);
  }
  return idx;
}

void LiveMonitorModule::removeInput(int index) {
  if (index < 0 || index >= inputs_.size()) return;
  inputs_.removeAt(index);
  table_->removeRow(index);
  if (running_ && runtime_->isRunning()) {
    QStringList urls;
    for (const Input& in : inputs_) urls << in.url;
    runtime_->sync(urls);
  }
  showInput(selectedInput());
}

void LiveMonitorModule::clearInputs() {
  if (runtime_) runtime_->stop();
  inputs_.clear();
  table_->removeAllRows();
  showInput(-1);
}

QString LiveMonitorModule::inputUrl(int index) const { return index >= 0 && index < inputs_.size() ? inputs_[index].url : QString(); }

int LiveMonitorModule::selectedInput() const {
  const int r = table_->currentRow();
  return r >= 0 && r < inputs_.size() ? r : -1;
}

QList<QAction*> LiveMonitorModule::toolbarActions() const { return {startAction_, stopAction_, addAction_, removeAction_}; }

QJsonObject LiveMonitorModule::saveState() const {
  QJsonObject o;
  QJsonArray arr;
  for (const Input& in : inputs_) {
    QJsonObject j;
    j.insert(QStringLiteral("name"), in.name);
    j.insert(QStringLiteral("url"), in.url);
    arr.append(j);
  }
  o.insert(QStringLiteral("inputs"), arr);
  o.insert(QStringLiteral("tab"), tabs_->currentIndex());
  return o;
}

void LiveMonitorModule::restoreState(const QJsonObject& o) {
  clearInputs();
  for (const QJsonValue& v : o.value(QStringLiteral("inputs")).toArray()) {
    const QJsonObject j = v.toObject();
    if (!j.value(QStringLiteral("url")).toString().isEmpty())
      addInput(j.value(QStringLiteral("name")).toString(), j.value(QStringLiteral("url")).toString());
  }
  tabs_->setCurrentIndex(o.value(QStringLiteral("tab")).toInt(0));
}

QString LiveMonitorModule::reportFileFilter() const { return tr("JSON report (*.json);;Input table CSV (*.csv)"); }

bool LiveMonitorModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return table_->exportCsv(path, error);
  mats::Json root = mats::Json::object();
  root.set("module", moduleId().toStdString());
  root.set("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
  mats::Json arr = mats::Json::array();
  for (const Input& in : inputs_) {
    mats::Json j = mats::Json::object();
    j.set("name", in.name.toStdString());
    j.set("url", in.url.toStdString());
    j.set("protocol", protocolOf(in.url).toStdString());
    j.set("state", in.state.toStdString());
    j.set("qos", mats::Json::object()
                     .set("bitrate_bps", in.last.bitrateBps)
                     .set("jitter_ms", in.last.jitterMs)
                     .set("loss_percent", in.last.lossPercent)
                     .set("packets", qint64(in.last.packets))
                     .set("lost", qint64(in.last.lost))
                     .set("mdi_df_ms", in.last.mdiDfMs)
                     .set("mdi_mlr", in.last.mdiMlr));
    j.set("qoe", mats::Json::object()
                     .set("mos", in.qoe.mos)
                     .set("startup_ms", in.qoe.startupMs)
                     .set("stalls", in.qoe.stalls)
                     .set("rebuffer_ratio", in.qoe.rebufferRatio)
                     .set("variant", in.qoe.variant.toStdString())
                     .set("variant_switches", in.qoe.variantSwitches));
    arr.push_back(j);
  }
  root.set("inputs", arr);
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(QByteArray::fromStdString(root.dump(2)));
  return true;
}

// ---------------------------------------------------------------------------------------------- data

void LiveMonitorModule::appendBounded(QVector<QPointF>& v, double x, double y) {
  v.append(QPointF(x, y));
  if (v.size() > kMaxHistory) v.remove(0, v.size() - kMaxHistory);
}

void LiveMonitorModule::refreshRow(int i) {
  if (i < 0 || i >= inputs_.size()) return;
  const Input& in = inputs_[i];
  const ThemeManager& tm = ThemeManager::instance();
  const bool live = !in.bitrate.isEmpty();
  table_->setCellText(i, CState, in.state);
  table_->setCellText(i, CBitrate, live ? QStringLiteral("%1 Mbit/s").arg(in.last.bitrateBps / 1e6, 0, 'f', 2) : QStringLiteral("-"));
  table_->setCellText(i, CJitter, live ? QStringLiteral("%1 ms").arg(in.last.jitterMs, 0, 'f', 2) : QStringLiteral("-"));
  table_->setCellText(i, CLoss, live ? QStringLiteral("%1 %").arg(in.last.lossPercent, 0, 'f', 3) : QStringLiteral("-"));
  table_->setCellText(i, CMdi, live ? QStringLiteral("%1:%2").arg(in.last.mdiDfMs, 0, 'f', 1).arg(in.last.mdiMlr, 0, 'f', 1) : QStringLiteral("-"));
  table_->setCellText(i, CMos, in.qoe.mos >= 0 ? QString::number(in.qoe.mos, 'f', 2) : QStringLiteral("-"));
  if (QTableWidgetItem* it = table_->item(i, CLoss)) it->setForeground(in.last.lossPercent > 0 ? tm.error() : tm.foreground());
  if (QTableWidgetItem* it = table_->item(i, CMos))
    it->setForeground(in.qoe.mos < 0 ? tm.mutedForeground() : (in.qoe.mos >= 4 ? tm.ok() : (in.qoe.mos >= 3 ? tm.warning() : tm.error())));
}

void LiveMonitorModule::showInput(int i) {
  bitratePlot_->clear();
  jitterPlot_->clear();
  lossPlot_->clear();
  mdiPlot_->clear();
  if (i < 0 || i >= inputs_.size()) {
    for (QLabel* l : kpi_) l->setText(QStringLiteral("-"));
    for (QLabel* l : qoeLabels_) l->setText(QStringLiteral("-"));
    thumb_->clearImage();
    protocolView_->clear();
    return;
  }
  const Input& in = inputs_[i];
  bitratePlot_->setSeriesData(sBitrate_, in.bitrate);
  jitterPlot_->setSeriesData(sJitter_, in.jitter);
  lossPlot_->setSeriesData(sLoss_, in.loss);
  mdiPlot_->setSeriesData(sDf_, in.df);
  mdiPlot_->setSeriesData(sMlr_, in.mlr);
  kpi_[KBitrate]->setText(QStringLiteral("%1 Mbit/s").arg(in.last.bitrateBps / 1e6, 0, 'f', 2));
  kpi_[KJitter]->setText(QStringLiteral("%1 ms").arg(in.last.jitterMs, 0, 'f', 2));
  kpi_[KLoss]->setText(QStringLiteral("%1 %").arg(in.last.lossPercent, 0, 'f', 3));
  kpi_[KDf]->setText(QStringLiteral("%1 ms").arg(in.last.mdiDfMs, 0, 'f', 1));
  kpi_[KMlr]->setText(QString::number(in.last.mdiMlr, 'f', 1));
  kpi_[KMos]->setText(in.qoe.mos >= 0 ? QString::number(in.qoe.mos, 'f', 2) : QStringLiteral("-"));
  qoeLabels_[0]->setText(in.qoe.state.isEmpty() ? in.state : in.qoe.state);
  qoeLabels_[1]->setText(in.qoe.mos >= 0 ? QString::number(in.qoe.mos, 'f', 2) : QStringLiteral("-"));
  qoeLabels_[2]->setText(in.qoe.startupMs >= 0 ? QStringLiteral("%1 ms").arg(in.qoe.startupMs, 0, 'f', 0) : QStringLiteral("-"));
  qoeLabels_[3]->setText(QString::number(in.qoe.stalls));
  qoeLabels_[4]->setText(QStringLiteral("%1 %").arg(in.qoe.rebufferRatio * 100.0, 0, 'f', 2));
  qoeLabels_[5]->setText(in.qoe.variant.isEmpty() ? QStringLiteral("-") : in.qoe.variant);
  qoeLabels_[6]->setText(QString::number(in.qoe.variantSwitches));
  if (in.thumbnail.isNull())
    thumb_->clearImage();
  else
    thumb_->setImage(in.thumbnail);
  protocolView_->setJson(in.protocol);
  if (!in.bitrate.isEmpty()) Q_EMIT bitrateChanged(in.last.bitrateBps);
}

void LiveMonitorModule::updateQos(int i, double timeSec, const QosSample& s) {
  if (i < 0 || i >= inputs_.size()) return;
  Input& in = inputs_[i];
  in.last = s;
  appendBounded(in.bitrate, timeSec, s.bitrateBps / 1e6);
  appendBounded(in.jitter, timeSec, s.jitterMs);
  appendBounded(in.loss, timeSec, s.lossPercent);
  appendBounded(in.df, timeSec, s.mdiDfMs);
  appendBounded(in.mlr, timeSec, s.mdiMlr);
  refreshRow(i);
  if (i == selectedInput()) {
    bitratePlot_->appendPoint(sBitrate_, timeSec, s.bitrateBps / 1e6);
    jitterPlot_->appendPoint(sJitter_, timeSec, s.jitterMs);
    lossPlot_->appendPoint(sLoss_, timeSec, s.lossPercent);
    mdiPlot_->appendPoint(sDf_, timeSec, s.mdiDfMs);
    mdiPlot_->appendPoint(sMlr_, timeSec, s.mdiMlr);
    kpi_[KBitrate]->setText(QStringLiteral("%1 Mbit/s").arg(s.bitrateBps / 1e6, 0, 'f', 2));
    kpi_[KJitter]->setText(QStringLiteral("%1 ms").arg(s.jitterMs, 0, 'f', 2));
    kpi_[KLoss]->setText(QStringLiteral("%1 %").arg(s.lossPercent, 0, 'f', 3));
    kpi_[KDf]->setText(QStringLiteral("%1 ms").arg(s.mdiDfMs, 0, 'f', 1));
    kpi_[KMlr]->setText(QString::number(s.mdiMlr, 'f', 1));
    Q_EMIT bitrateChanged(s.bitrateBps);
    Q_EMIT streamTimeChanged(timeSec);
  }
}

void LiveMonitorModule::setQoe(int i, const QoeInfo& qoe) {
  if (i < 0 || i >= inputs_.size()) return;
  inputs_[i].qoe = qoe;
  refreshRow(i);
  if (i == selectedInput()) {
    kpi_[KMos]->setText(qoe.mos >= 0 ? QString::number(qoe.mos, 'f', 2) : QStringLiteral("-"));
    qoeLabels_[0]->setText(qoe.state);
    qoeLabels_[1]->setText(qoe.mos >= 0 ? QString::number(qoe.mos, 'f', 2) : QStringLiteral("-"));
    qoeLabels_[2]->setText(qoe.startupMs >= 0 ? QStringLiteral("%1 ms").arg(qoe.startupMs, 0, 'f', 0) : QStringLiteral("-"));
    qoeLabels_[3]->setText(QString::number(qoe.stalls));
    qoeLabels_[4]->setText(QStringLiteral("%1 %").arg(qoe.rebufferRatio * 100.0, 0, 'f', 2));
    qoeLabels_[5]->setText(qoe.variant.isEmpty() ? QStringLiteral("-") : qoe.variant);
    qoeLabels_[6]->setText(QString::number(qoe.variantSwitches));
  }
}

void LiveMonitorModule::setProtocolJson(int i, const mats::Json& json) {
  if (i < 0 || i >= inputs_.size()) return;
  inputs_[i].protocol = json;
  if (i == selectedInput()) protocolView_->setJson(json);
}

void LiveMonitorModule::setThumbnail(int i, const QImage& image) {
  if (i < 0 || i >= inputs_.size()) return;
  inputs_[i].thumbnail = image;
  if (i == selectedInput()) thumb_->setImage(image);
}

void LiveMonitorModule::setInputState(int i, const QString& state) {
  if (i < 0 || i >= inputs_.size()) return;
  inputs_[i].state = state;
  refreshRow(i);
}

void LiveMonitorModule::setRunning(bool running) {
  running_ = running;
  startAction_->setEnabled(!running);
  stopAction_->setEnabled(running);
  if (!running) {
    simTimer_->stop();
    for (int i = 0; i < inputs_.size(); ++i) setInputState(i, tr("stopped"));
  }
}

// ---------------------------------------------------------------------------------------------- run / simulation

void LiveMonitorModule::onStart() {
  if (inputs_.isEmpty()) {
    Q_EMIT statusMessage(tr("Live Monitor: add an input first (File > Open URL)"));
    return;
  }
  setRunning(true);
  QStringList urls;
  for (const Input& in : inputs_) urls << in.url;
#if defined(MATS_GUI_HAVE_NET) && defined(MATS_GUI_HAVE_TS)
  runtime_->sync(urls);
  Q_EMIT startRequested(urls);
  Q_EMIT statusMessage(tr("Live Monitor: receiving %1 input(s)").arg(urls.size()));
#else
  if (isSignalConnected(QMetaMethod::fromSignal(&LiveMonitorModule::startRequested))) {
    Q_EMIT startRequested(urls);
  } else {
    for (int i = 0; i < inputs_.size(); ++i) setInputState(i, tr("SIMULATION"));
    Q_EMIT statusMessage(tr("Live Monitor: running a SIMULATION (built without mats_net / mats_ts)"));
    simTimer_->start();
  }
#endif
}

void LiveMonitorModule::simulateStep() {
  ++simTick_;
  const double t = simTick_ * 0.2;
  for (int i = 0; i < inputs_.size(); ++i) {
    dummy::Rng rng(uint32_t(simTick_ * 31 + i));
    QosSample s;
    s.bitrateBps = (6.0 + i * 2.0) * 1e6 + 3e5 * std::sin(t * 0.3 + i) + rng.gaussian(0, 8e4);
    s.jitterMs = qMax(0.0, 2.0 + i * 0.5 + rng.gaussian(0, 0.6) + (rng.chance(0.01) ? 25.0 : 0.0));
    s.packets = qint64(s.bitrateBps / 8 / 1316 * 0.2);
    s.lost = rng.chance(0.03) ? rng.range(1, 6) : 0;
    s.lossPercent = s.packets > 0 ? 100.0 * double(s.lost) / double(s.packets) : 0.0;
    s.mdiDfMs = qMax(0.0, 8.0 + s.jitterMs * 1.5 + rng.gaussian(0, 1.0));
    s.mdiMlr = double(s.lost) * 5.0;
    updateQos(i, t, s);
  }
}

// ---------------------------------------------------------------------------------------------- selftest

void LiveMonitorModule::selfTest() {
  clearInputs();
  const QStringList urls = {QStringLiteral("udp://239.1.1.1:1234?ifaddr=192.168.0.10"),
                            QStringLiteral("rtp://239.1.1.2:5004"),
                            QStringLiteral("srt://contrib.example.net:9000?mode=caller&latency=120"),
                            QStringLiteral("https://cdn.example.com/live/channel1/master.m3u8"),
                            QStringLiteral("https://cdn.example.com/live/channel2/manifest.mpd"),
                            QStringLiteral("rtmp://ingest.example.com/live/stream1"),
                            QStringLiteral("ndi://STUDIO-PC%20(Camera%201)"),
                            QStringLiteral("udp://239.50.0.1:1234?t2mi_pid=4096&plp=0")};
  const QStringList names = {tr("Headend MPTS"), tr("Contribution RTP"), tr("Remote SRT feed"), tr("OTT channel 1 (HLS)"),
                             tr("OTT channel 2 (DASH)"), tr("Social stream (RTMP)"), tr("Studio camera (NDI)"), tr("DVB-T2 T2-MI feed")};
  for (int i = 0; i < urls.size(); ++i) addInput(names[i], urls[i]);
  for (int i = 0; i < inputs_.size(); ++i) {
    dummy::Rng rng(uint32_t(500 + i));
    for (int k = 0; k < 600; ++k) {
      const double t = k * 0.5;
      QosSample s;
      s.bitrateBps = (6.0 + i * 2.0) * 1e6 + 3e5 * std::sin(t * 0.05 + i) + rng.gaussian(0, 8e4);
      s.jitterMs = qMax(0.0, 2.0 + i * 0.4 + rng.gaussian(0, 0.5) + ((k % 170) == 90 ? 30.0 : 0.0));
      s.packets = qint64(s.bitrateBps / 8 / 1316 * 0.5);
      s.lost = (i == 1 && k % 97 == 13) ? rng.range(2, 9) : 0;
      s.lossPercent = s.packets > 0 ? 100.0 * double(s.lost) / double(s.packets) : 0.0;
      s.mdiDfMs = qMax(0.0, 8.0 + s.jitterMs * 1.5 + rng.gaussian(0, 1.0));
      s.mdiMlr = double(s.lost) * 2.0;
      updateQos(i, t, s);
    }
    QoeInfo q;
    q.mos = 4.6 - 0.25 * i + (i == 1 ? -0.8 : 0.0);
    q.startupMs = i >= 3 ? 850 + 120 * i : -1;
    q.stalls = i == 4 ? 2 : 0;
    q.rebufferRatio = i == 4 ? 0.012 : 0.0;
    q.variant = i == 3 ? QStringLiteral("1920x1080 6.0 Mbit/s") : (i == 4 ? QStringLiteral("1280x720 3.0 Mbit/s") : QString());
    q.variantSwitches = i == 4 ? 5 : (i == 3 ? 1 : 0);
    q.state = tr("playing (dummy)");
    setQoe(i, q);
    setInputState(i, i == 1 ? tr("loss") : tr("receiving"));
    setThumbnail(i, dummy::testImage(480, 270, i * 13));
  }
  setProtocolJson(1, mats::Json::object()
                         .set("rtp", mats::Json::object()
                                         .set("ssrc", "0x1A2B3C4D")
                                         .set("payload_type", 33)
                                         .set("sequence_errors", 7)
                                         .set("reordered", 1)
                                         .set("duplicates", 0)
                                         .set("rfc3550_jitter_ms", 2.4))
                         .set("fec", mats::Json::object().set("smpte_2022_1", false)));
  setProtocolJson(3, mats::Json::object()
                         .set("hls", mats::Json::object()
                                         .set("version", 6)
                                         .set("target_duration", 6)
                                         .set("variants", mats::Json::array({mats::Json("640x360 0.8 Mbit/s"), mats::Json("1280x720 3.0 Mbit/s"),
                                                                             mats::Json("1920x1080 6.0 Mbit/s")}))
                                         .set("media_sequence", 184522)
                                         .set("segment_download_ms", 410)));
  setProtocolJson(7, mats::Json::object().set("t2mi", mats::Json::object().set("pid", 4096).set("plps", mats::Json::array({mats::Json(0), mats::Json(1)}))));
  running_ = true;
  startAction_->setEnabled(false);
  stopAction_->setEnabled(true);
  table_->selectRow(1);
  Q_EMIT statusMessage(tr("Live Monitor: selftest data loaded"));
}

}  // namespace mats::gui
