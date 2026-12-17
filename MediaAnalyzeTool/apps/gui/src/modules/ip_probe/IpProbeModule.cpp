#include "modules/ip_probe/IpProbeModule.h"

#include <QAction>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <functional>

#include "app/Icons.h"
#include "app/QtCompat.h"
#include "app/ThemeManager.h"
#include "modules/ip_probe/FlowCardStrip.h"
#include "modules/ip_probe/JoinMulticastDialog.h"

#if MATS_GUI_HAVE_ST2110
#include "mats/core/Time.h"
#include "mats/st2110/Generator.h"
#include "modules/ip_probe/IpProbeEngine.h"
#include "modules/ip_probe/IpProbeFormat.h"
#include "modules/ip_probe/IpProbePages.h"
#include "modules/ip_probe/VideoFlowPage.h"
#if MATS_GUI_HAVE_YUV
#include "mats/yuv/YuvConvert.h"
#endif
#endif

namespace mats::gui {

namespace {

#if MATS_GUI_HAVE_ST2110
constexpr int kRefreshMs = 250;
constexpr int kPreviewWidth = 480;

const char* const kNavNames[IpProbeModule::NavCount] = {
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "All flows"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "2110-20 Video"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "2110-22 JPEG XS"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "2110-30/31 Audio"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "2110-40 ANC"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "2022-6 SDI"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "2022-7 Seamless"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "PTP / 2110-10"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "MPEG-TS / MPTS"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "SRT"),
    QT_TRANSLATE_NOOP("mats::gui::IpProbeModule", "RIST"),
};
#endif

bool isCaptureFile(const QString& path) {
  const QString ext = QFileInfo(path).suffix().toLower();
  return ext == QLatin1String("pcap") || ext == QLatin1String("pcapng") || ext == QLatin1String("cap") || ext == QLatin1String("ntar");
}

bool isSdpFile(const QString& path) { return QFileInfo(path).suffix().toLower() == QLatin1String("sdp"); }

bool isLiveUrl(const QString& s) {
  const QString l = s.trimmed().toLower();
  return l.startsWith(QLatin1String("udp://")) || l.startsWith(QLatin1String("rtp://"));
}


#if MATS_GUI_HAVE_ST2110
using namespace mats::st2110;

bool waitFor(const std::function<bool()>& cond, int timeoutMs) {
  QElapsedTimer t;
  t.start();
  while (t.elapsed() < timeoutMs) {
    if (cond()) return true;
    QEventLoop loop;
    QTimer::singleShot(25, &loop, &QEventLoop::quit);
    loop.exec();
  }
  return cond();
}

int navOf(FlowProtocol p) {
  switch (p) {
    case FlowProtocol::St2110_20: return IpProbeModule::NavVideo;
    case FlowProtocol::St2110_22: return IpProbeModule::NavJxs;
    case FlowProtocol::St2110_30:
    case FlowProtocol::St2110_31: return IpProbeModule::NavAudio;
    case FlowProtocol::St2110_40: return IpProbeModule::NavAnc;
    case FlowProtocol::St2022_6: return IpProbeModule::NavHbrmt;
    case FlowProtocol::Ptp: return IpProbeModule::NavPtp;
    default: return IpProbeModule::NavAll;
  }
}

bool flowMatchesNav(const FlowInfo& f, int nav) {
  if (nav == IpProbeModule::NavAll) return true;
  if (nav == IpProbeModule::NavSeamless) return f.seamlessGroup >= 0;
  return navOf(f.protocol) == nav;
}

QImage toQImage(const VideoFrame& f) {
  if (!f.valid()) return QImage();
#if MATS_GUI_HAVE_YUV
  std::vector<uint8_t> bgra;
  int stride = 0;
  if (mats::yuv::toBgra8(f, &bgra, &stride).ok() && stride >= f.width * 4)
    return QImage(bgra.data(), f.width, f.height, stride, QImage::Format_RGB32).copy();
#endif
  // Fallback: luma only.
  QImage img(f.width, f.height, QImage::Format_Grayscale8);
  const int shift = qMax(0, f.bitDepth() - 8);
  for (int y = 0; y < f.height; ++y) {
    uchar* line = img.scanLine(y);
    for (int x = 0; x < f.width; ++x) line[x] = uchar(qBound(0, f.sample(0, x, y) >> shift, 255));
  }
  return img;
}
#endif

}  // namespace

