// Video Quality Estimator: full-reference comparison of up to two encoded / decoded streams (A, B) against a RAW
// reference (or B against A without RAW).
//
// Workspace (inner QMainWindow, dockable like the Stream Analyzer):
//   * central views A / Diff / B / RAW, as one tab set or side by side ([A|Diff] [B|RAW]); synchronised zoom / pan
//     (YuvViewGroup), block grid, ROI rectangle drawn with the mouse ("x;y;w;h" text field in the toolbar)
//   * Diff: none / absolute / amplified / temperature heatmap (mats::yuv diff), component Y/U/V, pair A-RAW /
//     B-RAW / A-B, amplification
//   * docks: Stream A / Stream B info (VideoEsAnalyzer statistics for encoded inputs, format for raw inputs),
//     Graphics (metric selector, line per comparison over the frame-size bars of A and B, cursor synced with the
//     shown frame, stream / frame value trees), Frames (per-frame Y/U/V/Avg table with colour scales), Summary
//     (sequence averages + APSNR)
//   * metrics (PSNR, SSIM, MS-SSIM, MSE, MSAD, VQM, NQI, VMAF if available) computed on a worker thread
//     (QtConcurrent) with progress and cancel, on the ROI only when one is set
//   * CSV / JSON export
// Inputs are raw YUV / Y4M files (format dialog: size, pixel format, fps, start offset) or anything FFmpeg reads.
#pragma once
#include <QJsonObject>
#include <QVector>
#include <atomic>
#include <memory>

#include "app/ModuleWidget.h"
#include "modules/vq_estimator/model/VqAsync.h"
#include "modules/vq_estimator/model/VqDisplay.h"
#include "modules/vq_estimator/model/VqEsProbe.h"
#include "modules/vq_estimator/model/VqInput.h"
#include "modules/vq_estimator/model/VqMetrics.h"

class QAction;
class QComboBox;
class QDockWidget;
class QLabel;
class QLineEdit;
class QMainWindow;
class QProgressBar;
class QSpinBox;
class QTabWidget;
class QTableView;
class QTimer;
class QToolBar;
class QToolButton;
class QWidget;

namespace mats::gui {

class TableWidgetBase;
class VqFrameChart;
class VqStreamInfoTree;
class YuvImageView;
class YuvViewGroup;

namespace vq {
class VqFrameTableModel;
}

class VqEstimatorModule : public ModuleWidget {
  Q_OBJECT
 public:
  enum Slot { SlotA = vq::SlotA, SlotB = vq::SlotB, SlotRaw = vq::SlotRaw };

  explicit VqEstimatorModule(QWidget* parent = nullptr);
  ~VqEstimatorModule() override;

  QString moduleId() const override { return QStringLiteral("vq_estimator"); }
  QString title() const override { return tr("Video Quality Estimator"); }
  QString description() const override;
  // Raw YUV -> RAW when empty, other files -> A then B (first free slot).
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;
  void closeSource() override;
  bool acceptsSource(const QString& pathOrUrl) const override;
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;

  // ---- inputs / control
  bool setInput(int slot, const vq::InputSpec& spec, QString* error = nullptr);
  vq::InputSpec input(int slot) const;
  void clearInput(int slot);
  bool canRun() const;
  void startRun();
  void cancelRun();
  bool isRunning() const { return running_; }
  bool isBusy() const { return busyCount_ > 0; }
  const vq::RunResult& result() const { return result_; }
  void setCurrentFrame(qint64 index);
  qint64 currentFrame() const { return current_; }
  void setRoi(const QRect& roi);
  QRect roi() const { return roi_; }
  void setGraphMetric(vq::Metric m);
  void setSideBySide(bool on);
  void setAutoRun(bool on);

 signals:
  void runFinished(bool ok);

