#include "modules/qc/QcModule.h"

#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMetaMethod>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QMessageBox>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "app/Application.h"
#include "app/Icons.h"
#include "app/JsonConvert.h"
#include "app/ThemeManager.h"
#include "modules/qc/QcRunner.h"
#include "widgets/JsonTreeView.h"
#include "widgets/TableWidgetBase.h"

namespace mats::gui {

namespace {
enum JobCol { JFile = 0, JProfile, JState, JProgress, JFail, JWarn, JStarted };

QColor statusColor(QcModule::CheckStatus s) {
  const ThemeManager& tm = ThemeManager::instance();
  switch (s) {
    case QcModule::CheckStatus::Pass: return tm.ok();
    case QcModule::CheckStatus::Warn: return tm.warning();
    case QcModule::CheckStatus::Fail: return tm.error();
    case QcModule::CheckStatus::Info: return tm.info();
    case QcModule::CheckStatus::Skip: break;
  }
  return tm.mutedForeground();
}

QColor jobColor(QcModule::JobState s) {
  const ThemeManager& tm = ThemeManager::instance();
  switch (s) {
    case QcModule::JobState::Passed: return tm.ok();
    case QcModule::JobState::Warning: return tm.warning();
    case QcModule::JobState::Failed:
    case QcModule::JobState::Error: return tm.error();
    case QcModule::JobState::Running: return tm.info();
    case QcModule::JobState::Queued:
    case QcModule::JobState::Cancelled: break;
  }
  return tm.mutedForeground();
}

const QStringList& mediaSuffixes() {
  static const QStringList l = {QStringLiteral("ts"), QStringLiteral("m2ts"), QStringLiteral("mxf"), QStringLiteral("mov"), QStringLiteral("mp4"),
                                QStringLiteral("m4v"), QStringLiteral("mkv"), QStringLiteral("webm"), QStringLiteral("avi"), QStringLiteral("mpg")};
  return l;
}
}  // namespace

QString QcModule::jobStateName(JobState s) {
  switch (s) {
    case JobState::Queued: return tr("queued");
    case JobState::Running: return tr("running");
    case JobState::Passed: return tr("PASSED");
    case JobState::Warning: return tr("PASSED with warnings");
    case JobState::Failed: return tr("FAILED");
    case JobState::Error: return tr("error");
    case JobState::Cancelled: return tr("cancelled");
  }
  return QString();
}

QString QcModule::checkStatusName(CheckStatus s) {
  switch (s) {
    case CheckStatus::Pass: return tr("pass");
    case CheckStatus::Warn: return tr("warning");
    case CheckStatus::Fail: return tr("FAIL");
    case CheckStatus::Skip: return tr("skipped");
    case CheckStatus::Info: return tr("info");
  }
  return QString();
}

QcModule::QcModule(QWidget* parent) : ModuleWidget(parent) {
  addFilesAction_ = makeAction(QStringLiteral("add"), tr("Add files..."), tr("Queue media files for QC"));
  addFolderAction_ = makeAction(QStringLiteral("folder"), tr("Add folder..."), tr("Queue all media files of a folder (recursive)"));
  removeAction_ = makeAction(QStringLiteral("remove"), tr("Remove job"));
  runAction_ = makeAction(QStringLiteral("run"), tr("Run queue"), tr("Run all queued jobs"));
  stopAction_ = makeAction(QStringLiteral("stop"), tr("Stop"));
  stopAction_->setEnabled(false);
  reloadAction_ = makeAction(QStringLiteral("reset"), tr("Reload profiles"));
  exportJobAction_ = makeAction(QStringLiteral("export"), tr("Export job report..."),
                                tr("Write the selected job's QC report (JSON / HTML / CSV, same format as mats-qc --report-*)"));
  pool_ = new QThreadPool(this);
  setMaxParallelJobs(qBound(1, QThread::idealThreadCount() / 4, 4));
  simTimer_ = new QTimer(this);
  simTimer_->setInterval(40);
  connect(simTimer_, &QTimer::timeout, this, &QcModule::simulateStep);
  buildUi();
  connect(addFilesAction_, &QAction::triggered, this, [this]() {
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Add files to the QC queue"), QString(),
                                                            tr("Media files (*.ts *.m2ts *.mxf *.mov *.mp4 *.m4v *.mkv *.webm *.avi *.mpg);;All files (*)"));
    for (const QString& f : files) addJob(f);
  });
  connect(addFolderAction_, &QAction::triggered, this, [this]() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Add folder to the QC queue"));
    if (dir.isEmpty()) return;
    QDirIterator it(dir, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString f = it.next();
      if (mediaSuffixes().contains(QFileInfo(f).suffix().toLower())) addJob(f);
    }
  });
  connect(removeAction_, &QAction::triggered, this, [this]() { removeJob(selectedJob()); });
  connect(runAction_, &QAction::triggered, this, &QcModule::onRun);
  connect(stopAction_, &QAction::triggered, this, &QcModule::onStop);
  connect(reloadAction_, &QAction::triggered, this, [this]() { loadProfiles(Application::profilesDirectory()); });
  connect(exportJobAction_, &QAction::triggered, this, [this]() {
    const int job = selectedJob();
    if (job < 0 || jobs_[job].qcReport.isNull()) {
      QMessageBox::information(this, tr("Export job report"), tr("Select a finished job first."));
      return;
    }
    const QString base = QFileInfo(jobs_[job].file).completeBaseName() + QStringLiteral(".qc");
    QString filter;
    const QString path = QFileDialog::getSaveFileName(this, tr("Export QC report"), base + QStringLiteral(".html"),
                                                      tr("HTML report (*.html);;JSON report (*.json);;CSV report (*.csv)"), &filter);
    if (path.isEmpty()) return;
    QString err;
    if (!exportJobReport(job, path, &err)) QMessageBox::warning(this, tr("Export job report"), err);
  });
  loadProfiles(Application::profilesDirectory());
}

