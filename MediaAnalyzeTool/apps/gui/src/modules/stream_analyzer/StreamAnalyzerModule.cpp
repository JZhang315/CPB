#include "modules/stream_analyzer/StreamAnalyzerModule.h"

#include <QAction>
#include <QActionGroup>
#include <QComboBox>
#include <QDateTime>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMetaMethod>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QDir>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <functional>
#include <vector>

#include "app/Icons.h"
#include "app/ThemeManager.h"
#include "modules/stream_analyzer/engine/SaController.h"
#include "modules/stream_analyzer/model/AnalyzerModel.h"
#include "modules/stream_analyzer/model/DemoData.h"
#include "modules/stream_analyzer/panels/AnalyzerStatusBar.h"
#include "modules/stream_analyzer/panels/AudioViewer.h"
#include "modules/stream_analyzer/panels/BottomPanels.h"
#include "modules/stream_analyzer/panels/EpgViewer.h"
#include "modules/stream_analyzer/panels/GopViewer.h"
#include "modules/stream_analyzer/panels/PidPanel.h"
#include "modules/stream_analyzer/panels/ServicePanel.h"
#include "modules/stream_analyzer/panels/SiTablePanel.h"
#include "modules/stream_analyzer/panels/TeletextViewer.h"
#include "modules/stream_analyzer/panels/ThumbnailOverview.h"
#include "modules/stream_analyzer/syntax/SyntaxWorkspace.h"
#include "widgets/EventLogWidget.h"

