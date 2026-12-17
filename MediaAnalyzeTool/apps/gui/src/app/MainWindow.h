// Main window: module sidebar (left), stacked module area, main toolbar (global + active module actions),
// File/View/Tools/Help menus, recent files/URLs, theme switch, status bar (source, bitrate, stream time, event
// counters, busy indicator) and dockable Events / Log / Properties panels. Window + module state persist in QSettings.
#pragma once
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMainWindow>
#include <QPointer>
#include <QStringList>

#include "mats/core/Event.h"

class QAction;
class QActionGroup;
class QDockWidget;
class QLabel;
class QMenu;
class QProgressBar;
class QStackedWidget;
class QToolBar;

namespace mats::gui {

class ModuleWidget;
class EventLogWidget;
class LogWidget;
class JsonTreeView;

class MainWindow : public QMainWindow {
  Q_OBJECT
 public:
  explicit MainWindow(QWidget* parent = nullptr);
  ~MainWindow() override;

  // Modules ----------------------------------------------------------------------------------
  // Returns the module with this id, creating it (and restoring its saved state) on first use. nullptr if unknown.
  ModuleWidget* module(const QString& id);
  ModuleWidget* currentModule() const;
  QString currentModuleId() const;
  QList<ModuleWidget*> createdModules() const;
  int createAllModules();  // instantiates every registered module; returns the number of modules
  bool activateModule(const QString& id);

  // Opens a file/URL in `moduleId` (empty: the current module if it accepts the source, else a suggested one).
  bool openSource(const QString& pathOrUrl, const QString& moduleId = QString(), QString* error = nullptr);

  // Docks / helpers --------------------------------------------------------------------------
  EventLogWidget* eventLog() const { return events_; }
  LogWidget* logWidget() const { return log_; }
  JsonTreeView* propertiesView() const { return properties_; }
  QStringList recentFiles() const;
  void addRecentFile(const QString& path);
  void clearRecentFiles();

  void restoreSettings();
  void saveSettings();
  bool saveScreenshot(const QString& path);  // grabs the window (works offscreen)

 public slots:
  void openFileDialog();
  void openUrlDialog();
  void closeCurrentSource();
  void exportReportDialog();
  void exportEventsDialog();
  void showPreferences();
  void showAbout();
  void setTheme(const QString& name);
  void toggleTheme();
  void toggleFullScreen();
  void resetLayout();
  void loadDemoData();  // runs selfTest() of the current module

 protected:
  void closeEvent(QCloseEvent* e) override;
  void dragEnterEvent(QDragEnterEvent* e) override;
  void dropEvent(QDropEvent* e) override;

 private:
  void createActions();
  void createSidebar();
  void createMenus();
  void createToolBar();
  void createDocks();
  void createStatusBar();
  void connectModule(ModuleWidget* m);
  void rebuildModuleToolbar();
  void updateRecentMenus();
  void updateWindowTitle();
  void updateActionStates();
  void onEventCounts(int info, int warning, int error, int critical);
  void clearStreamStatus();
  bool isCurrent(const QObject* module) const;

  QStackedWidget* stack_ = nullptr;
  QToolBar* sidebar_ = nullptr;
  QToolBar* mainToolBar_ = nullptr;
  QActionGroup* moduleGroup_ = nullptr;
  QHash<QString, QAction*> moduleActions_;
  QHash<QString, ModuleWidget*> modules_;
  QPointer<ModuleWidget> current_;
  QList<QAction*> moduleToolbarActions_;  // actions of the active module currently in mainToolBar_
  QAction* moduleToolbarSeparator_ = nullptr;

  // docks
  QDockWidget* eventsDock_ = nullptr;
  QDockWidget* logDock_ = nullptr;
  QDockWidget* propertiesDock_ = nullptr;
  EventLogWidget* events_ = nullptr;
  LogWidget* log_ = nullptr;
  JsonTreeView* properties_ = nullptr;

  // status bar
  QLabel* sourceLabel_ = nullptr;
  QLabel* bitrateLabel_ = nullptr;
  QLabel* timeLabel_ = nullptr;
  QLabel* countersLabel_ = nullptr;
  QProgressBar* busyBar_ = nullptr;

  // menus / actions
  QMenu* recentFilesMenu_ = nullptr;
  QMenu* recentUrlsMenu_ = nullptr;
  QActionGroup* themeGroup_ = nullptr;
  QAction* openFileAct_ = nullptr;
  QAction* openUrlAct_ = nullptr;
  QAction* closeSourceAct_ = nullptr;
  QAction* exportReportAct_ = nullptr;
  QAction* exportEventsAct_ = nullptr;
  QAction* quitAct_ = nullptr;
  QAction* prefsAct_ = nullptr;
  QAction* themeToggleAct_ = nullptr;
  QAction* fullScreenAct_ = nullptr;
  QAction* resetLayoutAct_ = nullptr;
  QAction* demoAct_ = nullptr;
  QAction* clearEventsAct_ = nullptr;
  QAction* aboutAct_ = nullptr;
  QAction* aboutQtAct_ = nullptr;

  QByteArray defaultState_;
  bool settingsRestored_ = false;
};

}  // namespace mats::gui