QcModule::~QcModule() {
  for (const Job& j : jobs_)
    if (j.cancel) j.cancel->store(true);
  pool_->waitForDone();
}

void QcModule::setMaxParallelJobs(int n) {
  maxParallel_ = qBound(1, n, 16);
  pool_->setMaxThreadCount(maxParallel_);
}

void QcModule::waitForJobs() { pool_->waitForDone(); }

QString QcModule::description() const { return tr("File-based automated QC against JSON delivery profiles with batch queue and reports."); }

void QcModule::buildUi() {
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  auto* top = new QHBoxLayout();
  top->addWidget(new QLabel(tr("Profile:"), this));
  profileCombo_ = new QComboBox(this);
  profileCombo_->setMinimumWidth(280);
  top->addWidget(profileCombo_);
  profileDesc_ = new QLabel(this);
  profileDesc_->setObjectName(QStringLiteral("placeholderNote"));
  profileDesc_->setWordWrap(true);
  top->addWidget(profileDesc_, 1);
  layout->addLayout(top);
  connect(profileCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { showProfile(); });

  auto* split = new QSplitter(Qt::Vertical, this);
  auto* jobsBox = new QWidget(split);
  auto* jv = new QVBoxLayout(jobsBox);
  jv->setContentsMargins(0, 0, 0, 0);
  auto* jobBar = new QHBoxLayout();
  jobBar->addWidget(sectionTitle(tr("Job queue"), jobsBox));
  summary_ = new QLabel(jobsBox);
  summary_->setObjectName(QStringLiteral("statusLabel"));
  jobBar->addWidget(summary_, 1);
  for (QAction* a : {addFilesAction_, addFolderAction_, runAction_, stopAction_, exportJobAction_}) {
    auto* b = new QPushButton(a->icon(), a->text(), jobsBox);
    connect(b, &QPushButton::clicked, a, &QAction::trigger);
    connect(a, &QAction::changed, b, [a, b]() { b->setEnabled(a->isEnabled()); });
    b->setEnabled(a->isEnabled());
    jobBar->addWidget(b);
  }
  jv->addLayout(jobBar);
  jobTable_ = new TableWidgetBase({tr("File"), tr("Profile"), tr("Result"), tr("Progress"), tr("Failed"), tr("Warnings"), tr("Started")}, jobsBox);
  jobTable_->setSortingEnabled(false);
  jobTable_->setSelectionMode(QAbstractItemView::SingleSelection);
  jobTable_->horizontalHeader()->setSectionResizeMode(JFile, QHeaderView::Stretch);
  jobTable_->horizontalHeader()->setStretchLastSection(false);
  connect(jobTable_, &QTableWidget::itemSelectionChanged, this, [this]() { showResults(selectedJob()); });
  jv->addWidget(jobTable_, 1);
  split->addWidget(jobsBox);

  auto* tabs = new QTabWidget(split);
  results_ = new QTreeWidget(tabs);
  results_->setHeaderLabels({tr("Check"), tr("Status"), tr("Measured"), tr("Expected"), tr("Time"), tr("Message")});
  results_->setAlternatingRowColors(true);
  results_->setUniformRowHeights(true);
  results_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  connect(results_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* cur, QTreeWidgetItem*) {
    if (!cur) return;
    mats::Json j = mats::Json::object();
    for (int c = 0; c < results_->columnCount(); ++c)
      j.set(results_->headerItem()->text(c).toStdString(), cur->text(c).toStdString());
    showSelection(j);
  });
  tabs->addTab(results_, Icons::icon(QStringLiteral("qc")), tr("Results"));
  profileView_ = new JsonTreeView(tabs);
  profileView_->setAutoExpandDepth(1);
  tabs->addTab(profileView_, tr("Profile definition"));
  split->addWidget(tabs);
  split->setStretchFactor(0, 2);
  split->setStretchFactor(1, 3);
  layout->addWidget(split, 1);
}