namespace mats::gui {

namespace {
constexpr int kStateVersion = 1;
const char* kLayoutGroup = "streamAnalyzer/layouts";
const char* kLayoutModeGroup = "streamAnalyzer/layoutModes";
const char* kDockPids = "saPidsDock";
const char* kDockServices = "saServicesDock";
const char* kDockSi = "saSiDock";
const char* kDockHex = "saHexDock";
const char* kDockEit = "saEitDock";
const char* kDockLog = "saLogDock";
const char* kDockBitrate = "saBitrateDock";
const char* kDockPcr = "saPcrDock";
const char* kDockEtr = "saEtr290Dock";
}  // namespace

StreamAnalyzerModule::StreamAnalyzerModule(QWidget* parent) : ModuleWidget(parent) {
  model_ = new sa::AnalyzerModel(this);
  controller_ = new sa::StreamAnalyzerController(model_, this);
  simTimer_ = new QTimer(this);
  connect(simTimer_, &QTimer::timeout, this, &StreamAnalyzerModule::simulateTick);
  buildWorkspace();
  connect(model_, &sa::AnalyzerModel::eventAdded, this, [this](const mats::Event& e) {
    log_->addEvent(e);
    Q_EMIT eventEmitted(e);
  });
  connect(model_, &sa::AnalyzerModel::statusChanged, this, [this]() {
    if (isActive()) Q_EMIT bitrateChanged(model_->status().tsBitrateBps);
  });
  connect(controller_, &sa::StreamAnalyzerController::finished, this, &StreamAnalyzerModule::onAnalysisFinished);
  connect(controller_, &sa::StreamAnalyzerController::streamTimeChanged, this, [this](double sec) {
    if (isActive()) Q_EMIT streamTimeChanged(sec);
  });
  connect(controller_, &sa::StreamAnalyzerController::progressChanged, this, [this](double f) {
    if (isActive() && !controller_->isLive()) Q_EMIT statusMessage(tr("Stream Analyzer: analysing %1 % ...").arg(int(f * 100.0)));
  });
  lastDvbLayout_ = builtinLayouts().first();
  applyLayout(builtinLayouts().first());
  updateActions();
}

StreamAnalyzerModule::~StreamAnalyzerModule() { controller_->stopAndWait(); }

QString StreamAnalyzerModule::description() const {
  return tr("Dockable DVB/MPEG-TS analyzer: PIDs, services, SI/PSI/PSIP, EPG, teletext, audio, GOP, bitrate, PCR and ETR 290.");
}

// ------------------------------------------------------------------------------------------------ construction

QDockWidget* StreamAnalyzerModule::addDock(const QString& objectName, const QString& title, QWidget* w) {
  auto* d = new QDockWidget(title, workspace_);
  d->setObjectName(objectName);
  d->setWidget(w);
  d->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
  docks_.append(d);
  dockByName_.insert(objectName, d);
  workspace_->addDockWidget(Qt::LeftDockWidgetArea, d);
  return d;
}

void StreamAnalyzerModule::buildWorkspace() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  workspace_ = new QMainWindow(this);
  workspace_->setWindowFlags(Qt::Widget);  // QMainWindow's constructor always adds Qt::Window: embed it as a child
  workspace_->setObjectName(QStringLiteral("streamAnalyzerWorkspace"));
  workspace_->setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);
  workspace_->setDockNestingEnabled(true);
  layout->addWidget(workspace_);

  // central viewer tabs
  viewerTabs_ = new QTabWidget(workspace_);
  viewerTabs_->setTabsClosable(true);
  viewerTabs_->setMovable(true);
  viewerTabs_->setDocumentMode(true);
  thumbs_ = new sa::ThumbnailOverview(model_, viewerTabs_);
  epg_ = new sa::EpgViewer(model_, viewerTabs_);
  teletext_ = new sa::TeletextViewer(model_, viewerTabs_);
  audio_ = new sa::AudioViewer(model_, viewerTabs_);
  gop_ = new sa::GopViewer(model_, viewerTabs_);
  viewers_[ThumbnailViewer] = thumbs_;
  viewers_[EpgViewerTab] = epg_;
  viewers_[TeletextViewerTab] = teletext_;
  viewers_[AudioViewerTab] = audio_;
  viewers_[GopViewerTab] = gop_;
  for (int i = 0; i < ViewerCount; ++i) viewerTabs_->addTab(viewers_[i], viewerTitle(Viewer(i)));
  viewerTabs_->setTabIcon(ThumbnailViewer, Icons::icon(QStringLiteral("mosaic")));
  viewerTabs_->setTabIcon(EpgViewerTab, Icons::icon(QStringLiteral("grid")));
  viewerTabs_->setTabIcon(TeletextViewerTab, Icons::icon(QStringLiteral("file")));
  viewerTabs_->setTabIcon(AudioViewerTab, Icons::icon(QStringLiteral("live_monitor")));
  viewerTabs_->setTabIcon(GopViewerTab, Icons::icon(QStringLiteral("streameye")));
  viewerMenuButton_ = new QToolButton(viewerTabs_);
  viewerMenuButton_->setIcon(Icons::icon(QStringLiteral("add")));
  viewerMenuButton_->setToolTip(tr("Open viewer"));
  viewerMenuButton_->setPopupMode(QToolButton::InstantPopup);
  auto* viewerMenu = new QMenu(viewerMenuButton_);
  for (int i = 0; i < ViewerCount; ++i) {
    QAction* a = viewerMenu->addAction(viewerTitle(Viewer(i)));
    connect(a, &QAction::triggered, this, [this, i]() { openViewer(Viewer(i)); });
  }
  viewerMenuButton_->setMenu(viewerMenu);
  viewerTabs_->setCornerWidget(viewerMenuButton_, Qt::TopRightCorner);
  connect(viewerTabs_, &QTabWidget::tabCloseRequested, this, [this](int index) { viewerTabs_->removeTab(index); });
  viewerTabs_->tabBar()->setElideMode(Qt::ElideNone);
  viewerTabs_->tabBar()->setUsesScrollButtons(true);
  viewerTabs_->tabBar()->setExpanding(false);
  centralStack_ = new QStackedWidget(workspace_);
  // The viewer pages ask for ~540 px; an explicit minimum lets the PID / service docks keep readable widths on
  // 1600 px screens (pages are clipped instead of squeezing the docks).
  centralStack_->setMinimumWidth(420);
  centralStack_->addWidget(viewerTabs_);
  workspace_->setCentralWidget(centralStack_);

  // docks
  pidPanel_ = new sa::PidPanel(model_, workspace_);
  servicePanel_ = new sa::ServicePanel(model_, workspace_);
  siPanel_ = new sa::SiTablePanel(model_, workspace_);
  hexPanel_ = new sa::SectionHexPanel(workspace_);
  eit_ = new sa::EitNowNextPanel(model_, workspace_);
  log_ = new EventLogWidget(workspace_);
  bitrate_ = new sa::BitratePanel(model_, workspace_);
  pcr_ = new sa::PcrPanel(model_, workspace_);
  etr290_ = new sa::Etr290Panel(model_, workspace_);
  addDock(QLatin1String(kDockPids), tr("PIDs"), pidPanel_);
  addDock(QLatin1String(kDockServices), tr("Services"), servicePanel_);
  addDock(QLatin1String(kDockSi), tr("SI/PSI/PSIP"), siPanel_);
  addDock(QLatin1String(kDockHex), tr("Section Hex"), hexPanel_);
  addDock(QLatin1String(kDockEit), tr("EIT Now/Next"), eit_);
  addDock(QLatin1String(kDockLog), tr("Log"), log_);
  addDock(QLatin1String(kDockBitrate), tr("Bitrate"), bitrate_);
  addDock(QLatin1String(kDockPcr), tr("PCR"), pcr_);
  addDock(QLatin1String(kDockEtr), tr("ETR 290"), etr290_);
  pidPanel_->setMinimumWidth(280);
  servicePanel_->setMinimumWidth(340);

  // Syntax workspace (second dock arrangement + central syntax list)
  syntax_ = new sa::SyntaxWorkspace(workspace_, model_, controller_, this);
  centralStack_->addWidget(syntax_->centralPage());
  for (QDockWidget* d : syntax_->docks()) {
    docks_.append(d);
    dockByName_.insert(d->objectName(), d);
  }
  connect(syntax_, &sa::SyntaxWorkspace::statusMessage, this, [this](const QString& t) {
    if (isActive() && workspaceMode_ == Workspace::Syntax) Q_EMIT statusMessage(tr("Syntax: %1").arg(t));
  });

  connect(siPanel_, &sa::SiTablePanel::sectionSelected, this, [this](const QByteArray& data, const QString& title) {
    hexPanel_->showSection(data, title);
    if (QDockWidget* d = dockByName_.value(QLatin1String(kDockHex))) {
      if (d->isHidden()) return;
      d->raise();
    }
  });
  connect(servicePanel_, &sa::ServicePanel::serviceSelected, this, [this](int prog) {
    audio_->setService(prog);
    gop_->setService(prog);
    controller_->setSelectedService(prog);
    const sa::ServiceInfo* s = model_->service(prog);
    if (s)
      showSelection(mats::Json::object()
                        .set("program_number", s->programNumber)
                        .set("service_name", s->name.toStdString())
                        .set("provider", s->provider.toStdString())
                        .set("pmt_pid", s->pmtPid)
                        .set("pcr_pid", s->pcrPid)
                        .set("bitrate_bps", s->bitrateBps)
                        .set("video", (s->codec + QLatin1Char(' ') + s->resolution + QLatin1Char(' ') + s->profileLevel).toStdString())
                        .set("now", s->nowTitle.toStdString())
                        .set("next", s->nextTitle.toStdString()));
  });
  connect(pidPanel_, &sa::PidPanel::pidSelected, this, [this](int pid) {
    const sa::PidInfo* p = model_->pid(pid);
    if (!p) return;
    showSelection(mats::Json::object()
                      .set("pid", p->pid)
                      .set("type", p->description.toStdString())
                      .set("kind", sa::AnalyzerModel::kindName(p->kind).toStdString())
                      .set("bitrate_bps", p->bitrateBps)
                      .set("percent", p->percent)
                      .set("packets", qint64(p->packets))
                      .set("cc_errors", qint64(p->ccErrors))
                      .set("pcr", p->pcr)
                      .set("scrambled", p->scrambled)
                      .set("referenced", p->referenced));
  });
  connect(audio_, &sa::AudioViewer::serviceChanged, this, [this](int prog) { controller_->setSelectedService(prog); });
  connect(thumbs_, &sa::ThumbnailOverview::serviceSelected, this, [this](int prog) {
    audio_->setService(prog);
    controller_->setSelectedService(prog);
  });
  connect(thumbs_, &sa::ThumbnailOverview::serviceActivated, this, [this](int prog) {
    gop_->setService(prog);
    openViewer(GopViewerTab);
  });
  connect(eit_, &sa::EitNowNextPanel::eventActivated, this, [this](int sid, int eventId) {
    openViewer(EpgViewerTab);
    epg_->selectEvent(sid, eventId);
  });

  buildToolBar();
  statusStrip_ = new sa::AnalyzerStatusBar(model_, workspace_);
  workspace_->statusBar()->addPermanentWidget(statusStrip_, 1);
  workspace_->statusBar()->setSizeGripEnabled(false);
}

