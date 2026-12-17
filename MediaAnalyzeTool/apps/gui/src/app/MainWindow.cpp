#include "app/MainWindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPixmap>
#include <QProgressBar>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QToolBar>
#include <QUrl>

#include "app/AboutDialog.h"
#include "app/Application.h"
#include "app/Icons.h"
#include "app/LogBridge.h"
#include "app/ModuleRegistry.h"
#include "app/ModuleWidget.h"
#include "app/OpenUrlDialog.h"
#include "app/PreferencesDialog.h"
#include "app/SettingsKeys.h"
#include "app/ThemeManager.h"
#include "mats/core/Log.h"
#include "widgets/EventLogWidget.h"
#include "widgets/JsonTreeView.h"
#include "widgets/LogWidget.h"

namespace mats::gui {

namespace {

constexpr const char* kLastDirKey = "recent/lastDir";
constexpr int kDefaultRecentCount = 10;

QString moduleStateKey(const QString& id) {
  return QLatin1String(keys::kModuleStatePrefix) + id + QStringLiteral("/state");
}

bool isUrlSource(const QString& s) {
  const QUrl url(s);
  return url.isValid() && url.scheme().size() > 1 && url.scheme() != QLatin1String("file");
}

QString formatBitrate(double bps) {
  if (bps >= 1e9) return QStringLiteral("%1 Gbit/s").arg(bps / 1e9, 0, 'f', 2);
  if (bps >= 1e6) return QStringLiteral("%1 Mbit/s").arg(bps / 1e6, 0, 'f', 2);
  if (bps >= 1e3) return QStringLiteral("%1 kbit/s").arg(bps / 1e3, 0, 'f', 1);
  return QStringLiteral("%1 bit/s").arg(bps, 0, 'f', 0);
}

QString formatStreamTime(double seconds) {
  const qint64 ms = qint64(seconds * 1000.0 + 0.5);
  const qint64 h = ms / 3600000, m = (ms / 60000) % 60, s = (ms / 1000) % 60, rem = ms % 1000;
  return QStringLiteral("%1:%2:%3.%4")
      .arg(h, 2, 10, QLatin1Char('0'))
      .arg(m, 2, 10, QLatin1Char('0'))
      .arg(s, 2, 10, QLatin1Char('0'))
      .arg(rem, 3, 10, QLatin1Char('0'));
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
  setObjectName(QStringLiteral("MainWindow"));
  setWindowIcon(Icons::appIcon());
  setAcceptDrops(true);
  setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks);

  stack_ = new QStackedWidget(this);
  stack_->setObjectName(QStringLiteral("moduleStack"));
  setCentralWidget(stack_);

  createActions();
  createSidebar();
  createToolBar();
  createDocks();
  createMenus();
  createStatusBar();

  if (Application* app = Application::instance()) {
    if (LogBridge* bridge = app->logBridge())
      connect(bridge, &LogBridge::messageLogged, log_, &LogWidget::appendMessage, Qt::QueuedConnection);
  }
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this](const QString& name) {
    for (QAction* a : themeGroup_->actions()) a->setChecked(a->data().toString() == name);
  });

  resize(1440, 900);
  defaultState_ = saveState();
  updateRecentMenus();
  updateWindowTitle();
  updateActionStates();
}

MainWindow::~MainWindow() = default;

// ------------------------------------------------------------------------------------------------ construction