// ---------------------------------------------------------------------------------------------- profiles

int QcModule::loadProfiles(const QString& directory) {
  const QString previous = currentProfileName();
  profiles_.clear();
  if (!directory.isEmpty()) {
    const QFileInfoList files = QDir(directory).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QFileInfo& fi : files) {
      Profile p;
      std::string err;
      if (!mats::Json::parseFile(fi.absoluteFilePath().toStdString(), &p.json, &err) || !p.json.isObject()) continue;
      p.path = fi.absoluteFilePath();
      p.name = QString::fromStdString(p.json.get("name", fi.completeBaseName().toStdString()));
      p.description = QString::fromStdString(p.json.get("description", ""));
      profiles_.append(p);
    }
  }
  profileCombo_->blockSignals(true);
  profileCombo_->clear();
  for (const Profile& p : profiles_) profileCombo_->addItem(Icons::icon(QStringLiteral("qc")), p.name, p.path);
  if (profiles_.isEmpty()) profileCombo_->addItem(tr("(no profiles found - set Preferences > Paths > QC profiles)"));
  const int idx = profileCombo_->findText(previous);
  profileCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
  profileCombo_->blockSignals(false);
  showProfile();
  return profiles_.size();
}

QString QcModule::currentProfileName() const {
  const int i = profileCombo_ ? profileCombo_->currentIndex() : -1;
  return i >= 0 && i < profiles_.size() ? profiles_[i].name : QString();
}

QString QcModule::currentProfilePath() const {
  const int i = profileCombo_ ? profileCombo_->currentIndex() : -1;
  return i >= 0 && i < profiles_.size() ? profiles_[i].path : QString();
}

void QcModule::showProfile() {
  const int i = profileCombo_->currentIndex();
  if (i < 0 || i >= profiles_.size()) {
    profileDesc_->setText(tr("No QC profile loaded."));
    profileView_->clear();
    return;
  }
  profileDesc_->setText(profiles_[i].description);
  profileDesc_->setToolTip(profiles_[i].path);
  profileView_->setJson(profiles_[i].json);
}

// ---------------------------------------------------------------------------------------------- jobs

bool QcModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  jobTable_->selectRow(addJob(currentSource()));
  return true;
}

int QcModule::addJob(const QString& file, const QString& profileName) {
  Job j;
  j.key = nextKey_++;
  j.cancel = std::make_shared<std::atomic<bool>>(false);
  j.file = file;
  j.profile = profileName.isEmpty() ? currentProfileName() : profileName;
  jobs_.append(j);
  const int idx = int(jobs_.size()) - 1;
  jobTable_->appendRow({QFileInfo(file).fileName().isEmpty() ? file : QFileInfo(file).fileName(), j.profile, QString(), QString(), QString(),
                        QString(), QString()},
                       {JProgress, JFail, JWarn});
  if (QTableWidgetItem* it = jobTable_->item(idx, JFile)) it->setToolTip(file);
  refreshJobRow(idx);
  return idx;
}

void QcModule::removeJob(int job) {
  if (job < 0 || job >= jobs_.size() || job == runningJob_ || runningKeys_.contains(jobs_[job].key)) return;
  jobs_.removeAt(job);
  jobTable_->removeRow(job);
  if (runningJob_ > job) --runningJob_;
  showResults(selectedJob());
  refreshJobRow(-1);
}

void QcModule::clearJobs() {
  if (isRunning()) onStop();
  jobs_.clear();
  jobTable_->removeAllRows();
  results_->clear();
  refreshJobRow(-1);
}