void StreamAnalyzerModule::buildToolBar() {
  toolbar_ = new QToolBar(tr("Analyzer"), workspace_);
  toolbar_->setObjectName(QStringLiteral("saToolbar"));
  toolbar_->setIconSize(QSize(18, 18));
  workspace_->addToolBar(Qt::TopToolBarArea, toolbar_);

  modeCombo_ = new QComboBox(toolbar_);
  modeCombo_->addItems({tr("Raw TS"), tr("DVB-T2 (T2-MI)"), tr("ATSC")});
  modeCombo_->setToolTip(tr("Analysis mode"));
  toolbar_->addWidget(new QLabel(tr(" Mode: "), toolbar_));
  toolbar_->addWidget(modeCombo_);
  timesliceCombo_ = new QComboBox(toolbar_);
  timesliceCombo_->addItem(tr("Short (100 ms)"), 100);
  timesliceCombo_->addItem(tr("Mid (1 s)"), 1000);
  timesliceCombo_->addItem(tr("Long (10 s)"), 10000);
  timesliceCombo_->setToolTip(tr("Measurement timeslice: aggregation period of the bitrate samples (short / mid / long term)"));
  timesliceCombo_->setCurrentIndex(1);
  toolbar_->addWidget(new QLabel(tr(" Timeslice: "), toolbar_));
  toolbar_->addWidget(timesliceCombo_);
  inputCombo_ = new QComboBox(toolbar_);
  inputCombo_->addItems({tr("File"), tr("UDP/Multicast"), tr("RTP"), tr("SRT"), tr("HTTP / HLS")});
  inputCombo_->setToolTip(tr("Input type (set from the opened file / URL scheme)"));
  toolbar_->addWidget(new QLabel(tr(" Input: "), toolbar_));
  toolbar_->addWidget(inputCombo_);
  toolbar_->addSeparator();

  startAction_ = makeAction(QStringLiteral("run"), tr("Start"), tr("Start analysing the current input"));
  stopAction_ = makeAction(QStringLiteral("stop"), tr("Stop"));
  pauseAction_ = makeAction(QStringLiteral("pause"), tr("Pause"), tr("Pause display updates (analysis continues)"));
  pauseAction_->setCheckable(true);
  recordAction_ = makeAction(QStringLiteral("save"), tr("Record"), tr("Record the input to a TS file while analysing"));
  recordAction_->setCheckable(true);
  recordAction_->setIcon(Icons::icon(QStringLiteral("save"), ThemeManager::instance().error()));
  toolbar_->addAction(startAction_);
  toolbar_->addAction(stopAction_);
  toolbar_->addAction(pauseAction_);
  toolbar_->addAction(recordAction_);
  connect(startAction_, &QAction::triggered, this, &StreamAnalyzerModule::startAnalysis);
  connect(stopAction_, &QAction::triggered, this, &StreamAnalyzerModule::stopAnalysis);
  connect(pauseAction_, &QAction::toggled, this, &StreamAnalyzerModule::setPaused);
  connect(recordAction_, &QAction::toggled, this, &StreamAnalyzerModule::setRecording);

  toolbar_->addSeparator();
  toolbar_->addWidget(new QLabel(tr(" Workspace: "), toolbar_));
  auto* wsGroup = new QActionGroup(this);
  dvbWorkspaceAction_ = new QAction(Icons::icon(QStringLiteral("mosaic")), tr("DVB"), this);
  dvbWorkspaceAction_->setToolTip(tr("DVB workspace: PIDs, services, SI tables, viewers, bitrate / PCR / ETR 290"));
  syntaxWorkspaceAction_ = new QAction(Icons::icon(QStringLiteral("blocks")), tr("Syntax"), this);
  syntaxWorkspaceAction_->setToolTip(tr("Syntax workspace: stream index (TS / PSI / PES / ES items), properties, hex, TR 101 290 occurrences, timing graphs"));
  for (QAction* a : {dvbWorkspaceAction_, syntaxWorkspaceAction_}) {
    a->setCheckable(true);
    wsGroup->addAction(a);
    toolbar_->addAction(a);
    if (auto* b = qobject_cast<QToolButton*>(toolbar_->widgetForAction(a))) b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  }
  dvbWorkspaceAction_->setChecked(true);
  connect(dvbWorkspaceAction_, &QAction::triggered, this, [this]() { setWorkspace(Workspace::Dvb); });
  connect(syntaxWorkspaceAction_, &QAction::triggered, this, [this]() { setWorkspace(Workspace::Syntax); });

  auto* spacer = new QWidget(toolbar_);
  spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  toolbar_->addWidget(spacer);
  toolbar_->addWidget(new QLabel(tr("Layout: "), toolbar_));
  layoutCombo_ = new QComboBox(toolbar_);
  layoutCombo_->setMinimumWidth(130);
  toolbar_->addWidget(layoutCombo_);
  loadLayoutAction_ = makeAction(QStringLiteral("open"), tr("Apply layout"), tr("Apply the selected layout"));
  saveLayoutAction_ = makeAction(QStringLiteral("save"), tr("Save layout..."), tr("Save the current dock arrangement as a named layout"));
  deleteLayoutAction_ = makeAction(QStringLiteral("remove"), tr("Delete layout"), tr("Delete the selected user layout"));
  toolbar_->addAction(loadLayoutAction_);
  toolbar_->addAction(saveLayoutAction_);
  toolbar_->addAction(deleteLayoutAction_);
  connect(layoutCombo_, QOverload<int>::of(&QComboBox::activated), this, [this](int) { applyLayout(layoutCombo_->currentText()); });
  connect(loadLayoutAction_, &QAction::triggered, this, [this]() { applyLayout(layoutCombo_->currentText()); });
  connect(saveLayoutAction_, &QAction::triggered, this, [this]() {
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Save layout"), tr("Layout name:"), QLineEdit::Normal,
                                               builtinLayouts().contains(currentLayout_) ? QString() : currentLayout_, &ok)
                             .trimmed();
    if (!ok || name.isEmpty()) return;
    if (!saveLayout(name)) QMessageBox::warning(this, tr("Save layout"), tr("'%1' is a built-in layout name.").arg(name));
  });
  connect(deleteLayoutAction_, &QAction::triggered, this, [this]() { deleteLayout(layoutCombo_->currentText()); });
  connect(layoutCombo_, &QComboBox::currentTextChanged, this,
          [this](const QString& name) { deleteLayoutAction_->setEnabled(!builtinLayouts().contains(name)); });
  refreshLayoutCombo();
}