IpProbeModule::IpProbeModule(QWidget* parent) : ModuleWidget(parent) {
  openPcapAct_ = makeAction(QStringLiteral("open"), tr("Open pcap..."), tr("Analyse a pcap / pcapng capture (an SDP with the same base name is loaded too)"));
  openSdpAct_ = makeAction(QStringLiteral("file"), tr("Open SDP..."), tr("Register an SDP file (formats, ST 2022-7 DUP groups) for the next / current source"));
  joinAct_ = makeAction(QStringLiteral("url"), tr("Join multicast..."), tr("Receive live ST 2110 multicast (software timestamps - timing values are estimates)"));
  demoAct_ = makeAction(QStringLiteral("run"), tr("Demo source"),
                        tr("Built-in ST 2110 test-pattern generator (1080p25 video, audio, ANC, ST 2022-7 leg B, periodic impairments)"));
  stopAct_ = makeAction(QStringLiteral("stop"), tr("Stop"), tr("Stop the current input (results stay visible)"));
  resetAct_ = makeAction(QStringLiteral("reset"), tr("Reset errors"), tr("Reset error counters and latched status of all flows"));
  exportAct_ = makeAction(QStringLiteral("export"), tr("Export JSON..."), tr("Write the complete analysis (all flows, PTP, 2022-7) as JSON"));
  connect(openPcapAct_, &QAction::triggered, this, &IpProbeModule::onOpenPcap);
  connect(openSdpAct_, &QAction::triggered, this, &IpProbeModule::onOpenSdp);
  connect(joinAct_, &QAction::triggered, this, &IpProbeModule::onJoin);
  connect(demoAct_, &QAction::triggered, this, [this]() {
    QString err;
    if (!startDemo(&err)) QMessageBox::warning(this, title(), tr("Cannot start the demo source:\n%1").arg(err));
  });
  connect(stopAct_, &QAction::triggered, this, &IpProbeModule::stopSource);
  connect(resetAct_, &QAction::triggered, this, &IpProbeModule::resetErrors);
  connect(exportAct_, &QAction::triggered, this, &IpProbeModule::onExportJson);

#if MATS_GUI_HAVE_ST2110
  engine_ = std::make_unique<ipprobe::Engine>();
  engine_->setEventSink(eventSink());
  buildUi();
  timer_ = new QTimer(this);
  timer_->setInterval(kRefreshMs);
  connect(timer_, &QTimer::timeout, this, &IpProbeModule::refresh);
  timer_->start();
#else
  buildUnavailable();
#endif
  updateActions();
}

IpProbeModule::~IpProbeModule() {
#if MATS_GUI_HAVE_ST2110
  if (engine_) engine_->stop();
#endif
}

QString IpProbeModule::description() const {
  return tr("SMPTE ST 2110 / ST 2022 IP probe: flow discovery, -20 video (preview, SRD, integrity, -21 timing), -30 audio, -40 ANC, "
            "2022-6, 2022-7 and PTP from pcap, live multicast or the built-in demo source.");
}

QList<QAction*> IpProbeModule::toolbarActions() const {
  return {openPcapAct_, openSdpAct_, joinAct_, demoAct_, stopAct_, resetAct_, exportAct_};
}

QString IpProbeModule::reportFileFilter() const { return tr("JSON report (*.json)"); }

void IpProbeModule::buildUnavailable() {
  auto* v = new QVBoxLayout(this);
  auto* l = new QLabel(tr("<h3>IP Probe (ST 2110) is not available in this build</h3>"
                          "<p>The application was built without the <code>mats_st2110</code> library. Rebuild with the library "
                          "enabled to analyse ST 2110 / ST 2022 captures and live multicast.</p>"),
                       this);
  l->setAlignment(Qt::AlignCenter);
  l->setWordWrap(true);
  v->addWidget(l);
  for (QAction* a : {openPcapAct_, openSdpAct_, joinAct_, demoAct_, stopAct_, resetAct_, exportAct_}) a->setEnabled(false);
}