int QcModule::selectedJob() const {
  const int r = jobTable_->currentRow();
  return r >= 0 && r < jobs_.size() ? r : -1;
}

void QcModule::refreshJobRow(int job) {
  if (job >= 0 && job < jobs_.size()) {
    const Job& j = jobs_[job];
    int fails = 0, warns = 0;
    for (const CheckResult& r : j.results) {
      if (r.status == CheckStatus::Fail) ++fails;
      if (r.status == CheckStatus::Warn) ++warns;
    }
    jobTable_->setCellText(job, JState, jobStateName(j.state));
    jobTable_->setCellText(job, JProgress, QStringLiteral("%1 %").arg(j.progress));
    jobTable_->setCellText(job, JFail, j.results.isEmpty() ? QString() : QString::number(fails));
    jobTable_->setCellText(job, JWarn, j.results.isEmpty() ? QString() : QString::number(warns));
    jobTable_->setCellText(job, JStarted, j.started);
    if (QTableWidgetItem* it = jobTable_->item(job, JState)) it->setForeground(jobColor(j.state));
  }
  int passed = 0, failed = 0, queued = 0;
  for (const Job& j : jobs_) {
    if (j.state == JobState::Passed || j.state == JobState::Warning) ++passed;
    if (j.state == JobState::Failed || j.state == JobState::Error) ++failed;
    if (j.state == JobState::Queued) ++queued;
  }
  summary_->setText(tr("%1 job(s): %2 passed, %3 failed, %4 queued").arg(jobs_.size()).arg(passed).arg(failed).arg(queued));
}

void QcModule::setJobState(int job, JobState state) {
  if (job < 0 || job >= jobs_.size()) return;
  Job& j = jobs_[job];
  j.state = state;
  const QString now = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  if (state == JobState::Running) j.started = now;
  if (state != JobState::Running && state != JobState::Queued) j.finished = now;
  refreshJobRow(job);
}

void QcModule::setJobProgress(int job, int percent) {
  if (job < 0 || job >= jobs_.size()) return;
  jobs_[job].progress = qBound(0, percent, 100);
  refreshJobRow(job);
}

void QcModule::setJobResults(int job, const QVector<CheckResult>& results) {
  if (job < 0 || job >= jobs_.size()) return;
  Job& j = jobs_[job];
  j.results = results;
  bool fail = false, warn = false;
  for (const CheckResult& r : results) {
    fail = fail || r.status == CheckStatus::Fail;
    warn = warn || r.status == CheckStatus::Warn;
  }
  j.progress = 100;
  setJobState(job, fail ? JobState::Failed : (warn ? JobState::Warning : JobState::Passed));
  mats::Event e;
  e.wallTimeNs = qint64(QDateTime::currentMSecsSinceEpoch()) * 1000000;
  e.source = j.file.toStdString();
  e.category = "QC";
  e.code = fail ? "qc_failed" : (warn ? "qc_warning" : "qc_passed");
  e.severity = fail ? mats::Severity::Error : (warn ? mats::Severity::Warning : mats::Severity::Info);
  e.message = tr("QC %1: %2 (profile %3)").arg(jobStateName(j.state), QFileInfo(j.file).fileName(), j.profile).toStdString();
  Q_EMIT eventEmitted(e);
  if (job == selectedJob()) showResults(job);
}

void QcModule::showResults(int job) {
  results_->clear();
  if (job < 0 || job >= jobs_.size()) return;
  const Job& j = jobs_[job];
  QHash<QString, QTreeWidgetItem*> sections;
  QHash<QString, int> worst;  // section -> worst status rank
  auto rank = [](CheckStatus s) { return s == CheckStatus::Fail ? 3 : (s == CheckStatus::Warn ? 2 : (s == CheckStatus::Pass ? 1 : 0)); };
  for (const CheckResult& r : j.results) {
    QTreeWidgetItem* sec = sections.value(r.section);
    if (!sec) {
      sec = new QTreeWidgetItem(results_, {r.section});
      QFont f = sec->font(0);
      f.setBold(true);
      sec->setFont(0, f);
      sections.insert(r.section, sec);
      worst.insert(r.section, 0);
    }
    auto* it = new QTreeWidgetItem(sec, {r.check, checkStatusName(r.status), r.measured, r.expected,
                                         r.timeSec >= 0 ? QStringLiteral("%1 s").arg(r.timeSec, 0, 'f', 2) : QString(), r.message});
    it->setForeground(1, statusColor(r.status));
    it->setIcon(1, Icons::icon(QStringLiteral("info"), statusColor(r.status)));
    worst[r.section] = qMax(worst.value(r.section), rank(r.status));
  }
  for (auto it = sections.begin(); it != sections.end(); ++it) {
    const int w = worst.value(it.key());
    const CheckStatus s = w == 3 ? CheckStatus::Fail : (w == 2 ? CheckStatus::Warn : (w == 1 ? CheckStatus::Pass : CheckStatus::Skip));
    it.value()->setText(1, checkStatusName(s));
    it.value()->setForeground(1, statusColor(s));
  }
  results_->expandAll();
  if (j.results.isEmpty()) new QTreeWidgetItem(results_, {tr("(no results yet: %1)").arg(jobStateName(j.state))});
}