void MainWindow::createActions() {
  openFileAct_ = new QAction(Icons::icon(QStringLiteral("open")), tr("&Open File..."), this);
  openFileAct_->setShortcut(QKeySequence::Open);
  openFileAct_->setToolTip(tr("Open a media file in the current module"));
  connect(openFileAct_, &QAction::triggered, this, &MainWindow::openFileDialog);

  openUrlAct_ = new QAction(Icons::icon(QStringLiteral("url")), tr("Open &URL / Input..."), this);
  openUrlAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_U));
  openUrlAct_->setToolTip(tr("Open a network or DVB input (UDP, RTP, SRT, HLS, DASH, RTMP, DVB, NDI)"));
  connect(openUrlAct_, &QAction::triggered, this, &MainWindow::openUrlDialog);

  closeSourceAct_ = new QAction(Icons::icon(QStringLiteral("remove")), tr("&Close Source"), this);
  closeSourceAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_W));
  connect(closeSourceAct_, &QAction::triggered, this, &MainWindow::closeCurrentSource);

  exportReportAct_ = new QAction(Icons::icon(QStringLiteral("report")), tr("&Export Report..."), this);
  exportReportAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
  exportReportAct_->setToolTip(tr("Export a report of the current module"));
  connect(exportReportAct_, &QAction::triggered, this, &MainWindow::exportReportDialog);

  exportEventsAct_ = new QAction(Icons::icon(QStringLiteral("export")), tr("Export E&vents..."), this);
  connect(exportEventsAct_, &QAction::triggered, this, &MainWindow::exportEventsDialog);

  quitAct_ = new QAction(tr("&Quit"), this);
  quitAct_->setShortcut(QKeySequence::Quit);
  quitAct_->setMenuRole(QAction::QuitRole);
  connect(quitAct_, &QAction::triggered, this, &QWidget::close);

  prefsAct_ = new QAction(Icons::icon(QStringLiteral("settings")), tr("&Preferences..."), this);
  prefsAct_->setShortcut(QKeySequence::Preferences);
  prefsAct_->setMenuRole(QAction::PreferencesRole);
  connect(prefsAct_, &QAction::triggered, this, &MainWindow::showPreferences);

  themeToggleAct_ = new QAction(Icons::icon(QStringLiteral("theme")), tr("Toggle &Theme"), this);
  themeToggleAct_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T));
  themeToggleAct_->setToolTip(tr("Switch between the dark and light theme"));
  connect(themeToggleAct_, &QAction::triggered, this, &MainWindow::toggleTheme);

  fullScreenAct_ = new QAction(Icons::icon(QStringLiteral("fullscreen")), tr("&Full Screen"), this);
  fullScreenAct_->setShortcut(QKeySequence(Qt::Key_F11));
  fullScreenAct_->setCheckable(true);
  connect(fullScreenAct_, &QAction::triggered, this, &MainWindow::toggleFullScreen);

  resetLayoutAct_ = new QAction(Icons::icon(QStringLiteral("reset")), tr("&Reset Layout"), this);
  connect(resetLayoutAct_, &QAction::triggered, this, &MainWindow::resetLayout);

  demoAct_ = new QAction(Icons::icon(QStringLiteral("info")), tr("Load &Demo Data"), this);
  demoAct_->setToolTip(tr("Fill the current module with deterministic demo data (no real analysis)"));
  connect(demoAct_, &QAction::triggered, this, &MainWindow::loadDemoData);

  clearEventsAct_ = new QAction(Icons::icon(QStringLiteral("clear")), tr("&Clear Event Log"), this);

  aboutAct_ = new QAction(Icons::icon(QStringLiteral("info")), tr("&About MediaAnalyzeTool"), this);
  aboutAct_->setMenuRole(QAction::AboutRole);
  connect(aboutAct_, &QAction::triggered, this, &MainWindow::showAbout);
  aboutQtAct_ = new QAction(tr("About &Qt"), this);
  aboutQtAct_->setMenuRole(QAction::AboutQtRole);
  connect(aboutQtAct_, &QAction::triggered, qApp, &QApplication::aboutQt);
}

void MainWindow::createSidebar() {
  sidebar_ = new QToolBar(tr("Modules"), this);
  sidebar_->setObjectName(QStringLiteral("moduleSidebar"));
  sidebar_->setMovable(false);
  sidebar_->setFloatable(false);
  sidebar_->setOrientation(Qt::Vertical);
  sidebar_->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
  sidebar_->setIconSize(QSize(28, 28));
  sidebar_->setContextMenuPolicy(Qt::PreventContextMenu);
  sidebar_->toggleViewAction()->setText(tr("Module Sidebar"));
  moduleGroup_ = new QActionGroup(this);
  moduleGroup_->setExclusive(true);
  int index = 0;
  for (const ModuleInfo& info : ModuleRegistry::modules()) {
    auto* a = new QAction(Icons::icon(info.id), info.shortTitle, this);
    a->setCheckable(true);
    a->setData(info.id);
    a->setToolTip(QStringLiteral("<b>%1</b><br>%2").arg(info.title.toHtmlEscaped(), info.description.toHtmlEscaped()));
    a->setStatusTip(info.description);
    if (index < 9) a->setShortcut(QKeySequence(int(Qt::CTRL) | int(Qt::Key_1 + index)));
    moduleGroup_->addAction(a);
    sidebar_->addAction(a);
    moduleActions_.insert(info.id, a);
    const QString id = info.id;
    connect(a, &QAction::triggered, this, [this, id]() { activateModule(id); });
    ++index;
  }
  addToolBar(Qt::LeftToolBarArea, sidebar_);
}