void IpProbeModule::buildUi() {
#if MATS_GUI_HAVE_ST2110
  using namespace ipprobe;
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  splitter_ = new QSplitter(Qt::Horizontal, this);
  splitter_->setChildrenCollapsible(false);
  layout->addWidget(splitter_);

  // ---- left navigation
  nav_ = new QListWidget(splitter_);
  nav_->setObjectName(QStringLiteral("ipProbeNav"));
  nav_->setMinimumWidth(160);
  nav_->setStyleSheet(QStringLiteral("QListWidget#ipProbeNav::item { padding: 5px 4px; }"));
  auto header = [this](const QString& text) {
    auto* it = new QListWidgetItem(text, nav_);
    it->setFlags(Qt::NoItemFlags);
    QFont f = it->font();
    f.setBold(true);
    it->setFont(f);
    it->setData(Qt::UserRole, -1);
  };
  for (int i = 0; i < NavCount; ++i) {
    if (i == NavVideo) header(tr("ST 2110"));
    if (i == NavHbrmt) header(tr("ST 2022"));
    if (i == NavPtp) header(tr("Timing"));
    if (i == NavMpts) header(tr("Other transports"));
    auto* it = new QListWidgetItem(tr(kNavNames[i]), nav_);
    it->setData(Qt::UserRole, i);
    if (i >= NavMpts) {
      it->setFlags(it->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsSelectable));
      it->setToolTip(tr("Use the Stream Analyzer / Live Monitor modules for MPEG-TS, MPTS, SRT and RIST"));
    }
    navItems_[i] = it;
  }
  nav_->setCurrentItem(navItems_[NavAll]);
  connect(nav_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* cur, QListWidgetItem*) {
    const int id = cur ? cur->data(Qt::UserRole).toInt() : -1;
    if (id >= 0) setNav(id);
  });
  splitter_->addWidget(nav_);

  // ---- centre: cards + pages
  auto* centre = new QWidget(splitter_);
  auto* cv = new QVBoxLayout(centre);
  cv->setContentsMargins(0, 0, 0, 0);
  cv->setSpacing(4);
  cards_ = new FlowCardStrip(centre);
  cards_->setEmptyText(tr("No flows yet - open a capture, join multicast or start the demo source."));
  connect(cards_, &FlowCardStrip::flowSelected, this, [this](int id) {
    if (navId_ == NavPtp) return;  // the PTP page covers all PTP flows of the domain
    if (navId_ == NavSeamless) {
      const QSignalBlocker b(nav_);
      navId_ = NavAll;
      nav_->setCurrentItem(navItems_[NavAll]);
    }
    selectFlow(id);
  });
  connect(cards_, &FlowCardStrip::monitoredToggled, this, [this](int id, bool on) {
    if (engine_->analyzer()) engine_->analyzer()->setMonitored(id, on);
    refresh();
  });
  cv->addWidget(cards_);
  stack_ = new QStackedWidget(centre);
  overview_ = new FlowsOverviewPage(stack_);
  overview_->onActivated = [this](int id) { selectFlow(id); };
  overview_->onMonitoredToggled = [this](int id, bool on) {
    if (engine_->analyzer()) engine_->analyzer()->setMonitored(id, on);
    refresh();
  };
  video_ = new VideoFlowPage(stack_);
  audio_ = new AudioFlowPage(stack_);
  anc_ = new AncFlowPage(stack_);
  generic_ = new GenericFlowPage(stack_);
  ptp_ = new PtpPage(stack_);
  seamless_ = new SeamlessPage(stack_);
  for (QWidget* w : std::initializer_list<QWidget*>{overview_, video_, audio_, anc_, generic_, ptp_, seamless_}) stack_->addWidget(w);
  cv->addWidget(stack_, 1);
  splitter_->addWidget(centre);

  // ---- right: summary
  summary_ = new SummaryPanel(splitter_);
  summary_->setMinimumWidth(240);
  splitter_->addWidget(summary_);
  splitter_->setStretchFactor(0, 0);
  splitter_->setStretchFactor(1, 1);
  splitter_->setStretchFactor(2, 0);
  splitter_->setSizes({170, 900, 260});
#endif
}

void IpProbeModule::activated() {
  ModuleWidget::activated();
  refresh();
}

void IpProbeModule::updateActions() {
#if MATS_GUI_HAVE_ST2110
  const bool running = engine_ && engine_->running();
  const bool has = engine_ && engine_->analyzer();
  stopAct_->setEnabled(running);
  resetAct_->setEnabled(has);
  exportAct_->setEnabled(has);
#endif
}

int IpProbeModule::flowCount() const {
#if MATS_GUI_HAVE_ST2110
  return engine_ && engine_->analyzer() ? int(engine_->analyzer()->flows(false).size()) : 0;
#else
  return 0;
#endif
}

void IpProbeModule::setNav(int nav) {
  if (nav < 0 || nav >= NavMpts) return;
  navId_ = nav;
  if (nav_ && nav_->currentItem() != navItems_[nav]) {
    const QSignalBlocker b(nav_);
    nav_->setCurrentItem(navItems_[nav]);
  }
#if MATS_GUI_HAVE_ST2110
  // Keep the selected flow if it belongs to the new page, otherwise let refresh() pick the first matching one.
  if (selectedFlow_ >= 0 && engine_->analyzer()) {
    FlowSnapshot s;
    if (nav == NavAll || !engine_->analyzer()->flow(selectedFlow_, &s) || !flowMatchesNav(s.info, nav)) selectedFlow_ = -1;
  }
#endif
  refresh();
}

void IpProbeModule::selectFlow(int flowId) {
  selectedFlow_ = flowId;
  if (cards_) cards_->setSelectedId(flowId);
#if MATS_GUI_HAVE_ST2110
  FlowSnapshot s;
  if (engine_->analyzer() && engine_->analyzer()->flow(flowId, &s)) showSelection(s.toJson(false));
#endif
  refresh();
}

// ------------------------------------------------------------------------------------------------------ sources

bool IpProbeModule::acceptsSource(const QString& pathOrUrl) const {
  const QString s = pathOrUrl.trimmed();
  if (isLiveUrl(s) || s.startsWith(QLatin1String("demo:"), Qt::CaseInsensitive)) return true;
  const QString path = s.startsWith(QLatin1String("file:")) ? QUrl(s).toLocalFile() : s;
  return isCaptureFile(path) || isSdpFile(path);
}

