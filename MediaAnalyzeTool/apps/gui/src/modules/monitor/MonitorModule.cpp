#include "modules/monitor/MonitorModule.h"

#include <QAction>
#include <QDateTime>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QLabel>
#include <QMetaMethod>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "app/Icons.h"
#include "modules/monitor/MonitorRuntime.h"
#include "modules/monitor/model/MonitorDemo.h"
#include "modules/monitor/model/MonitorModel.h"
#include "modules/monitor/pages/DashboardPage.h"
#include "widgets/TableWidgetBase.h"

namespace mats::gui {

using namespace monitor;

MonitorModule::MonitorModule(QWidget* parent) : ModuleWidget(parent) {
  model_ = new MonitorModel(this);
  runtime_ = new MonitorRuntime(model_, this);
  simTimer_ = new QTimer(this);
  simTimer_->setInterval(1000);
  connect(simTimer_, &QTimer::timeout, this, &MonitorModule::simulateTick);
  buildUi();
  connect(model_, &MonitorModel::alarmAdded, this, [this](const AlarmRecord& a) {
    mats::Event e;
    e.wallTimeNs = a.start.toMSecsSinceEpoch() * 1000000;
    const InputStatus* in = model_->input(a.inputId);
    e.source = (in ? in->title() : a.inputId).toStdString();
    e.category = categoryName(a.category).toStdString();
    e.code = a.alarm.toStdString();
    e.severity = a.severity;
    e.pid = a.pid;
    e.message = QStringLiteral("%1: %2 (%3)").arg(a.service, a.alarm, a.details).toStdString();
    Q_EMIT eventEmitted(e);
    updateHeader();
  });
  connect(model_, &MonitorModel::alarmUpdated, this, [this](qint64) { updateHeader(); });
  connect(model_, &MonitorModel::inputsChanged, this, &MonitorModule::updateHeader);
  connect(runtime_, &MonitorRuntime::statusMessage, this, &MonitorModule::statusMessage);
  updateHeader();
}

QString MonitorModule::description() const {
  return tr("24/7 DVB monitoring: input dashboard, alarm log, thumbnails, NR video quality, loudness, ETR 290, SNMP and web dashboard.");
}

void MonitorModule::buildUi() {
  startAction_ = makeAction(QStringLiteral("run"), tr("Start monitoring"));
  stopAction_ = makeAction(QStringLiteral("stop"), tr("Stop monitoring"));
  stopAction_->setEnabled(false);
  addAction_ = makeAction(QStringLiteral("add"), tr("Add input..."), tr("Add a monitored input (File > Open URL offers all input types)"));
  removeAction_ = makeAction(QStringLiteral("remove"), tr("Remove input..."));
  ackAction_ = makeAction(QStringLiteral("alarm"), tr("Acknowledge all alarms"));
  webAction_ = makeAction(QStringLiteral("url"), tr("Open web dashboard"), tr("Open the mats_monitor web dashboard in the browser"));
  connect(startAction_, &QAction::triggered, this, &MonitorModule::startMonitoring);
  connect(stopAction_, &QAction::triggered, this, &MonitorModule::stopMonitoring);
  connect(addAction_, &QAction::triggered, this, [this]() {
    bool ok = false;
    const QString url = QInputDialog::getText(this, tr("Add input"), tr("Input URL (udp://, srt://, dvb://, file path):"), QLineEdit::Normal,
                                              QStringLiteral("udp://239.1.1.%1:1234").arg(nextInput_), &ok)
                            .trimmed();
    if (ok && !url.isEmpty()) addInput(QString(), url);
  });
  connect(removeAction_, &QAction::triggered, this, [this]() {
    QStringList names;
    for (const InputStatus& in : model_->inputs()) names << in.title();
    if (names.isEmpty()) return;
    bool ok = false;
    const QString pick = QInputDialog::getItem(this, tr("Remove input"), tr("Input:"), names, 0, false, &ok);
    if (!ok) return;
    for (const InputStatus& in : model_->inputs())
      if (in.title() == pick) {
        removeInput(in.id);
        break;
      }
  });
  connect(ackAction_, &QAction::triggered, this, [this]() { model_->acknowledge(-1); });
  connect(webAction_, &QAction::triggered, this, [this]() { QDesktopServices::openUrl(QUrl(settings_->dashboardUrl())); });

  auto* v = new QVBoxLayout(this);
  v->setContentsMargins(4, 4, 4, 4);
  header_ = new QLabel(this);
  header_->setObjectName(QStringLiteral("sectionTitle"));
  v->addWidget(header_);
  tabs_ = new QTabWidget(this);
  dashboard_ = new DashboardPage(model_, tabs_);
  thumbs_ = new ThumbsPage(model_, tabs_);
  vq_ = new VideoQualityPage(model_, tabs_);
  loudness_ = new LoudnessPage(model_, tabs_);
  etr290_ = new Etr290Page(model_, tabs_);
  settings_ = new SettingsPage(tabs_);
  tabs_->addTab(dashboard_, Icons::icon(QStringLiteral("monitor")), tr("Dashboard"));
  tabs_->addTab(thumbs_, Icons::icon(QStringLiteral("mosaic")), tr("Thumbs"));
  tabs_->addTab(vq_, Icons::icon(QStringLiteral("vq_estimator")), tr("Video quality"));
  tabs_->addTab(loudness_, Icons::icon(QStringLiteral("live_monitor")), tr("Loudness"));
  tabs_->addTab(etr290_, Icons::icon(QStringLiteral("grid")), tr("ETR 290"));
  tabs_->addTab(settings_, Icons::icon(QStringLiteral("settings")), tr("Settings"));
  v->addWidget(tabs_, 1);
  connect(dashboard_, &DashboardPage::programActivated, this, &MonitorModule::showProgram);
  connect(thumbs_, &ThumbsPage::programActivated, this, &MonitorModule::showProgram);
  connect(settings_, &SettingsPage::settingsChanged, this, [this]() {
    const MonitorSettings s = settings_->settings();
    loudness_->setTarget(s.loudnessTarget, s.loudnessTolerance, s.maxTruePeak);
    runtime_->applySettings(s);
    Q_EMIT settingsChanged();
  });
  connect(settings_, &SettingsPage::testTrapRequested, this, [this]() {
    Q_EMIT testTrapRequested();
    QString result;
    const bool ok = runtime_->sendTestTrap(settings_->settings(), &result);
    Q_EMIT statusMessage(tr("DVB Monitor: %1").arg(result));
    emitEvent(ok ? mats::Severity::Info : mats::Severity::Warning, QStringLiteral("System"), QStringLiteral("snmp_test_trap"), result);
  });
}

QList<QAction*> MonitorModule::toolbarActions() const { return {startAction_, stopAction_, addAction_, removeAction_, ackAction_, webAction_}; }

void MonitorModule::showPage(Page page) { tabs_->setCurrentIndex(qBound(0, int(page), PageCount - 1)); }

void MonitorModule::showProgram(const QString& inputId, int program) {
  vq_->selectProgram(inputId, program);
  etr290_->selectInput(inputId);
  showPage(VideoQualityTab);
}

void MonitorModule::updateHeader() {
  int ok = 0, warn = 0, err = 0, programs = 0;
  for (const InputStatus& in : model_->inputs()) {
    programs += in.programs.size();
    if (in.state == State::Ok) ++ok;
    if (in.state == State::Warning) ++warn;
    if (in.state == State::Error) ++err;
  }
  header_->setText(tr("%1 inputs (%2 OK, %3 warning, %4 alarm), %5 services, %6 active alarms%7")
                       .arg(model_->inputs().size())
                       .arg(ok)
                       .arg(warn)
                       .arg(err)
                       .arg(programs)
                       .arg(model_->activeAlarmCount())
                       .arg(running_ ? (simulating_ ? tr("  -  SIMULATION") : tr("  -  monitoring")) : tr("  -  stopped")));
}

// ---------------------------------------------------------------------------------------------- inputs / control

void MonitorModule::clearDemo() {
  if (!demoPopulated_) return;
  if (running_ && simulating_) stopMonitoring();
  model_->clear();
  demoPopulated_ = false;
}

QString MonitorModule::addInput(const QString& name, const QString& url, const QString& tuning) {
  clearDemo();
  InputStatus in;
  in.id = QStringLiteral("input%1").arg(nextInput_++);
  in.url = url;
  const QUrl u(url);
  in.name = name.isEmpty() ? (u.host().isEmpty() ? QFileInfo(url).fileName() : u.scheme().toUpper() + QLatin1Char(' ') + u.host()) : name;
  in.tuning = tuning.isEmpty() && u.port() > 0 ? QStringLiteral("%1:%2").arg(u.host()).arg(u.port()) : tuning;
  in.state = State::Stopped;
  model_->updateInput(in);
  if (running_ && !simulating_) runtime_->inputAdded(in.id);
  return in.id;
}

void MonitorModule::removeInput(const QString& inputId) {
  runtime_->inputRemoved(inputId);
  model_->removeInput(inputId);
}

bool MonitorModule::openSource(const QString& pathOrUrl, QString* error) {
  if (!ModuleWidget::openSource(pathOrUrl, error)) return false;
  addInput(QString(), currentSource());
  if (!running_) startMonitoring();
  return true;
}

MonitorSettings MonitorModule::settings() const { return settings_->settings(); }

void MonitorModule::setSettings(const MonitorSettings& s) {
  settings_->setSettings(s);
  loudness_->setTarget(s.loudnessTarget, s.loudnessTolerance, s.maxTruePeak);
}

void MonitorModule::startMonitoring() {
  if (running_) return;
  running_ = true;
  QStringList urls;
  for (const InputStatus& in : model_->inputs()) urls << in.url;
  const bool real = !demoPopulated_ && !urls.isEmpty() && MonitorRuntime::available();
  QString err;
  if (real && runtime_->start(settings_->settings(), &err)) {
    simulating_ = false;
    Q_EMIT startRequested(urls);
    Q_EMIT statusMessage(tr("DVB Monitor: monitoring %1 input(s)").arg(urls.size()));
  } else if (!real && isSignalConnected(QMetaMethod::fromSignal(&MonitorModule::startRequested))) {
    simulating_ = false;
    Q_EMIT startRequested(urls);
  } else {
    if (!err.isEmpty()) Q_EMIT statusMessage(tr("DVB Monitor: engine failed (%1) - simulation").arg(err));
    // No real input (or the engine failed): labelled simulation.
    simulating_ = true;
    if (model_->inputs().isEmpty() || model_->inputs().first().programs.isEmpty()) {
      MonitorDemo::populate(model_);
      demoPopulated_ = true;
    }
    simTimer_->start();
    Q_EMIT statusMessage(tr("DVB Monitor: running a SIMULATION (monitoring engine not attached)"));
  }
  startAction_->setEnabled(false);
  stopAction_->setEnabled(true);
  updateHeader();
}

void MonitorModule::stopMonitoring() {
  if (!running_) return;
  running_ = false;
  simTimer_->stop();
  runtime_->stop();
  if (!simulating_) Q_EMIT stopRequested();
  simulating_ = false;
  for (const InputStatus& in : model_->inputs()) model_->setInputState(in.id, State::Stopped, 0);
  startAction_->setEnabled(true);
  stopAction_->setEnabled(false);
  updateHeader();
}

void MonitorModule::activated() {
  ModuleWidget::activated();
  if (running_ && simulating_) simTimer_->start();
}

void MonitorModule::deactivated() {
  ModuleWidget::deactivated();
  // A real 24/7 engine keeps running in the background; only the demo simulation pauses while hidden.
  if (simulating_) simTimer_->stop();
}

void MonitorModule::simulateTick() {
  MonitorDemo::tick(model_, simTick_++);
  updateHeader();
}

// ---------------------------------------------------------------------------------------------- state / report

QJsonObject MonitorModule::saveState() const {
  QJsonObject o;
  QJsonArray arr;
  for (const InputStatus& in : model_->inputs()) {
    if (in.url.isEmpty()) continue;
    QJsonObject j;
    j.insert(QStringLiteral("name"), in.name);
    j.insert(QStringLiteral("url"), in.url);
    j.insert(QStringLiteral("tuning"), in.tuning);
    arr.append(j);
  }
  o.insert(QStringLiteral("inputs"), arr);
  o.insert(QStringLiteral("settings"), settings_->settings().toJson());
  o.insert(QStringLiteral("tab"), tabs_->currentIndex());
  return o;
}

void MonitorModule::restoreState(const QJsonObject& o) {
  model_->clear();
  for (const QJsonValue& v : o.value(QStringLiteral("inputs")).toArray()) {
    const QJsonObject j = v.toObject();
    addInput(j.value(QStringLiteral("name")).toString(), j.value(QStringLiteral("url")).toString(), j.value(QStringLiteral("tuning")).toString());
  }
  if (o.contains(QStringLiteral("settings"))) setSettings(MonitorSettings::fromJson(o.value(QStringLiteral("settings")).toObject()));
  tabs_->setCurrentIndex(o.value(QStringLiteral("tab")).toInt(0));
}

QString MonitorModule::reportFileFilter() const { return tr("JSON status report (*.json);;Alarm log CSV (*.csv);;Loudness CSV (*.loudness.csv)"); }

bool MonitorModule::exportReport(const QString& path, QString* error) {
  if (path.endsWith(QLatin1String(".loudness.csv"), Qt::CaseInsensitive)) return loudness_->table()->exportCsv(path, error);
  if (path.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive)) return dashboard_->exportAlarmsCsv(path, error);
  mats::Json root = mats::Json::object();
  root.set("module", moduleId().toStdString());
  root.set("generated", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString());
  root.set("simulation", simulating_);
  static const char* states[] = {"ok", "warning", "error", "stopped"};
  mats::Json inputs = mats::Json::array();
  for (const InputStatus& in : model_->inputs()) {
    mats::Json progs = mats::Json::array();
    for (const ProgramStatus& p : in.programs)
      progs.push_back(mats::Json::object()
                          .set("program", p.programNumber)
                          .set("name", p.name.toStdString())
                          .set("radio", p.radio)
                          .set("state", states[int(p.state)])
                          .set("resolution", p.resolution.toStdString())
                          .set("bitrate_bps", p.bitrateBps));
    inputs.push_back(mats::Json::object()
                         .set("id", in.id.toStdString())
                         .set("name", in.name.toStdString())
                         .set("tuning", in.tuning.toStdString())
                         .set("url", in.url.toStdString())
                         .set("state", states[int(in.state)])
                         .set("bitrate_bps", in.bitrateBps)
                         .set("active_alarms", model_->activeAlarmCount(in.id))
                         .set("programs", progs));
  }
  root.set("inputs", inputs);
  mats::Json alarms = mats::Json::array();
  for (const AlarmRecord& a : model_->alarms())
    alarms.push_back(mats::Json::object()
                         .set("start", a.start.toString(Qt::ISODate).toStdString())
                         .set("end", a.end.isValid() ? a.end.toString(Qt::ISODate).toStdString() : std::string())
                         .set("input", a.inputId.toStdString())
                         .set("service", a.service.toStdString())
                         .set("pid", a.pid)
                         .set("category", categoryName(a.category).toStdString())
                         .set("alarm", a.alarm.toStdString())
                         .set("details", a.details.toStdString())
                         .set("acknowledged", a.acknowledged));
  root.set("alarms", alarms);
  mats::Json loud = mats::Json::array();
  for (const LoudnessEntry& l : model_->loudness())
    loud.push_back(mats::Json::object()
                       .set("input", l.inputId.toStdString())
                       .set("program", l.program)
                       .set("pid", l.pid)
                       .set("integrated_lufs", l.integrated)
                       .set("lra_lu", l.range)
                       .set("true_peak_dbtp", l.truePeak));
  root.set("loudness", loud);
  root.set("settings", mats::Json::parse(QJsonDocument(settings_->settings().toJson()).toJson(QJsonDocument::Compact).toStdString()));
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error) *error = f.errorString();
    return false;
  }
  f.write(QByteArray::fromStdString(root.dump(2)));
  return true;
}

void MonitorModule::selfTest() {
  stopMonitoring();
  MonitorDemo::populate(model_);
  demoPopulated_ = true;
  for (int i = 0; i < 3; ++i) MonitorDemo::tick(model_, i);
  simTick_ = 3;
  MonitorSettings s = settings_->settings();
  s.snmpEnabled = true;
  s.targets = {{QStringLiteral("10.0.0.50"), 162, QStringLiteral("public")}, {QStringLiteral("nms.example.net"), 1162, QStringLiteral("mats")}};
  setSettings(s);
  // Render every page once, then show the dashboard.
  for (int p = PageCount - 1; p >= 0; --p) {
    showPage(Page(p));
    tabs_->currentWidget()->grab();
  }
  if (!model_->inputs().isEmpty() && model_->inputs().first().programs.size() > 2)
    vq_->selectProgram(model_->inputs().first().id, model_->inputs().first().programs[2].programNumber);
  showPage(DashboardTab);
  startMonitoring();
  Q_EMIT statusMessage(tr("DVB Monitor: selftest data loaded"));
}

}  // namespace mats::gui