void MainWindow::createToolBar() {
  mainToolBar_ = new QToolBar(tr("Main Toolbar"), this);
  mainToolBar_->setObjectName(QStringLiteral("mainToolBar"));
  mainToolBar_->setIconSize(QSize(20, 20));
  mainToolBar_->setToolButtonStyle(Qt::ToolButtonIconOnly);
  mainToolBar_->setMovable(false);
  mainToolBar_->addAction(openFileAct_);
  mainToolBar_->addAction(openUrlAct_);
  mainToolBar_->addAction(exportReportAct_);
  mainToolBar_->addSeparator();
  mainToolBar_->addAction(themeToggleAct_);
  mainToolBar_->addAction(prefsAct_);
  moduleToolbarSeparator_ = mainToolBar_->addSeparator();
  addToolBar(Qt::TopToolBarArea, mainToolBar_);
}

void MainWindow::createDocks() {
  events_ = new EventLogWidget(this);
  eventsDock_ = new QDockWidget(tr("Events"), this);
  eventsDock_->setObjectName(QStringLiteral("eventsDock"));
  eventsDock_->setWidget(events_);
  eventsDock_->setAllowedAreas(Qt::AllDockWidgetAreas);
  addDockWidget(Qt::BottomDockWidgetArea, eventsDock_);

  log_ = new LogWidget(this);
  logDock_ = new QDockWidget(tr("Log"), this);
  logDock_->setObjectName(QStringLiteral("logDock"));
  logDock_->setWidget(log_);
  addDockWidget(Qt::BottomDockWidgetArea, logDock_);
  tabifyDockWidget(eventsDock_, logDock_);
  eventsDock_->raise();

  properties_ = new JsonTreeView(this);
  properties_->setAutoExpandDepth(2);
  propertiesDock_ = new QDockWidget(tr("Properties"), this);
  propertiesDock_->setObjectName(QStringLiteral("propertiesDock"));
  propertiesDock_->setWidget(properties_);
  addDockWidget(Qt::RightDockWidgetArea, propertiesDock_);
  resizeDocks({eventsDock_}, {200}, Qt::Vertical);
  resizeDocks({propertiesDock_}, {260}, Qt::Horizontal);

  connect(clearEventsAct_, &QAction::triggered, events_, &EventLogWidget::clear);
  connect(events_, &EventLogWidget::countsChanged, this, &MainWindow::onEventCounts);
  connect(events_, &EventLogWidget::eventSelected, this, [this](const mats::Event& e) { properties_->setJson(e.toJson()); });
}