QString StreamAnalyzerModule::viewerTitle(Viewer v) const {
  switch (v) {
    case ThumbnailViewer: return tr("Thumb Overview");
    case EpgViewerTab: return tr("EPG Viewer");
    case TeletextViewerTab: return tr("Teletext Viewer");
    case AudioViewerTab: return tr("Audio Viewer");
    case GopViewerTab: return tr("GOP Viewer");
    case ViewerCount: break;
  }
  return QString();
}

void StreamAnalyzerModule::openViewer(Viewer v) {
  if (v < 0 || v >= ViewerCount) return;
  QWidget* w = viewers_[v];
  int idx = viewerTabs_->indexOf(w);
  if (idx < 0) {
    static const char* icons[ViewerCount] = {"mosaic", "grid", "file", "live_monitor", "streameye"};
    idx = viewerTabs_->addTab(w, Icons::icon(QLatin1String(icons[v])), viewerTitle(v));
  }
  viewerTabs_->setCurrentIndex(idx);
}

int StreamAnalyzerModule::openViewerCount() const { return viewerTabs_->count(); }

// ------------------------------------------------------------------------------------------------ layouts

QStringList StreamAnalyzerModule::builtinLayouts() {
  return {tr("Analyzer"), tr("Structure"), tr("Viewers"), tr("Timing / ETR 290"), tr("Syntax")};
}

QStringList StreamAnalyzerModule::userLayouts() const {
  QSettings s;
  s.beginGroup(QLatin1String(kLayoutGroup));
  QStringList names;
  for (const QString& k : s.childKeys()) names << QString::fromUtf8(QByteArray::fromPercentEncoding(k.toUtf8()));
  s.endGroup();
  names.sort(Qt::CaseInsensitive);
  return names;
}

void StreamAnalyzerModule::refreshLayoutCombo() {
  layoutCombo_->blockSignals(true);
  layoutCombo_->clear();
  for (const QString& n : builtinLayouts()) layoutCombo_->addItem(Icons::icon(QStringLiteral("grid")), n);
  const QStringList user = userLayouts();
  if (!user.isEmpty()) layoutCombo_->insertSeparator(layoutCombo_->count());
  for (const QString& n : user) layoutCombo_->addItem(Icons::icon(QStringLiteral("save")), n);
  const int idx = layoutCombo_->findText(currentLayout_);
  layoutCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  layoutCombo_->blockSignals(false);
  deleteLayoutAction_->setEnabled(!builtinLayouts().contains(layoutCombo_->currentText()));
}

bool StreamAnalyzerModule::saveLayout(const QString& name) {
  if (name.isEmpty() || builtinLayouts().contains(name)) return false;
  QSettings s;
  s.beginGroup(QLatin1String(kLayoutGroup));
  s.setValue(QString::fromLatin1(name.toUtf8().toPercentEncoding()), workspace_->saveState(kStateVersion));
  s.endGroup();
  s.setValue(QLatin1String(kLayoutModeGroup) + QLatin1Char('/') + QString::fromLatin1(name.toUtf8().toPercentEncoding()), int(workspaceMode_));
  currentLayout_ = name;
  refreshLayoutCombo();
  Q_EMIT statusMessage(tr("Stream Analyzer: layout '%1' saved").arg(name));
  return true;
}

bool StreamAnalyzerModule::deleteLayout(const QString& name) {
  if (builtinLayouts().contains(name)) return false;
  QSettings s;
  s.beginGroup(QLatin1String(kLayoutGroup));
  const QString key = QString::fromLatin1(name.toUtf8().toPercentEncoding());
  const bool existed = s.contains(key);
  s.remove(key);
  s.endGroup();
  if (currentLayout_ == name) currentLayout_ = builtinLayouts().first();
  refreshLayoutCombo();
  return existed;
}

bool StreamAnalyzerModule::applyLayout(const QString& name) {
  if (builtinLayouts().contains(name)) {
    applyBuiltinLayout(name);
  } else {
    QSettings s;
    s.beginGroup(QLatin1String(kLayoutGroup));
    const QByteArray state = s.value(QString::fromLatin1(name.toUtf8().toPercentEncoding())).toByteArray();
    s.endGroup();
    if (state.isEmpty() || !workspace_->restoreState(state, kStateVersion)) return false;
    pendingLayoutSizes_ = false;
    workspaceMode_ = Workspace(qBound(0, s.value(QLatin1String(kLayoutModeGroup) + QLatin1Char('/') + QString::fromLatin1(name.toUtf8().toPercentEncoding()), 0).toInt(), 1));
    applyWorkspaceVisibility();
  }
  currentLayout_ = name;
  refreshLayoutCombo();
  return true;
}