bool IpProbeModule::openSource(const QString& pathOrUrl, QString* error) {
#if MATS_GUI_HAVE_ST2110
  const QString s = pathOrUrl.trimmed();
  if (s.startsWith(QLatin1String("demo:"), Qt::CaseInsensitive)) return startDemo(error);
  if (isLiveUrl(s)) {
    // udp://239.1.1.1:5004,239.1.1.2:5004?ifaddr=10.0.0.5&source=10.0.0.1
    QString rest = s.mid(6);
    QString query;
    const int q = rest.indexOf(QLatin1Char('?'));
    if (q >= 0) {
      query = rest.mid(q + 1);
      rest = rest.left(q);
    }
    while (rest.startsWith(QLatin1Char('@'))) rest.remove(0, 1);
    const QUrlQuery uq(query);
    const QString iface = uq.hasQueryItem(QStringLiteral("ifaddr")) ? uq.queryItemValue(QStringLiteral("ifaddr")) : uq.queryItemValue(QStringLiteral("interface"));
    const QString src = uq.hasQueryItem(QStringLiteral("source")) ? uq.queryItemValue(QStringLiteral("source")) : uq.queryItemValue(QStringLiteral("sources"));
    return joinMulticast(rest.split(QLatin1Char(','), compat::skipEmptyParts()), iface, src, error);
  }
  const QString path = s.startsWith(QLatin1String("file:")) ? QUrl(s).toLocalFile() : s;
  if (isSdpFile(path)) return openSdpFile(path, error);
  return openPcap(path, error);
#else
  if (error) *error = tr("IP Probe (ST 2110) is not available in this build");
  Q_UNUSED(pathOrUrl);
  return false;
#endif
}

void IpProbeModule::closeSource() {
#if MATS_GUI_HAVE_ST2110
  if (engine_) engine_->clear();
  selectedFlow_ = -1;
  if (summary_) summary_->clear();
  refresh();
#endif
  updateActions();
  ModuleWidget::closeSource();
}

bool IpProbeModule::openPcap(const QString& path, QString* error) {
#if MATS_GUI_HAVE_ST2110
  if (!ModuleWidget::openSource(path, error)) return false;
  std::vector<std::string> extra;
  const QFileInfo fi(path);
  const QString sdpPath = fi.absoluteDir().filePath(fi.completeBaseName() + QStringLiteral(".sdp"));
  QString sdpNote;
  if (QFileInfo::exists(sdpPath)) {
    QFile f(sdpPath);
    if (f.open(QIODevice::ReadOnly)) {
      extra.push_back(f.readAll().toStdString());
      sdpNote = tr(" + %1").arg(QFileInfo(sdpPath).fileName());
    }
  }
  const Status st = engine_->startPcap(QFile::encodeName(QFileInfo(path).absoluteFilePath()).toStdString(), extra);
  if (!st.ok()) {
    if (error) *error = QString::fromStdString(st.message());
    return false;
  }
  selectedFlow_ = -1;
  wasRunning_ = true;
  emitEvent(mats::Severity::Info, QStringLiteral("ip_probe"), QStringLiteral("SOURCE"), tr("Analysing capture %1%2").arg(path, sdpNote));
  Q_EMIT statusMessage(tr("IP Probe: analysing %1%2").arg(QFileInfo(path).fileName(), sdpNote));
  updateActions();
  refresh();
  return true;
#else
  Q_UNUSED(path);
  if (error) *error = tr("not available in this build");
  return false;
#endif
}

bool IpProbeModule::openSdpFile(const QString& path, QString* error) {
#if MATS_GUI_HAVE_ST2110
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) {
    if (error) *error = tr("Cannot read %1: %2").arg(path, f.errorString());
    return false;
  }
  const Status st = engine_->addSdp(f.readAll().toStdString());
  if (!st.ok()) {
    if (error) *error = tr("%1: %2").arg(QFileInfo(path).fileName(), QString::fromStdString(st.message()));
    return false;
  }
  Q_EMIT statusMessage(tr("IP Probe: SDP %1 registered (%2 SDP files)").arg(QFileInfo(path).fileName()).arg(engine_->sdpCount()));
  emitEvent(mats::Severity::Info, QStringLiteral("ip_probe"), QStringLiteral("SDP"), tr("SDP %1 registered").arg(path));
  refresh();
  return true;
#else
  Q_UNUSED(path);
  if (error) *error = tr("not available in this build");
  return false;
#endif
}