void MainWindow::createMenus() {
  QMenu* file = menuBar()->addMenu(tr("&File"));
  file->addAction(openFileAct_);
  file->addAction(openUrlAct_);
  recentFilesMenu_ = file->addMenu(Icons::icon(QStringLiteral("folder")), tr("Recent &Files"));
  recentUrlsMenu_ = file->addMenu(Icons::icon(QStringLiteral("url")), tr("Recent &Inputs"));
  file->addAction(closeSourceAct_);
  file->addSeparator();
  file->addAction(exportReportAct_);
  file->addAction(exportEventsAct_);
  file->addSeparator();
  file->addAction(quitAct_);

  QMenu* view = menuBar()->addMenu(tr("&View"));
  QMenu* modulesMenu = view->addMenu(tr("&Modules"));
  for (const ModuleInfo& info : ModuleRegistry::modules()) {
    QAction* a = moduleActions_.value(info.id);
    if (!a) continue;
    // Menu entries reuse the sidebar actions but with the single-line title.
    auto* m = modulesMenu->addAction(a->icon(), info.title);
    m->setCheckable(true);
    m->setShortcut(a->shortcut());
    a->setShortcut(QKeySequence());  // avoid ambiguous shortcuts: the menu action owns it
    const QString id = info.id;
    connect(m, &QAction::triggered, this, [this, id]() { activateModule(id); });
    connect(a, &QAction::toggled, m, &QAction::setChecked);
  }
  view->addSeparator();
  view->addAction(eventsDock_->toggleViewAction());
  view->addAction(logDock_->toggleViewAction());
  view->addAction(propertiesDock_->toggleViewAction());
  view->addAction(sidebar_->toggleViewAction());
  view->addAction(mainToolBar_->toggleViewAction());
  view->addSeparator();
  QMenu* themeMenu = view->addMenu(Icons::icon(QStringLiteral("theme")), tr("&Theme"));
  themeGroup_ = new QActionGroup(this);
  themeGroup_->setExclusive(true);
  for (const QString& t : ThemeManager::availableThemes()) {
    QAction* a = themeMenu->addAction(t == QLatin1String("dark") ? tr("Dark") : tr("Light"));
    a->setCheckable(true);
    a->setData(t);
    a->setChecked(ThemeManager::instance().current() == t);
    themeGroup_->addAction(a);
    connect(a, &QAction::triggered, this, [this, t]() { setTheme(t); });
  }
  themeMenu->addSeparator();
  themeMenu->addAction(themeToggleAct_);
  view->addAction(fullScreenAct_);
  view->addAction(resetLayoutAct_);

  QMenu* tools = menuBar()->addMenu(tr("&Tools"));
  tools->addAction(demoAct_);
  tools->addAction(clearEventsAct_);
  tools->addSeparator();
  tools->addAction(prefsAct_);

  QMenu* help = menuBar()->addMenu(tr("&Help"));
  help->addAction(aboutAct_);
  help->addAction(aboutQtAct_);
}

void MainWindow::createStatusBar() {
  QStatusBar* sb = statusBar();
  busyBar_ = new QProgressBar(sb);
  busyBar_->setRange(0, 0);
  busyBar_->setMaximumWidth(120);
  busyBar_->setMaximumHeight(14);
  busyBar_->setTextVisible(false);
  busyBar_->setVisible(false);
  sourceLabel_ = new QLabel(sb);
  sourceLabel_->setObjectName(QStringLiteral("statusLabel"));
  sourceLabel_->setMinimumWidth(180);
  bitrateLabel_ = new QLabel(sb);
  bitrateLabel_->setObjectName(QStringLiteral("statusLabel"));
  bitrateLabel_->setToolTip(tr("Bitrate of the current source"));
  timeLabel_ = new QLabel(sb);
  timeLabel_->setObjectName(QStringLiteral("statusLabel"));
  timeLabel_->setToolTip(tr("Stream time"));
  countersLabel_ = new QLabel(sb);
  countersLabel_->setToolTip(tr("Events: info / warning / error / critical"));
  sb->addPermanentWidget(busyBar_);
  sb->addPermanentWidget(sourceLabel_);
  sb->addPermanentWidget(bitrateLabel_);
  sb->addPermanentWidget(timeLabel_);
  sb->addPermanentWidget(countersLabel_);
  clearStreamStatus();
  onEventCounts(0, 0, 0, 0);
  sb->showMessage(tr("Ready"), 3000);
}

// ------------------------------------------------------------------------------------------------ modules

ModuleWidget* MainWindow::module(const QString& id) {
  if (ModuleWidget* existing = modules_.value(id)) return existing;
  ModuleWidget* m = ModuleRegistry::create(id, stack_);
  if (!m) return nullptr;
  modules_.insert(id, m);
  stack_->addWidget(m);
  connectModule(m);
  const QString stateText = QSettings().value(moduleStateKey(id)).toString();
  if (!stateText.isEmpty()) {
    const QJsonDocument doc = QJsonDocument::fromJson(stateText.toUtf8());
    if (doc.isObject()) m->restoreState(doc.object());
  }
  MATS_LOG_DEBUG("gui", "module %s created", id.toUtf8().constData());
  return m;
}

ModuleWidget* MainWindow::currentModule() const { return current_.data(); }

QString MainWindow::currentModuleId() const { return current_ ? current_->moduleId() : QString(); }

QList<ModuleWidget*> MainWindow::createdModules() const {
  QList<ModuleWidget*> out;
  for (const QString& id : ModuleRegistry::ids())
    if (ModuleWidget* m = modules_.value(id)) out << m;
  return out;
}