void StreamAnalyzerModule::applyBuiltinLayout(const QString& name) {
  QMainWindow* w = workspace_;
  auto d = [this](const char* n) { return dockByName_.value(QLatin1String(n)); };
  // Sizes / raise() only work on visible docks: collected here, run after the visibility pass below.
  std::vector<std::function<void()>> later;
  auto resize = [&later, w](const QList<QDockWidget*>& docks, const QList<int>& sizes, Qt::Orientation o) {
    later.push_back([w, docks, sizes, o]() { w->resizeDocks(docks, sizes, o); });
  };
  for (QDockWidget* dock : docks_) {
    dock->setFloating(false);
    w->removeDockWidget(dock);
  }
  toolbar_->show();
  QList<QDockWidget*> visible;
  const QStringList names = builtinLayouts();
  if (name == names.value(4)) {  // Syntax workspace
    visible = syntax_->arrange();
    workspaceMode_ = Workspace::Syntax;
  } else if (name == names.value(1)) {  // Structure: wide trees, hex below, log at the bottom
    w->addDockWidget(Qt::LeftDockWidgetArea, d(kDockPids));
    w->splitDockWidget(d(kDockPids), d(kDockServices), Qt::Horizontal);
    w->splitDockWidget(d(kDockServices), d(kDockSi), Qt::Horizontal);
    w->splitDockWidget(d(kDockSi), d(kDockHex), Qt::Vertical);
    w->addDockWidget(Qt::BottomDockWidgetArea, d(kDockLog));
    w->tabifyDockWidget(d(kDockLog), d(kDockEit));
    visible = {d(kDockPids), d(kDockServices), d(kDockSi), d(kDockHex), d(kDockLog), d(kDockEit)};
    resize({d(kDockPids), d(kDockServices), d(kDockSi)}, {360, 440, 420}, Qt::Horizontal);
    resize({d(kDockLog)}, {160}, Qt::Vertical);
    later.push_back([d]() { d(kDockLog)->raise(); });
  } else if (name == names.value(2)) {  // Viewers: maximise the central viewers
    w->addDockWidget(Qt::LeftDockWidgetArea, d(kDockPids));
    w->tabifyDockWidget(d(kDockPids), d(kDockServices));
    w->addDockWidget(Qt::BottomDockWidgetArea, d(kDockBitrate));
    w->tabifyDockWidget(d(kDockBitrate), d(kDockEit));
    visible = {d(kDockPids), d(kDockServices), d(kDockBitrate), d(kDockEit)};
    resize({d(kDockPids)}, {340}, Qt::Horizontal);
    resize({d(kDockBitrate)}, {150}, Qt::Vertical);
    later.push_back([d]() { d(kDockServices)->raise(); });
    later.push_back([d]() { d(kDockBitrate)->raise(); });
  } else if (name == names.value(3)) {  // Timing / ETR 290
    w->addDockWidget(Qt::LeftDockWidgetArea, d(kDockPids));
    w->splitDockWidget(d(kDockPids), d(kDockEtr), Qt::Horizontal);
    w->addDockWidget(Qt::BottomDockWidgetArea, d(kDockPcr));
    w->splitDockWidget(d(kDockPcr), d(kDockBitrate), Qt::Horizontal);
    w->tabifyDockWidget(d(kDockBitrate), d(kDockLog));
    visible = {d(kDockPids), d(kDockEtr), d(kDockPcr), d(kDockBitrate), d(kDockLog)};
    resize({d(kDockPids), d(kDockEtr)}, {340, 440}, Qt::Horizontal);
    resize({d(kDockPcr)}, {260}, Qt::Vertical);
    later.push_back([d]() { d(kDockBitrate)->raise(); });
  } else {  // Analyzer (default): PIDs | Services over SI | viewers; EIT/Log + Bitrate/PCR/ETR 290 at the bottom
    w->addDockWidget(Qt::LeftDockWidgetArea, d(kDockPids));
    w->splitDockWidget(d(kDockPids), d(kDockServices), Qt::Horizontal);
    w->splitDockWidget(d(kDockServices), d(kDockSi), Qt::Vertical);
    w->tabifyDockWidget(d(kDockSi), d(kDockHex));
    w->addDockWidget(Qt::BottomDockWidgetArea, d(kDockEit));
    w->splitDockWidget(d(kDockEit), d(kDockBitrate), Qt::Horizontal);
    w->tabifyDockWidget(d(kDockEit), d(kDockLog));
    w->tabifyDockWidget(d(kDockBitrate), d(kDockPcr));
    w->tabifyDockWidget(d(kDockBitrate), d(kDockEtr));
    visible = {d(kDockPids), d(kDockServices), d(kDockSi), d(kDockHex), d(kDockEit), d(kDockLog), d(kDockBitrate), d(kDockPcr), d(kDockEtr)};
    resize({d(kDockServices)}, {420}, Qt::Horizontal);
    resize({d(kDockPids)}, {345}, Qt::Horizontal);
    resize({d(kDockEit)}, {190}, Qt::Vertical);
    resize({d(kDockEit), d(kDockBitrate)}, {500, 700}, Qt::Horizontal);
    later.push_back([d]() { d(kDockSi)->raise(); });
    later.push_back([d]() { d(kDockEit)->raise(); });
    later.push_back([d]() { d(kDockBitrate)->raise(); });
  }
  if (name != names.value(4)) {
    workspaceMode_ = Workspace::Dvb;
    lastDvbLayout_ = name;
  }
  // resizeDocks() needs real geometry: re-apply once the workspace has been shown with its final size.
  pendingLayoutSizes_ = !workspace_->isVisible() || workspace_->width() < 400;
  for (QDockWidget* dock : docks_) dock->setVisible(visible.contains(dock));
  for (const auto& f : later) f();
  applyWorkspaceVisibility();
}

void StreamAnalyzerModule::showEvent(QShowEvent* e) {
  ModuleWidget::showEvent(e);
  if (!pendingLayoutSizes_) return;
  QTimer::singleShot(0, this, [this]() {
    if (!pendingLayoutSizes_ || !workspace_->isVisible() || !builtinLayouts().contains(currentLayout_)) return;
    pendingLayoutSizes_ = false;
    applyBuiltinLayout(currentLayout_);
    pendingLayoutSizes_ = false;
  });
}

