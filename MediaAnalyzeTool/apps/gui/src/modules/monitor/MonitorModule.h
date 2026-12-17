// DVB Monitor: 24/7 multi-input monitoring desktop client. Pages: Dashboard (input cards + alarm log), Thumbs,
// Video quality (NR blocking / blurring / ringing + bitrate, gauges), Loudness, ETR 290 per input, Settings (SNMP,
// thresholds, web dashboard). The same views are served as a web UI by mats_monitor.
//
// Model seam: monitor::MonitorModel (model/MonitorModel.h). Real inputs are monitored by monitor::MonitorRuntime
// (mats::monitor::MonitorEngine + WebDashboard in-process, one engine::ChannelProcessor per input) which writes into
// model() and applies settings(). Without real inputs, Start runs a clearly labelled simulation (model/MonitorDemo).
#pragma once
#include <QStringList>

#include "app/ModuleWidget.h"
#include "modules/monitor/pages/MonitorPages.h"

class QTabWidget;
class QTimer;
class QLabel;

namespace mats::gui {

namespace monitor {
class MonitorModel;
class MonitorRuntime;
class DashboardPage;
}  // namespace monitor

class MonitorModule : public ModuleWidget {
  Q_OBJECT
 public:
  enum Page { DashboardTab = 0, ThumbsTab, VideoQualityTab, LoudnessTab, Etr290Tab, SettingsTab, PageCount };

  explicit MonitorModule(QWidget* parent = nullptr);

  QString moduleId() const override { return QStringLiteral("monitor"); }
  QString title() const override { return tr("DVB Monitor"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;  // adds a monitored input
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;
  void activated() override;
  void deactivated() override;

  // ---- model seam ----
  monitor::MonitorModel* model() const { return model_; }
  monitor::MonitorRuntime* runtime() const { return runtime_; }
  monitor::MonitorSettings settings() const;
  void setSettings(const monitor::MonitorSettings& s);

  // ---- control ----
  QString addInput(const QString& name, const QString& url, const QString& tuning = QString());  // returns input id
  void removeInput(const QString& inputId);
  void startMonitoring();
  void stopMonitoring();
  bool isRunning() const { return running_; }
  void showPage(Page page);
  void showProgram(const QString& inputId, int program);  // opens the video quality page for a service

 signals:
  void startRequested(const QStringList& inputUrls);
  void stopRequested();
  void settingsChanged();
  void testTrapRequested();

 private:
  void buildUi();
  void simulateTick();
  void updateHeader();
  void clearDemo();

  monitor::MonitorModel* model_ = nullptr;
  monitor::MonitorRuntime* runtime_ = nullptr;
  bool demoPopulated_ = false;
  QTabWidget* tabs_ = nullptr;
  QLabel* header_ = nullptr;
  monitor::DashboardPage* dashboard_ = nullptr;
  monitor::ThumbsPage* thumbs_ = nullptr;
  monitor::VideoQualityPage* vq_ = nullptr;
  monitor::LoudnessPage* loudness_ = nullptr;
  monitor::Etr290Page* etr290_ = nullptr;
  monitor::SettingsPage* settings_ = nullptr;
  QTimer* simTimer_ = nullptr;
  int simTick_ = 0;
  bool running_ = false;
  bool simulating_ = false;
  int nextInput_ = 1;

  QAction* startAction_ = nullptr;
  QAction* stopAction_ = nullptr;
  QAction* addAction_ = nullptr;
  QAction* removeAction_ = nullptr;
  QAction* ackAction_ = nullptr;
  QAction* webAction_ = nullptr;
};

}  // namespace mats::gui
