// Stream Analyzer: dockable DVB/MPEG-TS analyzer workspace.
//
// An inner QMainWindow hosts real QDockWidgets (PIDs, Services, SI/PSI/PSIP, Section hex, EIT Now/Next, Log, Bitrate,
// PCR, ETR 290) around a tabbed viewer area (Thumbnail overview, EPG, Teletext, Audio, GOP). A toolbar offers mode /
// timeslice / input selection, start / stop / pause / record and named layouts (built-in + user layouts stored as
// QMainWindow::saveState blobs in QSettings). The workspace status bar shows input, packets/s, bitrate + utilisation,
// PCR state and wall clock.
//
// Model seam: every panel reads from sa::AnalyzerModel (model/AnalyzerModel.h). sa::StreamAnalyzerController
// (engine/SaController.h) runs mats_net input -> mats::ts::TsAnalyzer (+ mats_codec GOP / ES items, mats_media
// thumbnails / audio, mats_qc loudness, analyzer teletext / EPG decoders) on a worker thread and fills model().
// A second "Syntax" workspace (syntax/SyntaxWorkspace.h) shows the StreamIndex, TR 101 290 occurrences and offset
// based timing graphs. Without an open source, Start runs a clearly labelled simulation from model/DemoData
// (also used by --selftest).
#pragma once
#include <QHash>
#include <QStringList>

#include "app/ModuleWidget.h"

class QComboBox;
class QDockWidget;
class QMainWindow;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QToolBar;
class QToolButton;

namespace mats::gui {

class EventLogWidget;

namespace sa {
class AnalyzerModel;
class PidPanel;
class ServicePanel;
class SiTablePanel;
class SectionHexPanel;
class ThumbnailOverview;
class EpgViewer;
class TeletextViewer;
class AudioViewer;
class GopViewer;
class EitNowNextPanel;
class BitratePanel;
class PcrPanel;
class Etr290Panel;
class AnalyzerStatusBar;
class StreamAnalyzerController;
class SyntaxWorkspace;
}  // namespace sa

class StreamAnalyzerModule : public ModuleWidget {
  Q_OBJECT
 public:
  enum Viewer { ThumbnailViewer = 0, EpgViewerTab, TeletextViewerTab, AudioViewerTab, GopViewerTab, ViewerCount };
  enum class Mode { RawTs = 0, DvbT2Mi, Atsc };
  enum class InputType { File = 0, UdpMulticast, Rtp, Srt, HttpHls };

  explicit StreamAnalyzerModule(QWidget* parent = nullptr);
  ~StreamAnalyzerModule() override;

  QString moduleId() const override { return QStringLiteral("stream_analyzer"); }
  QString title() const override { return tr("Stream Analyzer"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;
  void closeSource() override;
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;

  // ---- model seam ----
  sa::AnalyzerModel* model() const { return model_; }
  Mode mode() const;
  InputType inputType() const;
  int timesliceMs() const;  // 100 / 1000 / 10000

  // ---- control (toolbar actions call these; the analysis worker reports back through model()) ----
  void startAnalysis();
  void stopAnalysis();
  void setPaused(bool paused);
  void setRecording(bool recording);
  bool isRunning() const { return running_; }
  bool isSimulating() const;
  sa::StreamAnalyzerController* controller() const { return controller_; }

  // ---- workspaces: "DVB" (viewers + PID/service/SI docks) and "Syntax" (stream index, TR 101 290, timing graphs)
  enum class Workspace { Dvb = 0, Syntax };
  void setWorkspace(Workspace w);
  Workspace workspaceMode() const { return workspaceMode_; }
  sa::SyntaxWorkspace* syntaxWorkspace() const { return syntax_; }

  // ---- workspace ----
  QMainWindow* workspace() const { return workspace_; }
  QList<QDockWidget*> docks() const { return docks_; }
  void openViewer(Viewer v);
  int openViewerCount() const;
  static QStringList builtinLayouts();
  QStringList userLayouts() const;
  bool applyLayout(const QString& name);
  bool saveLayout(const QString& name);    // stores the current dock state under `name` (not for built-in names)
  bool deleteLayout(const QString& name);
  QString currentLayout() const { return currentLayout_; }

 signals:
  // The analysis layer connects here (next phase). timesliceMs = measurement aggregation period.
  void startRequested(const QString& source, int mode, int inputType, int timesliceMs);
  void stopRequested();
  void pauseRequested(bool paused);
  void recordRequested(bool recording);

 protected:
  void showEvent(QShowEvent* e) override;

 private:
  void buildWorkspace();
  void buildToolBar();
  QDockWidget* addDock(const QString& objectName, const QString& title, QWidget* w);
  void applyBuiltinLayout(const QString& name);
  void refreshLayoutCombo();
  void simulateTick();
  void updateActions();
  void onAnalysisFinished(bool ok, const QString& message);
  void postEvent(mats::Severity severity, const QString& category, const QString& code, const QString& message);
  void applyWorkspaceVisibility();
  QString viewerTitle(Viewer v) const;

  sa::AnalyzerModel* model_ = nullptr;
  QMainWindow* workspace_ = nullptr;
  QToolBar* toolbar_ = nullptr;
  QComboBox* modeCombo_ = nullptr;
  QComboBox* timesliceCombo_ = nullptr;
  QComboBox* inputCombo_ = nullptr;
  QComboBox* layoutCombo_ = nullptr;
  QTabWidget* viewerTabs_ = nullptr;
  QToolButton* viewerMenuButton_ = nullptr;
  QWidget* viewers_[ViewerCount] = {nullptr, nullptr, nullptr, nullptr, nullptr};
  QList<QDockWidget*> docks_;
  QHash<QString, QDockWidget*> dockByName_;

  sa::PidPanel* pidPanel_ = nullptr;
  sa::ServicePanel* servicePanel_ = nullptr;
  sa::SiTablePanel* siPanel_ = nullptr;
  sa::SectionHexPanel* hexPanel_ = nullptr;
  sa::ThumbnailOverview* thumbs_ = nullptr;
  sa::EpgViewer* epg_ = nullptr;
  sa::TeletextViewer* teletext_ = nullptr;
  sa::AudioViewer* audio_ = nullptr;
  sa::GopViewer* gop_ = nullptr;
  sa::EitNowNextPanel* eit_ = nullptr;
  sa::BitratePanel* bitrate_ = nullptr;
  sa::PcrPanel* pcr_ = nullptr;
  sa::Etr290Panel* etr290_ = nullptr;
  EventLogWidget* log_ = nullptr;
  sa::AnalyzerStatusBar* statusStrip_ = nullptr;

  QAction* startAction_ = nullptr;
  QAction* stopAction_ = nullptr;
  QAction* pauseAction_ = nullptr;
  QAction* recordAction_ = nullptr;
  QAction* saveLayoutAction_ = nullptr;
  QAction* loadLayoutAction_ = nullptr;
  QAction* deleteLayoutAction_ = nullptr;

  sa::StreamAnalyzerController* controller_ = nullptr;
  sa::SyntaxWorkspace* syntax_ = nullptr;
  QStackedWidget* centralStack_ = nullptr;
  QAction* dvbWorkspaceAction_ = nullptr;
  QAction* syntaxWorkspaceAction_ = nullptr;
  Workspace workspaceMode_ = Workspace::Dvb;
  QString lastDvbLayout_;
  QString recordPath_;
  bool pendingLayoutSizes_ = false;

  QTimer* simTimer_ = nullptr;
  int simTick_ = 0;
  bool running_ = false;
  bool simulating_ = false;
  QString currentLayout_;
};

}  // namespace mats::gui