QList<QAction*> QcModule::toolbarActions() const {
  return {addFilesAction_, addFolderAction_, removeAction_, runAction_, stopAction_, reloadAction_, exportJobAction_};
}

QJsonObject QcModule::saveState() const {
  QJsonObject o;
  o.insert(QStringLiteral("profile"), currentProfileName());
  QJsonArray files;
  for (const Job& j : jobs_)
    if (j.state == JobState::Queued) files.append(j.file);
  o.insert(QStringLiteral("queued"), files);
  return o;
}

void QcModule::restoreState(const QJsonObject& o) {
  const int idx = profileCombo_->findText(o.value(QStringLiteral("profile")).toString());
  if (idx >= 0) profileCombo_->setCurrentIndex(idx);
  for (const QJsonValue& v : o.value(QStringLiteral("queued")).toArray())
    if (QFileInfo::exists(v.toString())) addJob(v.toString());
}

// ---------------------------------------------------------------------------------------------- reports

QString QcModule::reportFileFilter() const { return tr("JSON report (*.json);;HTML report (*.html);;Job list CSV (*.csv)"); }

mats::Json QcModule::jobJson(int job) const {
  const Job& j = jobs_[job];
  mats::Json o = mats::Json::object();
  o.set("file", j.file.toStdString());
  o.set("profile", j.profile.toStdString());
  o.set("result", jobStateName(j.state).toStdString());
  o.set("started", j.started.toStdString());
  o.set("finished", j.finished.toStdString());
  mats::Json checks = mats::Json::array();
  for (const CheckResult& r : j.results) {
    mats::Json c = mats::Json::object();
    c.set("section", r.section.toStdString());
    c.set("check", r.check.toStdString());
    c.set("status", checkStatusName(r.status).toStdString());
    c.set("measured", r.measured.toStdString());
    c.set("expected", r.expected.toStdString());
    if (!r.message.isEmpty()) c.set("message", r.message.toStdString());
    if (r.timeSec >= 0) c.set("time_s", r.timeSec);
    checks.push_back(c);
  }
  o.set("checks", checks);
  if (!j.error.isEmpty()) o.set("error", j.error.toStdString());
  if (!j.qcReport.isNull()) o.set("qc_report", j.qcReport);
  return o;
}

bool QcModule::writeHtml(const QString& path, QString* error) const {
  QString h;
  h += QStringLiteral("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>MATS QC report</title><style>"
                      "body{font-family:sans-serif;margin:24px;color:#1f2937}table{border-collapse:collapse;margin-bottom:24px;width:100%}"
                      "td,th{border:1px solid #d1d5db;padding:4px 8px;text-align:left;font-size:13px}th{background:#f3f4f6}"
                      ".pass{color:#059669}.warning{color:#b45309}.FAIL{color:#dc2626;font-weight:bold}</style></head><body>");
  h += QStringLiteral("<h1>MediaAnalyzeTool QC report</h1><p>Generated %1</p>")
           .arg(QDateTime::currentDateTime().toString(Qt::ISODate).toHtmlEscaped());
  for (int i = 0; i < jobs_.size(); ++i) {
    const Job& j = jobs_[i];
    h += QStringLiteral("<h2>%1</h2><p>Profile: %2 &mdash; Result: <b>%3</b></p>")
             .arg(j.file.toHtmlEscaped(), j.profile.toHtmlEscaped(), jobStateName(j.state).toHtmlEscaped());
    h += QStringLiteral("<table><tr><th>Section</th><th>Check</th><th>Status</th><th>Measured</th><th>Expected</th><th>Message</th></tr>");
    for (const CheckResult& r : j.results) {
      const QString st = checkStatusName(r.status);
      h += QStringLiteral("<tr><td>%1</td><td>%2</td><td class=\"%3\">%3</td><td>%4</td><td>%5</td><td>%6</td></tr>")
               .arg(r.section.toHtmlEscaped(), r.check.toHtmlEscaped(), st.toHtmlEscaped(), r.measured.toHtmlEscaped(),
                    r.expected.toHtmlEscaped(), r.message.toHtmlEscaped());
    }
    h += QStringLiteral("</table>");
  }
  h += QStringLiteral("</body></html>");
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(h.toUtf8());
  return true;
}