bool IpProbeModule::joinMulticast(const QStringList& endpoints, const QString& interfaceIp, const QString& sourceIp, QString* error) {
#if MATS_GUI_HAVE_ST2110
  ipprobe::JoinConfig jc;
  for (const QString& e : endpoints) {
    Endpoint ep;
    if (!parseEndpoint(e.trimmed().toStdString(), &ep)) {
      if (error) *error = tr("Invalid endpoint '%1' (expected group:port)").arg(e);
      return false;
    }
    jc.endpoints.push_back(ep);
  }
  jc.interfaceIp = interfaceIp.trimmed().toStdString();
  if (!sourceIp.trimmed().isEmpty() && !parseIpv4(sourceIp.trimmed().toStdString(), &jc.sourceIp)) {
    if (error) *error = tr("Invalid SSM source address '%1'").arg(sourceIp);
    return false;
  }
  const Status st = engine_->startUdp(jc);
  if (!st.ok()) {
    if (error) *error = QString::fromStdString(st.message());
    return false;
  }
  joinEndpoints_ = endpoints;
  joinInterface_ = interfaceIp;
  joinSource_ = sourceIp;
  setSourceInternal(QString::fromStdString(engine_->sourceLabel()));
  selectedFlow_ = -1;
  wasRunning_ = true;
  emitEvent(mats::Severity::Info, QStringLiteral("ip_probe"), QStringLiteral("SOURCE"),
            tr("Joined %1 (software timestamps: timing values are estimates)").arg(endpoints.join(QStringLiteral(", "))));
  Q_EMIT statusMessage(tr("IP Probe: receiving %1").arg(endpoints.join(QStringLiteral(", "))));
  updateActions();
  refresh();
  return true;
#else
  Q_UNUSED(endpoints);
  Q_UNUSED(interfaceIp);
  Q_UNUSED(sourceIp);
  if (error) *error = tr("not available in this build");
  return false;
#endif
}

bool IpProbeModule::startDemo(QString* error) {
#if MATS_GUI_HAVE_ST2110
  const Status st = engine_->startDemo();
  if (!st.ok()) {
    if (error) *error = QString::fromStdString(st.message());
    return false;
  }
  setSourceInternal(QStringLiteral("demo://st2110-test-pattern"));
  selectedFlow_ = -1;
  wasRunning_ = true;
  emitEvent(mats::Severity::Info, QStringLiteral("ip_probe"), QStringLiteral("SOURCE"), QString::fromStdString(engine_->sourceLabel()));
  Q_EMIT statusMessage(tr("IP Probe: demo source running (synthetic test pattern, not a real network input)"));
  updateActions();
  refresh();
  return true;
#else
  if (error) *error = tr("not available in this build");
  return false;
#endif
}

void IpProbeModule::stopSource() {
#if MATS_GUI_HAVE_ST2110
  if (engine_->running()) {
    engine_->stop();
    Q_EMIT statusMessage(tr("IP Probe: input stopped (results kept)"));
  }
  updateActions();
  refresh();
#endif
}

void IpProbeModule::resetErrors() {
#if MATS_GUI_HAVE_ST2110
  if (engine_->analyzer()) {
    engine_->analyzer()->resetErrors();
    Q_EMIT statusMessage(tr("IP Probe: error counters reset"));
    refresh();
  }
#endif
}

void IpProbeModule::onOpenPcap() {
  QSettings s;
  const QString key = QStringLiteral("modules/ip_probe/lastDir");
  const QString path = QFileDialog::getOpenFileName(this, tr("Open capture"), s.value(key, QDir::homePath()).toString(),
                                                    tr("Captures (*.pcap *.pcapng *.cap *.ntar);;All files (*)"));
  if (path.isEmpty()) return;
  s.setValue(key, QFileInfo(path).absolutePath());
  QString err;
  if (!openPcap(path, &err)) QMessageBox::warning(this, title(), tr("Cannot open %1:\n%2").arg(path, err));
}

void IpProbeModule::onOpenSdp() {
  QSettings s;
  const QString key = QStringLiteral("modules/ip_probe/lastDir");
  const QString path = QFileDialog::getOpenFileName(this, tr("Open SDP"), s.value(key, QDir::homePath()).toString(),
                                                    tr("SDP files (*.sdp);;All files (*)"));
  if (path.isEmpty()) return;
  s.setValue(key, QFileInfo(path).absolutePath());
  QString err;
  if (!openSdpFile(path, &err)) QMessageBox::warning(this, title(), tr("Cannot use %1:\n%2").arg(path, err));
}

void IpProbeModule::onJoin() {
  ipprobe::JoinMulticastDialog dlg(this);
  dlg.setEndpoints(joinEndpoints_);
  dlg.setInterface(joinInterface_);
  dlg.setSourceIp(joinSource_);
  if (dlg.exec() != QDialog::Accepted) return;
  QString err;
  if (!joinMulticast(dlg.endpoints(), dlg.interfaceIp(), dlg.sourceIp(), &err))
    QMessageBox::warning(this, title(), tr("Cannot join:\n%1").arg(err));
}