 private:
  void buildWorkspace();
  void buildToolBar();
  QWidget* buildGraphicsPanel();
  QDockWidget* addDock(const QString& objectName, const QString& title, QWidget* w, Qt::DockWidgetArea area);
  void openDialog(int slot);
  void formatDialog(int slot);
  void reopenDisplay();
  void startProbe(int slot);
  void updateInfoPanel(int slot);
  void requestFrame();
  void applyDisplay(const vq::DisplayResult& r);
  void onRunBatch(const std::vector<std::vector<mats::quality::FrameMetrics>>& batch, qint64 total);
  void onRunFinished(const vq::RunResult& r, const QString& error);
  void refreshResultViews();
  void refreshChart();
  void refreshValueTrees();
  void refreshSummary();
  void refreshTabTitles();
  void updateActions();
  void updateStatus(int x, int y);
  void setBusy(bool on);
  void scheduleAutoRun();
  void navigate(qint64 index);
  vq::DisplayRequest displayRequest() const;
  vq::Metric graphMetric() const;
  int graphComponent() const;
  QString slotName(int slot) const;
  bool writeCsv(const QString& path, QString* error) const;
  bool writeJson(const QString& path, QString* error) const;
  void loadDemo();

  // inputs
  vq::InputSpec inputs_[vq::SlotCount];
  vq::EsProbeResult probes_[2];
  bool probeValid_[2] = {false, false};
  int probeGeneration_[2] = {0, 0};
  std::shared_ptr<vq::DisplaySources> display_;
  qint64 frameCount_ = 0;
  qint64 current_ = 0;
  bool loading_ = false;
  bool reloadPending_ = false;
  vq::DisplayResult shown_;
  QRect roi_;
  bool demo_ = false;

  // run
  vq::RunResult result_;
  vq::RunResult live_;
  std::shared_ptr<std::atomic<bool>> cancel_;
  std::shared_ptr<std::atomic<bool>> probeCancel_[2];
  vq::AsyncTracker async_{this};
  int displayGeneration_ = 0;
  bool running_ = false;
  bool restartPending_ = false;
  bool resultsStale_ = false;
  int busyCount_ = 0;
  unsigned metricMask_ = 0;

  // ui
  QMainWindow* workspace_ = nullptr;
  QToolBar* toolbar_ = nullptr;
  QTabWidget* leftTabs_ = nullptr;
  QTabWidget* rightTabs_ = nullptr;
  YuvImageView* views_[4] = {nullptr, nullptr, nullptr, nullptr};  // A, Diff, B, RAW
  YuvViewGroup* viewGroup_ = nullptr;
  VqStreamInfoTree* infoTree_[2] = {nullptr, nullptr};
  VqFrameChart* chart_ = nullptr;
  VqStreamInfoTree* streamValues_ = nullptr;
  VqStreamInfoTree* frameValues_ = nullptr;
  QTabWidget* valueTabs_ = nullptr;
  QTableView* table_ = nullptr;
  vq::VqFrameTableModel* tableModel_ = nullptr;
  TableWidgetBase* summary_ = nullptr;
  QLabel* summaryNote_ = nullptr;
  QComboBox* zoomCombo_ = nullptr;
  QComboBox* gridCombo_ = nullptr;
  QComboBox* diffMode_ = nullptr;
  QComboBox* diffPair_ = nullptr;
  QComboBox* diffComp_ = nullptr;
  QComboBox* diffAmp_ = nullptr;
  QComboBox* metricCombo_ = nullptr;
  QComboBox* graphComp_ = nullptr;
  QLineEdit* roiEdit_ = nullptr;
  QSpinBox* frameSpin_ = nullptr;
  QLabel* frameLabel_ = nullptr;
  QProgressBar* progress_ = nullptr;
  QLabel* statusFrame_ = nullptr;
  QLabel* statusPos_ = nullptr;
  QLabel* statusValues_ = nullptr;
  QLabel* statusDiff_ = nullptr;
  QTimer* playTimer_ = nullptr;
  QTimer* autoRunTimer_ = nullptr;
  QList<QDockWidget*> docks_;

  QAction* openA_ = nullptr;
  QAction* openB_ = nullptr;
  QAction* openRaw_ = nullptr;
  QAction* runAction_ = nullptr;
  QAction* cancelAction_ = nullptr;
  QAction* exportAction_ = nullptr;
  QAction* sideBySideAction_ = nullptr;
  QAction* roiAction_ = nullptr;
  QAction* clearRoiAction_ = nullptr;
  QAction* playAction_ = nullptr;
  QAction* autoRunAction_ = nullptr;
  QAction* barsAction_ = nullptr;
  QAction* metricActions_[vq::kMetricCount] = {};
};

}  // namespace mats::gui