int MainWindow::createAllModules() {
  int n = 0;
  for (const QString& id : ModuleRegistry::ids())
    if (module(id)) ++n;
  return n;
}

bool MainWindow::activateModule(const QString& id) {
  ModuleWidget* m = module(id);
  if (!m) return false;
  if (current_ == m) {
    if (QAction* a = moduleActions_.value(id)) a->setChecked(true);
    return true;
  }
  if (current_) current_->deactivated();
  current_ = m;
  stack_->setCurrentWidget(m);
  if (QAction* a = moduleActions_.value(id)) a->setChecked(true);
  m->activated();
  rebuildModuleToolbar();
  clearStreamStatus();
  busyBar_->setVisible(false);
  properties_->clear();
  updateWindowTitle();
  updateActionStates();
  statusBar()->showMessage(m->title(), 2000);
  return true;
}

bool MainWindow::isCurrent(const QObject* module) const { return current_ && current_.data() == module; }

void MainWindow::connectModule(ModuleWidget* m) {
  connect(m, &ModuleWidget::statusMessage, this, [this](const QString& msg) { statusBar()->showMessage(msg, 6000); });
  connect(m, &ModuleWidget::eventEmitted, events_, &EventLogWidget::addEvent);
  connect(m, &ModuleWidget::selectionJson, this, [this, m](const mats::Json& j) {
    if (isCurrent(m)) properties_->setJson(j);
  });
  connect(m, &ModuleWidget::sourceChanged, this, [this, m](const QString& src) {
    if (!src.isEmpty() && !isUrlSource(src) && QFileInfo(src).isFile()) addRecentFile(src);
    if (isCurrent(m)) {
      updateWindowTitle();
      updateActionStates();
      sourceLabel_->setText(src.isEmpty() ? tr("no source") : QFileInfo(src).fileName().isEmpty() ? src : QFileInfo(src).fileName());
      sourceLabel_->setToolTip(src);
    }
  });
  connect(m, &ModuleWidget::bitrateChanged, this, [this, m](double bps) {
    if (isCurrent(m)) bitrateLabel_->setText(bps > 0 ? formatBitrate(bps) : QStringLiteral("- bit/s"));
  });
  connect(m, &ModuleWidget::streamTimeChanged, this, [this, m](double sec) {
    if (isCurrent(m)) timeLabel_->setText(sec >= 0 ? formatStreamTime(sec) : QStringLiteral("--:--:--.---"));
  });
  connect(m, &ModuleWidget::toolbarActionsChanged, this, [this, m]() {
    if (isCurrent(m)) rebuildModuleToolbar();
  });
  connect(m, &ModuleWidget::openSourceRequested, this, [this](const QString& moduleId, const QString& source) {
    QString err;
    if (!openSource(source, moduleId, &err)) QMessageBox::warning(this, tr("Open"), tr("Cannot open %1:\n%2").arg(source, err));
  });
  connect(m, &ModuleWidget::busyChanged, this, [this, m](bool busy) {
    if (isCurrent(m)) busyBar_->setVisible(busy);
  });
}

void MainWindow::rebuildModuleToolbar() {
  for (QAction* a : moduleToolbarActions_) mainToolBar_->removeAction(a);
  moduleToolbarActions_.clear();
  if (!current_) return;
  moduleToolbarActions_ = current_->toolbarActions();
  mainToolBar_->addActions(moduleToolbarActions_);
  moduleToolbarSeparator_->setVisible(!moduleToolbarActions_.isEmpty());
}

void MainWindow::updateWindowTitle() {
  QString t = QStringLiteral("MediaAnalyzeTool");
  if (current_) {
    t += QStringLiteral(" - ") + current_->title();
    if (current_->hasSource()) t += QStringLiteral(" - ") + current_->currentSource();
  }
  setWindowTitle(t);
}

void MainWindow::updateActionStates() {
  const bool has = current_ && current_->hasSource();
  closeSourceAct_->setEnabled(has);
  exportReportAct_->setEnabled(current_ != nullptr);
  demoAct_->setEnabled(current_ != nullptr);
  if (current_) {
    const QString src = current_->currentSource();
    sourceLabel_->setText(has ? (QFileInfo(src).fileName().isEmpty() ? src : QFileInfo(src).fileName()) : tr("no source"));
    sourceLabel_->setToolTip(src);
  }
}