void IpProbeModule::onExportJson() {
  QSettings s;
  const QString key = QStringLiteral("modules/ip_probe/lastExportDir");
  const QString path = QFileDialog::getSaveFileName(this, tr("Export JSON"), QDir(s.value(key, QDir::homePath()).toString()).filePath(QStringLiteral("ip_probe.json")),
                                                    reportFileFilter());
  if (path.isEmpty()) return;
  s.setValue(key, QFileInfo(path).absolutePath());
  QString err;
  if (!exportReport(path, &err))
    QMessageBox::warning(this, title(), err);
  else
    Q_EMIT statusMessage(tr("IP Probe: report written to %1").arg(path));
}

bool IpProbeModule::exportReport(const QString& path, QString* error) {
#if MATS_GUI_HAVE_ST2110
  mats::Json root = mats::Json::object();
  root["module"] = moduleId().toStdString();
  root["title"] = title().toStdString();
  root["source"] = currentSource().toStdString();
  root["generated"] = mats::formatIso8601(mats::nowWallNs());
  if (engine_->analyzer()) {
    root["input"] = engine_->sourceLabel();
    root["timestampSource"] = timestampSourceName(engine_->timestampSource());
    root["analysis"] = engine_->analyzer()->toJson(true);
  } else {
    root["analysis"] = mats::Json();
  }
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = tr("Cannot write %1: %2").arg(path, f.errorString());
    return false;
  }
  const std::string text = root.dump(2) + "\n";
  f.write(text.data(), qint64(text.size()));
  return true;
#else
  return ModuleWidget::exportReport(path, error);
#endif
}

QJsonObject IpProbeModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("joinEndpoints"), QJsonArray::fromStringList(joinEndpoints_));
  o.insert(QStringLiteral("joinInterface"), joinInterface_);
  o.insert(QStringLiteral("joinSource"), joinSource_);
  o.insert(QStringLiteral("nav"), navId_);
  if (splitter_) o.insert(QStringLiteral("splitter"), QString::fromLatin1(splitter_->saveState().toBase64()));
  return o;
}

void IpProbeModule::restoreState(const QJsonObject& state) {
  joinEndpoints_.clear();
  const QJsonArray eps = state.value(QStringLiteral("joinEndpoints")).toArray();
  for (const auto& v : eps) joinEndpoints_ << v.toString();
  joinInterface_ = state.value(QStringLiteral("joinInterface")).toString();
  joinSource_ = state.value(QStringLiteral("joinSource")).toString();
  if (splitter_ && state.contains(QStringLiteral("splitter")))
    splitter_->restoreState(QByteArray::fromBase64(state.value(QStringLiteral("splitter")).toString().toLatin1()));
  if (nav_) setNav(state.value(QStringLiteral("nav")).toInt(NavAll));
}

// ------------------------------------------------------------------------------------------------------ refresh