bool QcModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return jobTable_->exportCsv(path, error);
  if (path.endsWith(QLatin1String(".html"), Qt::CaseInsensitive) || path.endsWith(QLatin1String(".htm"), Qt::CaseInsensitive))
    return writeHtml(path, error);
  mats::Json root = mats::Json::object();
  root.set("module", moduleId().toStdString());
  root.set("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
  mats::Json jobs = mats::Json::array();
  for (int i = 0; i < jobs_.size(); ++i) jobs.push_back(jobJson(i));
  root.set("jobs", jobs);
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(QByteArray::fromStdString(root.dump(2)));
  return true;
}

// ---------------------------------------------------------------------------------------------- run

void QcModule::onRun() {
  if (isRunning()) return;
  runAll_ = true;
  runNext();
}

int QcModule::indexOfKey(int key) const {
  for (int i = 0; i < jobs_.size(); ++i)
    if (jobs_[i].key == key) return i;
  return -1;
}

void QcModule::finishQueueIfIdle() {
  if (isRunning()) return;
  runAll_ = false;
  runAction_->setEnabled(true);
  stopAction_->setEnabled(false);
  Q_EMIT busyChanged(false);
  Q_EMIT statusMessage(tr("QC: queue finished"));
}

void QcModule::runNext() {
  if (!qc::qcEngineAvailable()) {
    // Built without mats_qc / mats_media: labelled simulation, one job at a time.
    if (runningJob_ >= 0) return;
    int next = -1;
    for (int i = 0; i < jobs_.size() && next < 0; ++i)
      if (jobs_[i].state == JobState::Queued) next = i;
    if (next < 0) {
      finishQueueIfIdle();
      return;
    }
    runningJob_ = next;
    runAction_->setEnabled(false);
    stopAction_->setEnabled(true);
    Q_EMIT busyChanged(true);
    setJobState(next, JobState::Running);
    setJobProgress(next, 0);
    Q_EMIT statusMessage(tr("QC: SIMULATION - built without mats_qc / mats_media"));
    simTimer_->start();
    return;
  }
  bool started = false;
  while (runningKeys_.size() < maxParallel_) {
    int next = -1;
    for (int i = 0; i < jobs_.size() && next < 0; ++i)
      if (jobs_[i].state == JobState::Queued) next = i;
    if (next < 0) break;
    startJob(next);
    started = true;
  }
  if (started || isRunning()) {
    runAction_->setEnabled(false);
    stopAction_->setEnabled(true);
    Q_EMIT busyChanged(true);
  } else {
    finishQueueIfIdle();
  }
}

void QcModule::startJob(int job) {
  Job& j = jobs_[job];
  QString profilePath;
  for (const Profile& p : profiles_)
    if (p.name == j.profile) profilePath = p.path;
  j.cancel->store(false);
  j.error.clear();
  runningKeys_.insert(j.key);
  setJobState(job, JobState::Running);
  setJobProgress(job, 0);
  Q_EMIT runRequested(job, j.file, profilePath);
  const int key = j.key;
  const QString file = j.file;
  std::shared_ptr<std::atomic<bool>> cancel = j.cancel;
  pool_->start([this, key, file, profilePath, cancel]() {
    auto progress = [this, key](int pct) {
      QMetaObject::invokeMethod(this, [this, key, pct]() {
        const int i = indexOfKey(key);
        if (i >= 0 && runningKeys_.contains(key)) setJobProgress(i, pct);
      }, Qt::QueuedConnection);
    };
    const qc::QcRunResult r = qc::runQcJob(file, profilePath, cancel.get(), progress);
    QMetaObject::invokeMethod(this, [this, key, r]() { onJobFinished(key, r); }, Qt::QueuedConnection);
  });
}