void MainWindow::clearStreamStatus() {
  bitrateLabel_->setText(QStringLiteral("- bit/s"));
  timeLabel_->setText(QStringLiteral("--:--:--.---"));
}

void MainWindow::onEventCounts(int info, int warning, int error, int critical) {
  const ThemeManager& tm = ThemeManager::instance();
  countersLabel_->setText(QStringLiteral("<span style='color:%1'>&#9679; %2</span>&nbsp; <span style='color:%3'>&#9679; %4</span>&nbsp; "
                                         "<span style='color:%5'>&#9679; %6</span>&nbsp; <span style='color:%7'>&#9679; %8</span>")
                              .arg(tm.info().name())
                              .arg(info)
                              .arg(tm.warning().name())
                              .arg(warning)
                              .arg(tm.error().name())
                              .arg(error)
                              .arg(tm.critical().name())
                              .arg(critical));
}

// ------------------------------------------------------------------------------------------------ sources

bool MainWindow::openSource(const QString& pathOrUrl, const QString& moduleId, QString* error) {
  const QString src = pathOrUrl.trimmed();
  QString id = moduleId;
  if (id.isEmpty()) {
    if (current_ && current_->acceptsSource(src))
      id = current_->moduleId();
    else
      id = ModuleRegistry::suggestModuleFor(src);
  }
  if (!activateModule(id)) {
    if (error) *error = tr("Unknown module '%1'").arg(id);
    return false;
  }
  QString err;
  if (!current_->openSource(src, &err)) {
    if (error) *error = err;
    statusBar()->showMessage(tr("Cannot open %1: %2").arg(src, err), 8000);
    MATS_LOG_WARN("gui", "cannot open %s: %s", src.toUtf8().constData(), err.toUtf8().constData());
    return false;
  }
  if (isUrlSource(src)) OpenUrlDialog::addToHistory(src);
  updateRecentMenus();
  updateWindowTitle();
  updateActionStates();
  return true;
}

void MainWindow::openFileDialog() {
  QSettings s;
  const QString dir = s.value(QLatin1String(kLastDirKey), QDir::homePath()).toString();
  const QString filter =
      tr("Media files (*.ts *.m2ts *.mts *.trp *.tp *.mpg *.mpeg *.vob *.mp4 *.m4v *.mov *.mkv *.webm *.avi *.mxf *.264 *.h264 "
         "*.avc *.265 *.h265 *.hevc *.266 *.vvc *.ivf *.obu *.m2v *.yuv *.y4m *.wav *.aac *.ac3 *.mp2);;"
         "Transport streams (*.ts *.m2ts *.mts *.trp *.tp);;Containers (*.mp4 *.m4v *.mov *.mkv *.webm *.avi *.mxf);;"
         "Elementary streams (*.264 *.h264 *.avc *.265 *.h265 *.hevc *.266 *.vvc *.ivf *.obu *.m2v);;Raw video (*.yuv *.y4m);;"
         "All files (*)");
  const QString path = QFileDialog::getOpenFileName(this, tr("Open media file"), dir, filter);
  if (path.isEmpty()) return;
  s.setValue(QLatin1String(kLastDirKey), QFileInfo(path).absolutePath());
  QString err;
  if (!openSource(path, QString(), &err)) QMessageBox::warning(this, tr("Open file"), tr("Cannot open %1:\n%2").arg(path, err));
}

void MainWindow::openUrlDialog() {
  OpenUrlDialog dlg(this);
  if (dlg.exec() != QDialog::Accepted) return;
  const QString url = dlg.url();
  if (url.isEmpty()) return;
  QString err;
  if (!openSource(url, QString(), &err)) QMessageBox::warning(this, tr("Open input"), tr("Cannot open %1:\n%2").arg(url, err));
}

void MainWindow::closeCurrentSource() {
  if (!current_) return;
  current_->closeSource();
  updateWindowTitle();
  updateActionStates();
  clearStreamStatus();
}

QStringList MainWindow::recentFiles() const { return QSettings().value(QLatin1String(keys::kRecentFiles)).toStringList(); }