void IpProbeModule::refresh() {
#if MATS_GUI_HAVE_ST2110
  using namespace ipprobe;
  if (!engine_ || !stack_) return;
  const bool running = engine_->running();
  if (wasRunning_ && !running) {
    wasRunning_ = false;
    const std::string note = engine_->note();
    if (engine_->kind() == SourceKind::Pcap) {
      Q_EMIT statusMessage(tr("IP Probe: capture analysed (%1 UDP packets)").arg(qulonglong(engine_->packetsFed())));
      emitEvent(mats::Severity::Info, QStringLiteral("ip_probe"), QStringLiteral("SOURCE"),
                tr("Capture analysed: %1 UDP packets%2").arg(qulonglong(engine_->packetsFed())).arg(note.empty() ? QString() : QStringLiteral(" (") + QString::fromStdString(note) + QLatin1Char(')')));
    } else if (!note.empty()) {
      emitEvent(mats::Severity::Warning, QStringLiteral("ip_probe"), QStringLiteral("SOURCE"), QString::fromStdString(note));
    }
    updateActions();
  }
  // Only the summary bitrate is needed while the module is hidden.
  St2110Analyzer* a = engine_->analyzer();
  if (!isVisible()) {
    if (a && running && isActive()) Q_EMIT bitrateChanged(a->summary().totalBitrate);
    return;
  }
  ++refreshCount_;

  // nav labels with flow counts
  std::vector<FlowInfo> flows;
  if (a) flows = a->flows(false);
  int counts[NavCount] = {};
  counts[NavAll] = int(flows.size());
  for (const FlowInfo& f : flows) {
    const int n = navOf(f.protocol);
    if (n != NavAll) ++counts[n];
    if (f.seamlessGroup >= 0) ++counts[NavSeamless];
  }
  for (int i = 0; i < NavMpts; ++i) {
    QListWidgetItem* it = navItems_[i];
    const QString text = counts[i] ? QStringLiteral("%1  (%2)").arg(tr(kNavNames[i])).arg(counts[i]) : tr(kNavNames[i]);
    if (it && it->text() != text) it->setText(text);
  }

  if (!a) {
    summary_->clear();
    cards_->setCards({});
    overview_->setFlows({}, tr("All flows"));
    stack_->setCurrentWidget(overview_);
    return;
  }
  const Summary sum = a->summary();
  SourceState ss;
  switch (engine_->kind()) {
    case SourceKind::Pcap: ss.kind = tr("pcap / pcapng capture"); break;
    case SourceKind::Udp: ss.kind = tr("Live UDP multicast"); break;
    case SourceKind::Demo: ss.kind = tr("Demo source (generator)"); break;
    default: ss.kind = tr("none"); break;
  }
  ss.label = QString::fromStdString(engine_->sourceLabel());
  ss.state = running ? (engine_->kind() == SourceKind::Pcap ? tr("reading") : tr("running")) : (engine_->kind() == SourceKind::Pcap ? tr("finished") : tr("stopped"));
  ss.progress = engine_->progress();
  ss.packetsFed = engine_->packetsFed();
  ss.timestampSource = QString::fromLatin1(timestampSourceName(engine_->timestampSource()));
  ss.live = engine_->kind() == SourceKind::Udp;
  ss.sdpCount = engine_->activeSdpCount();
  ss.note = QString::fromStdString(engine_->note());
  if (engine_->kind() == SourceKind::Demo) ss.note = tr("Synthetic test pattern - not a network measurement.") + (ss.note.isEmpty() ? QString() : QLatin1Char(' ') + ss.note);
  summary_->setSummary(sum, ss);
  if (isActive()) Q_EMIT bitrateChanged(sum.totalBitrate);

  // cards (filtered by the navigation entry)
  std::vector<FlowInfo> filtered;
  for (const FlowInfo& f : flows)
    if (flowMatchesNav(f, navId_) || navId_ == NavPtp) {
      if (navId_ == NavPtp && f.protocol != FlowProtocol::Ptp) continue;
      filtered.push_back(f);
    }
  QVector<FlowCardData> cards;
  for (const FlowInfo& f : filtered) {
    FlowCardData d;
    d.id = f.id;
    d.name = QString::fromStdString(f.displayName());
    d.route = QStringLiteral("%1 %2 %3").arg(QString::fromStdString(f.key.src.toString()), QString(QChar(0x2192)), QString::fromStdString(f.key.dst.toString()));
    d.type = protocolText(f.protocol) + (f.seamlessLeg >= 0 ? (f.seamlessLeg == 0 ? QStringLiteral(" A") : QStringLiteral(" B")) : QString());
    d.status = statusText(f.status);
    if (f.worstStatus < f.status && f.worstStatus <= FlowStatus::Minor) d.status += tr(", was %1").arg(statusText(f.worstStatus));
    QStringList rs;
    for (const auto& r : f.statusReasons) rs << QString::fromStdString(r);
    d.reasons = rs.join(QStringLiteral(", "));
    d.statusColor = statusColor(f.status);
    d.bitrate = fmtBitrate(f.wireBitrate);
    d.active = f.active;
    d.monitored = f.monitored;
    cards << d;
  }
  // auto-select on protocol pages: prefer the first flow of the page
  if (selectedFlow_ < 0 && navId_ != NavAll && navId_ != NavPtp && navId_ != NavSeamless && !filtered.empty()) {
    selectedFlow_ = filtered.front().id;
    for (const FlowInfo& f : filtered)
      if (f.seamlessLeg != 1) {  // prefer the primary (leg A) of an ST 2022-7 pair
        selectedFlow_ = f.id;
        break;
      }
  }
  cards_->setCards(cards);
  cards_->setSelectedId(selectedFlow_);

  // page
  if (navId_ == NavPtp) {
    stack_->setCurrentWidget(ptp_);
    ptp_->setStats(a->ptp(), sum.timestampsPrecise);
  } else if (navId_ == NavSeamless && selectedFlow_ < 0) {
    stack_->setCurrentWidget(seamless_);
    seamless_->setStats(a->seamless(), sum.timestampsPrecise);
  } else if (selectedFlow_ >= 0) {
    FlowSnapshot snap;
    if (!a->flow(selectedFlow_, &snap)) {
      selectedFlow_ = -1;
      return;
    }
    const bool newFlow = snap.info.id != lastShownFlow_;
    lastShownFlow_ = snap.info.id;
    if (snap.info.protocol == FlowProtocol::Ptp) {
      ptp_->setStats(a->ptp(), sum.timestampsPrecise);
      stack_->setCurrentWidget(ptp_);
    } else if (snap.video) {
      VideoFrame vf;
      QImage img;
      if (a->previewFrame(snap.info.id, &vf, kPreviewWidth)) img = toQImage(vf);
      if (newFlow) video_->clear();
      video_->setSnapshot(snap, img);
      stack_->setCurrentWidget(video_);
    } else if (snap.audio) {
      audio_->setSnapshot(snap);
      stack_->setCurrentWidget(audio_);
    } else if (snap.anc) {
      anc_->setSnapshot(snap);
      stack_->setCurrentWidget(anc_);
    } else {
      generic_->setSnapshot(snap, newFlow || refreshCount_ % 8 == 0);
      stack_->setCurrentWidget(generic_);
    }
  } else {
    QString t = tr(kNavNames[navId_]);
    t += tr(" - %1 flow(s)").arg(qulonglong(filtered.size()));
    if (navId_ != NavAll && filtered.empty()) t += tr(" (none detected yet)");
    overview_->setFlows(filtered, t);
    stack_->setCurrentWidget(overview_);
  }
#endif
}