void StreamAnalyzerModule::applyWorkspaceVisibility() {
  centralStack_->setCurrentIndex(workspaceMode_ == Workspace::Syntax ? 1 : 0);
  if (dvbWorkspaceAction_) {
    dvbWorkspaceAction_->setChecked(workspaceMode_ == Workspace::Dvb);
    syntaxWorkspaceAction_->setChecked(workspaceMode_ == Workspace::Syntax);
  }
  if (workspaceMode_ == Workspace::Syntax) syntax_->refresh(true);
}

void StreamAnalyzerModule::setWorkspace(Workspace ws) {
  if (ws == Workspace::Syntax)
    applyLayout(builtinLayouts().value(4));
  else
    applyLayout(lastDvbLayout_.isEmpty() || lastDvbLayout_ == builtinLayouts().value(4) ? builtinLayouts().first() : lastDvbLayout_);
}

// ------------------------------------------------------------------------------------------------ control

StreamAnalyzerModule::Mode StreamAnalyzerModule::mode() const { return Mode(qMax(0, modeCombo_->currentIndex())); }

StreamAnalyzerModule::InputType StreamAnalyzerModule::inputType() const { return InputType(qMax(0, inputCombo_->currentIndex())); }

int StreamAnalyzerModule::timesliceMs() const { return timesliceCombo_->currentData().toInt(); }

bool StreamAnalyzerModule::isSimulating() const { return simulating_; }

void StreamAnalyzerModule::updateActions() {
  startAction_->setEnabled(!running_);
  stopAction_->setEnabled(running_);
  pauseAction_->setEnabled(running_);
  recordAction_->setEnabled(running_);
  modeCombo_->setEnabled(!running_);
  inputCombo_->setEnabled(!running_);
}

void StreamAnalyzerModule::startAnalysis() {
  if (running_) return;
  if (hasSource()) {
    // Real analysis: mats_net input -> mats_ts TsAnalyzer (+ mats_codec / mats_media / mats_qc) on a worker thread.
    sa::ControllerConfig cfg;
    cfg.source = currentSource();
    cfg.mode = int(mode());
    cfg.inputType = int(inputType());
    cfg.timesliceMs = timesliceMs();
    model_->clear();
    sa::AnalyzerStatus st;
    st.inputAddress = cfg.source;
    st.inputType = inputCombo_->currentText();
    st.mode = modeCombo_->currentText();
    st.running = true;
    model_->setStatus(st);
    QString err;
    if (!controller_->start(cfg, &err)) {
      postEvent(mats::Severity::Error, QStringLiteral("System"), QStringLiteral("input_open_failed"), tr("Cannot start %1: %2").arg(cfg.source, err));
      Q_EMIT statusMessage(tr("Stream Analyzer: cannot start %1: %2").arg(cfg.source, err));
      st.running = false;
      model_->setStatus(st);
      return;
    }
    running_ = true;
    simulating_ = false;
    syntax_->attach(currentSource());
    Q_EMIT startRequested(currentSource(), int(mode()), int(inputType()), timesliceMs());
    Q_EMIT statusMessage(tr("Stream Analyzer: analysing %1").arg(cfg.source));
  } else {
    running_ = true;
    // No source: clearly labelled simulation with demo data.
    simulating_ = true;
    if (model_->pids().isEmpty()) sa::DemoData::populate(model_, QDateTime::currentDateTimeUtc());
    sa::AnalyzerStatus st = model_->status();
    st.running = true;
    st.paused = false;
    st.mode = modeCombo_->currentText() + tr(" - SIMULATION");
    st.simulation = true;
    model_->setStatus(st);
    simTick_ = 0;
    simTimer_->start(qMin(timesliceMs(), 250));
    Q_EMIT statusMessage(tr("Stream Analyzer: no source open - running a SIMULATION with demo data (open a file or URL for a real analysis)"));
  }
  Q_EMIT busyChanged(true);
  updateActions();
}

void StreamAnalyzerModule::stopAnalysis() {
  if (!running_) return;
  running_ = false;
  simTimer_->stop();
  if (!simulating_) {
    controller_->stopAndWait();
    Q_EMIT stopRequested();
  }
  simulating_ = false;
  pauseAction_->setChecked(false);
  recordAction_->setChecked(false);
  sa::AnalyzerStatus st = model_->status();
  st.running = false;
  st.paused = false;
  st.recording = false;
  model_->setStatus(st);
  QVector<sa::AudioInfo> audio = model_->audio();
  for (sa::AudioInfo& a : audio) a.running = false;
  model_->setAudio(audio);
  Q_EMIT busyChanged(false);
  updateActions();
}

void StreamAnalyzerModule::setPaused(bool paused) {
  if (simulating_) {
    if (paused)
      simTimer_->stop();
    else
      simTimer_->start(qMin(timesliceMs(), 250));
  } else {
    controller_->setPaused(paused);
    Q_EMIT pauseRequested(paused);
  }
  sa::AnalyzerStatus st = model_->status();
  st.paused = paused;
  model_->setStatus(st);
}