void MainWindow::addRecentFile(const QString& path) {
  QSettings s;
  QStringList l = s.value(QLatin1String(keys::kRecentFiles)).toStringList();
  const QString abs = QFileInfo(path).absoluteFilePath();
  l.removeAll(abs);
  l.prepend(abs);
  const int maxCount = qBound(1, s.value(QLatin1String(keys::kRecentCount), kDefaultRecentCount).toInt(), 50);
  while (l.size() > maxCount) l.removeLast();
  s.setValue(QLatin1String(keys::kRecentFiles), l);
  updateRecentMenus();
}

void MainWindow::clearRecentFiles() {
  QSettings().remove(QLatin1String(keys::kRecentFiles));
  updateRecentMenus();
}

void MainWindow::updateRecentMenus() {
  recentFilesMenu_->clear();
  const QStringList files = recentFiles();
  int i = 1;
  for (const QString& f : files) {
    QAction* a = recentFilesMenu_->addAction(QStringLiteral("&%1  %2").arg(i % 10).arg(QDir::toNativeSeparators(f)));
    a->setEnabled(QFileInfo::exists(f));
    connect(a, &QAction::triggered, this, [this, f]() {
      QString err;
      if (!openSource(f, QString(), &err)) QMessageBox::warning(this, tr("Open file"), tr("Cannot open %1:\n%2").arg(f, err));
    });
    ++i;
  }
  if (files.isEmpty()) recentFilesMenu_->addAction(tr("(empty)"))->setEnabled(false);
  recentFilesMenu_->addSeparator();
  QAction* clear = recentFilesMenu_->addAction(Icons::icon(QStringLiteral("clear")), tr("Clear List"));
  clear->setEnabled(!files.isEmpty());
  connect(clear, &QAction::triggered, this, &MainWindow::clearRecentFiles);

  recentUrlsMenu_->clear();
  const QStringList urls = OpenUrlDialog::history();
  for (const QString& u : urls) {
    QAction* a = recentUrlsMenu_->addAction(u);
    connect(a, &QAction::triggered, this, [this, u]() {
      QString err;
      if (!openSource(u, QString(), &err)) QMessageBox::warning(this, tr("Open input"), tr("Cannot open %1:\n%2").arg(u, err));
    });
  }
  if (urls.isEmpty()) recentUrlsMenu_->addAction(tr("(empty)"))->setEnabled(false);
}

// ------------------------------------------------------------------------------------------------ reports / dialogs

void MainWindow::exportReportDialog() {
  if (!current_) return;
  QSettings s;
  const QString dir = s.value(QLatin1String(keys::kReportDir), s.value(QLatin1String(kLastDirKey), QDir::homePath())).toString();
  const QString base = current_->hasSource() ? QFileInfo(current_->currentSource()).completeBaseName() : current_->moduleId();
  QString selectedFilter;
  const QString path = QFileDialog::getSaveFileName(this, tr("Export %1 report").arg(current_->title()),
                                                    QDir(dir).filePath(base + QStringLiteral("_report")),
                                                    current_->reportFileFilter(), &selectedFilter);
  if (path.isEmpty()) return;
  QString finalPath = path;
  if (QFileInfo(finalPath).suffix().isEmpty()) {
    // Take the first extension of the selected filter, e.g. "JSON report (*.json)" -> ".json".
    const int star = int(selectedFilter.indexOf(QStringLiteral("*.")));
    if (star >= 0) {
      int end = star + 2;
      while (end < selectedFilter.size() && selectedFilter.at(end).isLetterOrNumber()) ++end;
      finalPath += selectedFilter.mid(star + 1, end - star - 1);
    }
  }
  QString err;
  if (!current_->exportReport(finalPath, &err)) {
    QMessageBox::warning(this, tr("Export report"), tr("Cannot export the report:\n%1").arg(err));
    return;
  }
  statusBar()->showMessage(tr("Report written to %1").arg(finalPath), 6000);
}

void MainWindow::exportEventsDialog() {
  QString selected;
  const QString path = QFileDialog::getSaveFileName(this, tr("Export events"), QDir::homePath() + QStringLiteral("/events.csv"),
                                                    tr("CSV (*.csv);;JSON (*.json)"), &selected);
  if (path.isEmpty()) return;
  QString err;
  const bool json = path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive) || selected.contains(QLatin1String("json"));
  const bool ok = json ? events_->exportJson(path, &err) : events_->exportCsv(path, &err);
  if (!ok) QMessageBox::warning(this, tr("Export events"), err);
  else statusBar()->showMessage(tr("Events written to %1").arg(path), 6000);
}