// ------------------------------------------------------------------------------------------------------ selftest

void IpProbeModule::selfTest() {
  QString detail;
  const bool ok = runSelfTest(&detail);
  setProperty("selfTestDetail", detail);
  setProperty("selfTestError", ok ? QString() : detail);
  Q_EMIT statusMessage(tr("IP Probe selftest: %1").arg(detail));
}

bool IpProbeModule::runSelfTest(QString* detail) {
#if MATS_GUI_HAVE_ST2110
  QStringList info;
  bool ok = true;
  // 1) Impaired capture through the pcap path (worker thread + finish()).
  QTemporaryDir tmp;
  if (tmp.isValid()) {
    StreamGenSpec spec;
    spec.video.width = 1280;
    spec.video.height = 720;
    spec.video.rateNum = 25;
    spec.frames = 8;
    spec.includeAudio = true;
    spec.includeAnc = true;
    spec.seamlessLegB = true;
    spec.impairments.dropPackets = {100};
    spec.impairments.burstFrames = {4};
    const QString pcap = tmp.filePath(QStringLiteral("selftest.pcap"));
    const QString sdp = tmp.filePath(QStringLiteral("selftest.sdp"));
    GenerateResult gr;
    const Status gs = generatePcap(QFile::encodeName(pcap).toStdString(), spec, &gr, QFile::encodeName(sdp).toStdString());
    QString err;
    if (!gs.ok() || !openPcap(pcap, &err)) {
      ok = false;
      info << tr("pcap: %1").arg(gs.ok() ? err : QString::fromStdString(gs.message()));
    } else {
      waitFor([this]() { return !engine_->running(); }, 10000);
      refresh();
      uint64_t lost = 0;
      int flows = 0;
      bool timingFail = false;
      for (const FlowInfo& f : engine_->analyzer()->flows(false)) {
        ++flows;
        FlowSnapshot s;
        if (f.protocol == FlowProtocol::St2110_20 && f.seamlessLeg != 1 && engine_->analyzer()->flow(f.id, &s) && s.video) {
          lost += s.video->extSeq.lost;
          if (s.timing && s.timing->valid && !s.timing->compliant) timingFail = true;
        }
      }
      info << tr("pcap %1 flows, %2 lost, -21 %3").arg(flows).arg(qulonglong(lost)).arg(timingFail ? tr("FAIL detected") : tr("no violation"));
      if (flows < 4 || lost == 0 || !timingFail) ok = false;
    }
  }
  // 2) Live demo source for a short time.
  QString err;
  if (!startDemo(&err)) {
    info << tr("demo: %1").arg(err);
    *detail = info.join(QStringLiteral("; "));
    return false;
  }
  int videoId = -1;
  const bool gotFlows = waitFor(
      [this, &videoId]() {
        St2110Analyzer* a = engine_->analyzer();
        if (!a) return false;
        const Summary s = a->summary();
        for (const FlowInfo& f : a->flows(false))
          if (f.protocol == FlowProtocol::St2110_20 && f.seamlessLeg != 1) videoId = f.id;
        VideoFrame vf;
        return s.activeFlows >= 3 && videoId >= 0 && a->previewFrame(videoId, &vf, 64);
      },
      6000);
  const Summary s = engine_->analyzer()->summary();
  // exercise every page once, then show the video flow
  for (int n = 0; n < NavMpts; ++n) {
    setNav(n);
    if (stack_) stack_->currentWidget()->grab();
  }
  setNav(NavVideo);
  if (videoId >= 0) selectFlow(videoId);
  refresh();
  info << tr("demo %1 flows (%2 active), preview %3, %4 timestamps")
              .arg(s.totalFlows)
              .arg(s.activeFlows)
              .arg(gotFlows ? tr("ok") : tr("missing"))
              .arg(s.timestampsPrecise ? tr("precise") : tr("estimated"));
  if (!gotFlows || s.totalFlows < 1) ok = false;
  stopSource();  // results stay visible, no CPU load for the rest of the selftest
  *detail = info.join(QStringLiteral("; "));
  return ok;
#else
  *detail = tr("ST 2110 library not in this build (module shows the 'not available' page)");
  return true;
#endif
}

}  // namespace mats::gui
