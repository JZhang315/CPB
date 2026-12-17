// Automated QC: job queue of media files checked against a delivery profile (profiles/*.json, see
// docs/QC_PROFILE_SCHEMA.md), per-job results tree (section > check with status / measured / expected) and report export.
//
// Run executes the queued jobs on a worker pool (QThreadPool, up to maxParallelJobs() at once) with mats::qc::QcEngine
// exactly like the mats-qc CLI (see qc/QcRunner.h): progress, cancel, results tree (profile checks + detector segments),
// per-job reports written by QcReport (JSON/HTML/CSV). The labelled simulation is only used when the GUI is built without
// mats_qc / mats_media.
#pragma once
#include <QSet>
#include <QVector>
#include <atomic>
#include <memory>

#include "app/ModuleWidget.h"
#include "mats/core/Json.h"

class QComboBox;
class QLabel;
class QThreadPool;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace mats::gui {

class JsonTreeView;
class TableWidgetBase;
namespace qc {
struct QcRunResult;
}

class QcModule : public ModuleWidget {
  Q_OBJECT
 public:
  enum class JobState { Queued, Running, Passed, Warning, Failed, Error, Cancelled };
  enum class CheckStatus { Pass, Warn, Fail, Skip, Info };
  struct CheckResult {
    QString section;   // "Container", "Video", "Audio", "Loudness", "Detectors", "Timing"
    QString check;     // "codec", "frame_rate", "integrated_loudness", "black_segments" ...
    CheckStatus status = CheckStatus::Pass;
    QString measured, expected, message;
    double timeSec = -1;  // position in the file for detector findings
  };
  struct Profile {
    QString name, description, path;
    mats::Json json;
  };
  static QString jobStateName(JobState s);
  static QString checkStatusName(CheckStatus s);

  explicit QcModule(QWidget* parent = nullptr);
  ~QcModule() override;

  QString moduleId() const override { return QStringLiteral("qc"); }
  QString title() const override { return tr("Automated QC"); }
  QString description() const override;
  bool openSource(const QString& pathOrUrl, QString* error = nullptr) override;  // queues a job
  QList<QAction*> toolbarActions() const override;
  QJsonObject saveState() const override;
  void restoreState(const QJsonObject& state) override;
  QString reportFileFilter() const override;
  bool exportReport(const QString& path, QString* error = nullptr) override;
  void selfTest() override;

  // ---- profiles ----
  int loadProfiles(const QString& directory);  // returns the number of valid profiles
  QVector<Profile> profiles() const { return profiles_; }
  QString currentProfileName() const;
  QString currentProfilePath() const;

  // ---- jobs (data entry points for the QC engine) ----
  int addJob(const QString& file, const QString& profileName = QString());
  void removeJob(int job);
  void clearJobs();
  int jobCount() const { return jobs_.size(); }
  void setJobState(int job, JobState state);
  void setJobProgress(int job, int percent);
  void setJobResults(int job, const QVector<CheckResult>& results);  // also derives the job state
  void runQueue() { onRun(); }  // runs every queued job (same as the Run queue action)
  bool isRunning() const { return runningJob_ >= 0 || !runningKeys_.isEmpty(); }
  int maxParallelJobs() const { return maxParallel_; }
  void setMaxParallelJobs(int n);
  // Writes the library report (QcReport, identical to mats-qc --report-json/html/csv) of one finished job.
  bool exportJobReport(int job, const QString& path, QString* error = nullptr) const;
  // Blocks until all running jobs ended (tests / selftest-live).
  void waitForJobs();

 signals:
  void runRequested(int job, const QString& file, const QString& profilePath);
  void cancelRequested(int job);

 private:
  struct Job {
    int key = 0;  // stable identity (indices shift when jobs are removed)
    std::shared_ptr<std::atomic<bool>> cancel;
    mats::Json qcReport;  // QcReport::toJson() of the last run
    QString reportHtml, reportCsv, error;
    QString file, profile;
    JobState state = JobState::Queued;
    int progress = 0;
    QVector<CheckResult> results;
    QString started, finished;
  };
  void buildUi();
  void refreshJobRow(int job);
  void showResults(int job);
  void showProfile();
  void runNext();
  void onRun();
  void onStop();
  void simulateStep();
  void startJob(int job);
  void onJobFinished(int key, const qc::QcRunResult& result);
  int indexOfKey(int key) const;
  void finishQueueIfIdle();
  QVector<CheckResult> simulatedResults(int job) const;
  int selectedJob() const;
  mats::Json jobJson(int job) const;
  bool writeHtml(const QString& path, QString* error) const;

  QVector<Profile> profiles_;
  QVector<Job> jobs_;
  int runningJob_ = -1;
  bool runAll_ = false;
  QTimer* simTimer_ = nullptr;
  QThreadPool* pool_ = nullptr;
  QSet<int> runningKeys_;
  int nextKey_ = 1;
  int maxParallel_ = 2;
  QAction* exportJobAction_ = nullptr;

  QComboBox* profileCombo_ = nullptr;
  QLabel* profileDesc_ = nullptr;
  QLabel* summary_ = nullptr;
  TableWidgetBase* jobTable_ = nullptr;
  QTreeWidget* results_ = nullptr;
  JsonTreeView* profileView_ = nullptr;

  QAction* addFilesAction_ = nullptr;
  QAction* addFolderAction_ = nullptr;
  QAction* removeAction_ = nullptr;
  QAction* runAction_ = nullptr;
  QAction* stopAction_ = nullptr;
  QAction* reloadAction_ = nullptr;
};

}  // namespace mats::gui