void MainWindow::showPreferences() {
  PreferencesDialog dlg(this);
  connect(&dlg, &PreferencesDialog::themeChanged, this, &MainWindow::setTheme);
  connect(&dlg, &PreferencesDialog::settingsChanged, this, &MainWindow::updateRecentMenus);
  dlg.exec();
}

void MainWindow::showAbout() {
  AboutDialog dlg(this);
  dlg.exec();
}

void MainWindow::setTheme(const QString& name) {
  if (Application* app = Application::instance())
    app->setTheme(name);
  else
    ThemeManager::instance().apply(name);
  onEventCounts(events_->countBySeverity(mats::Severity::Info), events_->countBySeverity(mats::Severity::Warning),
                events_->countBySeverity(mats::Severity::Error), events_->countBySeverity(mats::Severity::Critical));
}

void MainWindow::toggleTheme() { setTheme(ThemeManager::instance().isDark() ? QStringLiteral("light") : QStringLiteral("dark")); }

void MainWindow::toggleFullScreen() {
  if (!isFullScreen() && current_ && current_->handleFullScreenRequest()) {
    fullScreenAct_->setChecked(false);
    return;
  }
  if (isFullScreen())
    showNormal();
  else
    showFullScreen();
  fullScreenAct_->setChecked(isFullScreen());
}

void MainWindow::resetLayout() {
  restoreState(defaultState_);
  sidebar_->show();
  mainToolBar_->show();
  eventsDock_->show();
  logDock_->show();
  propertiesDock_->show();
  eventsDock_->raise();
}

void MainWindow::loadDemoData() {
  if (!current_) return;
  current_->selfTest();
  statusBar()->showMessage(tr("%1: demo data loaded (not a real analysis)").arg(current_->title()), 6000);
}

// ------------------------------------------------------------------------------------------------ settings

void MainWindow::restoreSettings() {
  QSettings s;
  const QByteArray geometry = s.value(QLatin1String(keys::kGeometry)).toByteArray();
  if (!geometry.isEmpty()) restoreGeometry(geometry);
  const QByteArray state = s.value(QLatin1String(keys::kWindowState)).toByteArray();
  if (!state.isEmpty()) restoreState(state);
  QString id = s.value(QLatin1String(keys::kCurrentModule)).toString();
  if (!ModuleRegistry::find(id)) id = ModuleRegistry::ids().value(0);
  activateModule(id);
  settingsRestored_ = true;
}

void MainWindow::saveSettings() {
  QSettings s;
  s.setValue(QLatin1String(keys::kGeometry), saveGeometry());
  s.setValue(QLatin1String(keys::kWindowState), saveState());
  if (current_) s.setValue(QLatin1String(keys::kCurrentModule), current_->moduleId());
  for (ModuleWidget* m : createdModules()) {
    const QJsonObject st = m->saveState();
    s.setValue(moduleStateKey(m->moduleId()), QString::fromUtf8(QJsonDocument(st).toJson(QJsonDocument::Compact)));
  }
}

bool MainWindow::saveScreenshot(const QString& path) {
  const QPixmap pm = grab();
  return !pm.isNull() && pm.save(path);
}

// ------------------------------------------------------------------------------------------------ events

void MainWindow::closeEvent(QCloseEvent* e) {
  saveSettings();
  for (ModuleWidget* m : createdModules()) m->closeSource();
  e->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) {
  if (e->mimeData()->hasUrls() || e->mimeData()->hasText()) e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e) {
  QStringList sources;
  if (e->mimeData()->hasUrls()) {
    for (const QUrl& u : e->mimeData()->urls()) sources << (u.isLocalFile() ? u.toLocalFile() : u.toString());
  } else if (e->mimeData()->hasText()) {
    sources << e->mimeData()->text().trimmed();
  }
  if (sources.isEmpty()) return;
  e->acceptProposedAction();
  // Several files: open the first in the analysing module; the rest are added to the recent list.
  QString err;
  if (!openSource(sources.first(), QString(), &err))
    QMessageBox::warning(this, tr("Open"), tr("Cannot open %1:\n%2").arg(sources.first(), err));
  for (int i = 1; i < sources.size(); ++i)
    if (QFileInfo(sources[i]).isFile()) addRecentFile(sources[i]);
}

}  // namespace mats::gui