void StreamAnalyzerModule::setRecording(bool recording) {
  if (!simulating_ && running_) {
    if (recording) {
      QString dir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
      if (dir.isEmpty() || !QDir().mkpath(dir)) dir = QDir::tempPath();
      recordPath_ = QDir(dir).filePath(QStringLiteral("mats_record_%1.ts").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
      controller_->setRecording(recordPath_);
      Q_EMIT statusMessage(tr("Stream Analyzer: recording to %1").arg(recordPath_));
    } else {
      controller_->setRecording(QString());
      if (!recordPath_.isEmpty()) Q_EMIT statusMessage(tr("Stream Analyzer: recording saved to %1").arg(recordPath_));
    }
  }
  Q_EMIT recordRequested(recording);
  sa::AnalyzerStatus st = model_->status();
  st.recording = recording;
  model_->setStatus(st);
}

void StreamAnalyzerModule::postEvent(mats::Severity severity, const QString& category, const QString& code, const QString& message) {
  // through the model: reaches the workspace Log dock and (via eventAdded) the main window Events dock
  mats::Event e;
  e.wallTimeNs = QDateTime::currentMSecsSinceEpoch() * 1000000;
  e.source = currentSource().toStdString();
  e.category = category.toStdString();
  e.code = code.toStdString();
  e.severity = severity;
  e.message = message.toStdString();
  model_->addEvent(e);
}

void StreamAnalyzerModule::onAnalysisFinished(bool ok, const QString& message) {
  if (simulating_) return;
  const bool wasRunning = running_;
  running_ = false;
  pauseAction_->setChecked(false);
  recordAction_->setChecked(false);
  sa::AnalyzerStatus st = model_->status();
  st.running = false;
  st.paused = false;
  st.recording = false;
  model_->setStatus(st);
  QVector<sa::AudioInfo> audio = model_->audio();
  for (sa::AudioInfo& a : audio) a.running = false;
  model_->setAudio(audio);
  if (wasRunning) Q_EMIT busyChanged(false);
  updateActions();
  syntax_->refresh(true);
  bool okOffset = false;
  const qlonglong selectOffset = qEnvironmentVariable("MATS_SA_SELECT_OFFSET").toLongLong(&okOffset, 0);
  if (okOffset) syntax_->jumpToOffset(selectOffset);
  if (!ok)
    postEvent(mats::Severity::Error, QStringLiteral("System"), QStringLiteral("input_error"), tr("Stream Analyzer input error: %1").arg(message));
  else
    postEvent(mats::Severity::Info, QStringLiteral("System"), QStringLiteral("analysis_finished"),
              tr("Stream Analyzer: analysis of %1 finished (%2)").arg(currentSource(), message));
  Q_EMIT statusMessage(ok ? tr("Stream Analyzer: analysis finished (%1), %2 packets").arg(message).arg(model_->status().packets)
                          : tr("Stream Analyzer: %1").arg(message));
}

void StreamAnalyzerModule::simulateTick() {
  sa::DemoData::tick(model_, simTick_++, simTimer_->interval() / 1000.0);
  if (isActive()) Q_EMIT streamTimeChanged(model_->bitrateHistory().isEmpty() ? -1.0 : model_->bitrateHistory().last().timeSec);
}

// ------------------------------------------------------------------------------------------------ ModuleWidget

bool StreamAnalyzerModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  stopAnalysis();
  model_->clear();
  const QString scheme = QUrl(currentSource()).scheme().toLower();
  InputType type = InputType::File;
  if (scheme == QLatin1String("udp")) type = InputType::UdpMulticast;
  if (scheme == QLatin1String("rtp")) type = InputType::Rtp;
  if (scheme == QLatin1String("srt")) type = InputType::Srt;
  if (scheme.startsWith(QLatin1String("http")) || scheme == QLatin1String("hls")) type = InputType::HttpHls;
  inputCombo_->setCurrentIndex(int(type));
  sa::AnalyzerStatus st;
  st.inputAddress = type == InputType::File ? QFileInfo(currentSource()).fileName() : currentSource();
  st.inputType = inputCombo_->currentText();
  st.mode = modeCombo_->currentText();
  model_->setStatus(st);
  const QString modeEnv = qEnvironmentVariable("MATS_SA_MODE");  // debug: raw | t2mi | atsc
  if (!modeEnv.isEmpty()) modeCombo_->setCurrentIndex(modeEnv == QLatin1String("t2mi") ? 1 : modeEnv == QLatin1String("atsc") ? 2 : 0);
  startAnalysis();
  // Debug / screenshot hooks (main --screenshot <dir> <source>): MATS_SA_MODE=raw|t2mi|atsc, MATS_SA_WORKSPACE=syntax,
  // MATS_SA_VIEWER=thumb|epg|teletext|audio|gop, MATS_SA_LAYOUT=<built-in layout name>, MATS_SA_SELECT_OFFSET=<offset>.
  const QString wsEnv = qEnvironmentVariable("MATS_SA_WORKSPACE");
  const QString layoutEnv = qEnvironmentVariable("MATS_SA_LAYOUT");
  if (!layoutEnv.isEmpty()) applyLayout(layoutEnv);
  if (wsEnv == QLatin1String("syntax")) setWorkspace(Workspace::Syntax);
  const QString viewerEnv = qEnvironmentVariable("MATS_SA_VIEWER");
  const QStringList viewerIds = {QStringLiteral("thumb"), QStringLiteral("epg"), QStringLiteral("teletext"), QStringLiteral("audio"), QStringLiteral("gop")};
  if (viewerIds.contains(viewerEnv)) openViewer(Viewer(viewerIds.indexOf(viewerEnv)));
  return true;
}

void StreamAnalyzerModule::closeSource() {
  stopAnalysis();
  syntax_->detach();
  model_->clear();
  ModuleWidget::closeSource();
}

QList<QAction*> StreamAnalyzerModule::toolbarActions() const { return {}; }

QJsonObject StreamAnalyzerModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("layout"), currentLayout_);
  o.insert(QStringLiteral("workspaceMode"), int(workspaceMode_));
  o.insert(QStringLiteral("dvbLayout"), lastDvbLayout_);
  o.insert(QStringLiteral("workspace"), QString::fromLatin1(workspace_->saveState(kStateVersion).toBase64()));
  o.insert(QStringLiteral("mode"), modeCombo_->currentIndex());
  o.insert(QStringLiteral("timeslice"), timesliceCombo_->currentIndex());
  o.insert(QStringLiteral("input"), inputCombo_->currentIndex());
  QJsonArray tabs;
  for (int i = 0; i < viewerTabs_->count(); ++i)
    for (int v = 0; v < ViewerCount; ++v)
      if (viewerTabs_->widget(i) == viewers_[v]) tabs.append(v);
  o.insert(QStringLiteral("viewers"), tabs);
  o.insert(QStringLiteral("currentViewer"), viewerTabs_->currentIndex());
  return o;
}