void QcModule::onJobFinished(int key, const qc::QcRunResult& r) {
  const bool wasRunning = runningKeys_.remove(key);
  const int i = indexOfKey(key);
  if (i >= 0 && wasRunning) {
    Job& j = jobs_[i];
    j.error = r.error;
    if (r.ok && !r.cancelled) {
      j.qcReport = r.reportJson;
      j.reportHtml = r.reportHtml;
      j.reportCsv = r.reportCsv;
      setJobResults(i, r.results);
    } else if (r.cancelled) {
      setJobState(i, JobState::Cancelled);
    } else {
      CheckResult c;
      c.section = QStringLiteral("Input");
      c.check = QStringLiteral("open");
      c.status = CheckStatus::Fail;
      c.message = r.error;
      j.results = {c};
      setJobState(i, JobState::Error);
      emitEvent(mats::Severity::Error, QStringLiteral("QC"), QStringLiteral("qc_error"),
                tr("QC error: %1: %2").arg(QFileInfo(j.file).fileName(), r.error));
      if (i == selectedJob()) showResults(i);
    }
  }
  if (i >= 0 && selectedJob() < 0) jobTable_->selectRow(i);
  if (runAll_)
    runNext();
  else
    finishQueueIfIdle();
}

void QcModule::onStop() {
  simTimer_->stop();
  if (runningJob_ >= 0) {
    Q_EMIT cancelRequested(runningJob_);
    setJobState(runningJob_, JobState::Cancelled);
  }
  for (int key : runningKeys_) {
    const int i = indexOfKey(key);
    if (i < 0) continue;
    jobs_[i].cancel->store(true);
    Q_EMIT cancelRequested(i);
    setJobState(i, JobState::Cancelled);
  }
  runningKeys_.clear();  // results of cancelled jobs are ignored
  runningJob_ = -1;
  runAll_ = false;
  finishQueueIfIdle();
}

bool QcModule::exportJobReport(int job, const QString& path, QString* error) const {
  if (job < 0 || job >= jobs_.size() || jobs_[job].qcReport.isNull()) {
    if (error) *error = tr("no QC report for this job");
    return false;
  }
  const Job& j = jobs_[job];
  QByteArray bytes;
  if (path.endsWith(QLatin1String(".json"), Qt::CaseInsensitive))
    bytes = QByteArray::fromStdString(j.qcReport.dump(2));
  else if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive))
    bytes = j.reportCsv.toUtf8();
  else
    bytes = j.reportHtml.toUtf8();
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(bytes);
  return true;
}

void QcModule::simulateStep() {
  if (runningJob_ < 0 || runningJob_ >= jobs_.size()) {
    simTimer_->stop();
    return;
  }
  const int p = jobs_[runningJob_].progress + 4;
  if (p < 100) {
    setJobProgress(runningJob_, p);
    return;
  }
  simTimer_->stop();
  QVector<CheckResult> res = simulatedResults(runningJob_);
  for (CheckResult& r : res) r.message = r.message.isEmpty() ? tr("SIMULATION") : tr("SIMULATION: %1").arg(r.message);
  setJobResults(runningJob_, res);
  runningJob_ = -1;
  if (runAll_)
    runNext();
  else
    finishQueueIfIdle();
}

QVector<QcModule::CheckResult> QcModule::simulatedResults(int job) const {
  QVector<CheckResult> r;
  auto add = [&r](const QString& sec, const QString& chk, CheckStatus st, const QString& m, const QString& e, const QString& msg = QString(),
                  double t = -1) {
    CheckResult c;
    c.section = sec;
    c.check = chk;
    c.status = st;
    c.measured = m;
    c.expected = e;
    c.message = msg;
    c.timeSec = t;
    r.append(c);
  };
  const int v = job % 3;
  add(QStringLiteral("Container"), QStringLiteral("format"), CheckStatus::Pass, QStringLiteral("mpegts"), QStringLiteral("mpegts, mxf, mov, mp4"));
  add(QStringLiteral("Container"), QStringLiteral("duration"), CheckStatus::Pass, QStringLiteral("00:29:58.120"), QStringLiteral(">= 1 s"));
  add(QStringLiteral("Video"), QStringLiteral("codec"), CheckStatus::Pass, QStringLiteral("h264 High@4.1"), QStringLiteral("h264, hevc"));
  add(QStringLiteral("Video"), QStringLiteral("resolution"), CheckStatus::Pass, QStringLiteral("1920x1080"), QStringLiteral("1920x1080, 1280x720"));
  add(QStringLiteral("Video"), QStringLiteral("frame_rate"), v == 2 ? CheckStatus::Fail : CheckStatus::Pass,
      v == 2 ? QStringLiteral("29.97") : QStringLiteral("25"), QStringLiteral("25, 50"));
  add(QStringLiteral("Video"), QStringLiteral("bitrate"), CheckStatus::Pass, QStringLiteral("12.4 Mbit/s"), QStringLiteral("2..80 Mbit/s"));
  add(QStringLiteral("Video"), QStringLiteral("gop_size"), CheckStatus::Pass, QStringLiteral("50"), QStringLiteral("<= 250"));
  add(QStringLiteral("Audio"), QStringLiteral("codec"), CheckStatus::Pass, QStringLiteral("aac LC"), QStringLiteral("aac, ac3, eac3"));
  add(QStringLiteral("Audio"), QStringLiteral("channels"), CheckStatus::Pass, QStringLiteral("2"), QStringLiteral("2, 6"));
  add(QStringLiteral("Loudness"), QStringLiteral("integrated_loudness"), v == 1 ? CheckStatus::Warn : CheckStatus::Pass,
      v == 1 ? QStringLiteral("-21.6 LUFS") : QStringLiteral("-23.1 LUFS"), QStringLiteral("-23 +/- 1 LU"),
      v == 1 ? tr("1.4 LU above target") : QString());
  add(QStringLiteral("Loudness"), QStringLiteral("true_peak"), CheckStatus::Pass, QStringLiteral("-1.8 dBTP"), QStringLiteral("<= -1 dBTP"));
  add(QStringLiteral("Loudness"), QStringLiteral("loudness_range"), CheckStatus::Info, QStringLiteral("7.9 LU"), QString());
  add(QStringLiteral("Detectors"), QStringLiteral("black"), v == 2 ? CheckStatus::Fail : CheckStatus::Pass,
      v == 2 ? QStringLiteral("3.2 s") : QStringLiteral("0.4 s (start)"), QStringLiteral("<= 2 s"),
      v == 2 ? tr("black segment 612.40 s - 615.60 s") : QString(), v == 2 ? 612.4 : -1);
  add(QStringLiteral("Detectors"), QStringLiteral("freeze"), CheckStatus::Pass, QStringLiteral("0 s"), QStringLiteral("<= 2 s"));
  add(QStringLiteral("Detectors"), QStringLiteral("silence"), v == 1 ? CheckStatus::Warn : CheckStatus::Pass,
      v == 1 ? QStringLiteral("1.6 s") : QStringLiteral("0 s"), QStringLiteral("<= 2 s"), v == 1 ? tr("silence near the end") : QString(),
      v == 1 ? 1795.2 : -1);
  add(QStringLiteral("Detectors"), QStringLiteral("video_levels"), CheckStatus::Pass, QStringLiteral("0.2 % illegal"), QStringLiteral("<= 1 %"));
  add(QStringLiteral("Timing"), QStringLiteral("av_sync"), CheckStatus::Pass, QStringLiteral("12 ms"), QStringLiteral("<= 40 ms"));
  add(QStringLiteral("Timing"), QStringLiteral("letterbox"), CheckStatus::Skip, QString(), QString(), tr("not required by profile"));
  return r;
}

// ---------------------------------------------------------------------------------------------- selftest

void QcModule::selfTest() {
  clearJobs();
  if (profiles_.isEmpty()) loadProfiles(Application::profilesDirectory());
  const QStringList files = {QStringLiteral("/media/deliveries/EP101_final_1080p25.ts"), QStringLiteral("/media/deliveries/EP102_final_1080p25.mxf"),
                             QStringLiteral("/media/deliveries/promo_spot_30s.mov"), QStringLiteral("/media/deliveries/EP103_final_1080p25.mp4"),
                             QStringLiteral("/media/deliveries/trailer_uhd.mp4")};
  for (const QString& f : files) addJob(f);
  for (int i = 0; i < 3; ++i) {
    setJobState(i, JobState::Running);
    QVector<CheckResult> res = simulatedResults(i);
    for (CheckResult& r : res)
      if (r.message.isEmpty()) r.message = tr("dummy");
    setJobResults(i, res);
  }
  setJobState(3, JobState::Running);
  setJobProgress(3, 42);
  jobs_[3].state = JobState::Queued;  // displayed as running snapshot, stays queued for a real run
  refreshJobRow(3);
  jobTable_->setCellText(3, JState, tr("running (dummy 42 %)"));
  jobTable_->selectRow(2);
  Q_EMIT statusMessage(tr("QC: selftest data loaded (%1 profiles)").arg(profiles_.size()));
}

}  // namespace mats::gui