void StreamAnalyzerModule::restoreState(const QJsonObject& o) {
  modeCombo_->setCurrentIndex(qBound(0, o.value(QStringLiteral("mode")).toInt(0), modeCombo_->count() - 1));
  timesliceCombo_->setCurrentIndex(qBound(0, o.value(QStringLiteral("timeslice")).toInt(1), timesliceCombo_->count() - 1));
  inputCombo_->setCurrentIndex(qBound(0, o.value(QStringLiteral("input")).toInt(0), inputCombo_->count() - 1));
  if (o.contains(QStringLiteral("viewers"))) {
    while (viewerTabs_->count() > 0) viewerTabs_->removeTab(0);
    for (const QJsonValue& v : o.value(QStringLiteral("viewers")).toArray()) openViewer(Viewer(qBound(0, v.toInt(), ViewerCount - 1)));
    if (viewerTabs_->count() == 0) openViewer(ThumbnailViewer);
    viewerTabs_->setCurrentIndex(qBound(0, o.value(QStringLiteral("currentViewer")).toInt(0), viewerTabs_->count() - 1));
  }
  const QString layout = o.value(QStringLiteral("layout")).toString();
  const QByteArray state = QByteArray::fromBase64(o.value(QStringLiteral("workspace")).toString().toLatin1());
  const QString dvbLayout = o.value(QStringLiteral("dvbLayout")).toString();
  if (!dvbLayout.isEmpty()) lastDvbLayout_ = dvbLayout;
  if (!state.isEmpty() && workspace_->restoreState(state, kStateVersion)) {
    currentLayout_ = layout.isEmpty() ? builtinLayouts().first() : layout;
    workspaceMode_ = Workspace(qBound(0, o.value(QStringLiteral("workspaceMode")).toInt(0), 1));
    pendingLayoutSizes_ = false;  // the restored dock geometry wins over the built-in default sizes
    applyWorkspaceVisibility();
    refreshLayoutCombo();
  } else if (!layout.isEmpty()) {
    applyLayout(layout);
  }
}

QString StreamAnalyzerModule::reportFileFilter() const { return tr("JSON report (*.json);;Event log CSV (*.csv)"); }

bool StreamAnalyzerModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return log_->exportCsv(path, error);
  mats::Json root = mats::Json::object();
  root.set("module", moduleId().toStdString());
  root.set("source", currentSource().toStdString());
  root.set("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
  root.set("simulation", simulating_);
  root.set("transport_stream_id", model_->tsId());
  root.set("original_network_id", model_->originalNetworkId());
  root.set("network_name", model_->networkName().toStdString());
  root.set("ts_bitrate_bps", model_->status().tsBitrateBps);
  mats::Json pids = mats::Json::array();
  for (const sa::PidInfo& p : model_->pids())
    pids.push_back(mats::Json::object()
                       .set("pid", p.pid)
                       .set("type", p.description.toStdString())
                       .set("kind", sa::AnalyzerModel::kindName(p.kind).toStdString())
                       .set("language", p.language.toStdString())
                       .set("bitrate_bps", p.bitrateBps)
                       .set("percent", p.percent)
                       .set("cc_errors", qint64(p.ccErrors))
                       .set("scrambled", p.scrambled)
                       .set("referenced", p.referenced));
  root.set("pids", pids);
  mats::Json svcs = mats::Json::array();
  for (const sa::ServiceInfo& s : model_->services()) {
    mats::Json comps = mats::Json::array();
    for (const sa::ElementaryStream& es : s.streams)
      comps.push_back(mats::Json::object()
                          .set("pid", es.pid)
                          .set("stream_type", es.streamType)
                          .set("type", es.typeName.toStdString())
                          .set("language", es.language.toStdString())
                          .set("bitrate_bps", es.bitrateBps));
    svcs.push_back(mats::Json::object()
                       .set("program_number", s.programNumber)
                       .set("name", s.name.toStdString())
                       .set("provider", s.provider.toStdString())
                       .set("pmt_pid", s.pmtPid)
                       .set("pcr_pid", s.pcrPid)
                       .set("bitrate_bps", s.bitrateBps)
                       .set("video", mats::Json::object()
                                         .set("codec", s.codec.toStdString())
                                         .set("resolution", s.resolution.toStdString())
                                         .set("profile_level", s.profileLevel.toStdString())
                                         .set("frame_rate", s.frameRate))
                       .set("now", s.nowTitle.toStdString())
                       .set("next", s.nextTitle.toStdString())
                       .set("components", comps));
  }
  root.set("services", svcs);
  mats::Json etr = mats::Json::object();
  for (const sa::Etr290State& e : model_->etr290())
    etr.set(e.code.toStdString(), mats::Json::object().set("count", e.count).set("last", e.last.toStdString()).set("active", e.active).set("implemented", e.implemented));
  root.set("etr290", etr);
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(QByteArray::fromStdString(root.dump(2)));
  return true;
}

void StreamAnalyzerModule::selfTest() {
  stopAnalysis();
  sa::DemoData::populate(model_, QDateTime::currentDateTimeUtc());
  for (int i = 0; i < 5; ++i) sa::DemoData::tick(model_, i, 0.2);
  // Exercise every viewer (rendered once through grab()) and every built-in layout, then return to the default.
  for (int v = 0; v < ViewerCount; ++v) {
    openViewer(Viewer(v));
    viewers_[v]->grab();
  }
  for (const QString& l : builtinLayouts()) applyLayout(l);
  syntax_->selfTest();
  setWorkspace(Workspace::Syntax);
  setWorkspace(Workspace::Dvb);
  applyLayout(builtinLayouts().first());
  siPanel_->selectTable(QStringLiteral("PAT"));
  teletext_->showPage(model_->services().isEmpty() ? 0 : model_->services().first().pmtPid + 30, 0x100, 0);
  if (!model_->services().isEmpty()) {
    gop_->setService(model_->services().first().programNumber);
    audio_->setService(model_->services().first().programNumber);
  }
  openViewer(GopViewerTab);
  Q_EMIT bitrateChanged(model_->status().tsBitrateBps);
  Q_EMIT statusMessage(tr("Stream Analyzer: selftest data loaded (demo multiplex, %1 PIDs, %2 services)")
                           .arg(model_->pids().size())
                           .arg(model_->services().size()));
}

}  // namespace mats::gui
