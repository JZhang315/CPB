#include "modules/monitor/MonitorRuntime.h"

#include <QBuffer>
#include <QDateTime>
#include <QSet>
#include <QUrl>

#include "engine/ChannelHub.h"
#include "mats/core/Time.h"
#include "modules/monitor/model/MonitorModel.h"

#if defined(MATS_GUI_HAVE_MONITOR)
#include "mats/monitor/AlarmRules.h"
#include "mats/monitor/MonitorEngine.h"
#include "mats/monitor/WebDashboard.h"
#endif

namespace mats::gui::monitor {

using engine::ChannelHub;
using engine::ChannelProcessor;

struct MonitorRuntime::Input {
  QString id;
  QString url;  // normalised
  ChannelProcessor* processor = nullptr;
  QVector<engine::ServiceDesc> services;
  QHash<int, qint64> lastWebThumbMs;
  QHash<QString, qint64> etrCounts;
  QHash<QString, bool> etrActive;
  QString state;
  double bitrate = 0;
  QHash<int, double> videoBitrate;
  const engine::ServiceDesc* service(int sid) const {
    for (const engine::ServiceDesc& s : services)
      if (s.serviceId == sid) return &s;
    return nullptr;
  }
};

#if defined(MATS_GUI_HAVE_MONITOR)
namespace {

AlarmCategory categoryFor(const QString& code) {
  const QString c = code.toLower();
  if (c.startsWith(QLatin1String("video_")) || c.startsWith(QLatin1String("vq_")) || c.contains(QLatin1String("aspect"))) return AlarmCategory::Video;
  if (c.startsWith(QLatin1String("audio_")) || c.startsWith(QLatin1String("loudness")) || c.startsWith(QLatin1String("true_peak")))
    return AlarmCategory::Audio;
  if (c.endsWith(QLatin1String("_error")) || c.startsWith(QLatin1String("etr290"))) return AlarmCategory::Etr290;
  if (c.startsWith(QLatin1String("psi")) || c.startsWith(QLatin1String("si_")) || c.contains(QLatin1String("table")) ||
      c.contains(QLatin1String("version")))
    return AlarmCategory::Si;
  return AlarmCategory::QoS;
}

QString alarmTitle(const QString& code) {
  static const QHash<QString, QString> names = {
      {QStringLiteral("video_black"), QStringLiteral("Black")},       {QStringLiteral("video_freeze"), QStringLiteral("Freeze")},
      {QStringLiteral("audio_silence"), QStringLiteral("Silence")},   {QStringLiteral("vq_blurring"), QStringLiteral("Blurring")},
      {QStringLiteral("vq_blocking"), QStringLiteral("Blocking")},    {QStringLiteral("vq_ringing"), QStringLiteral("Ringing")},
      {QStringLiteral("service_loss"), QStringLiteral("Service loss")}, {QStringLiteral("pid_loss"), QStringLiteral("PID loss")},
      {QStringLiteral("input_loss"), QStringLiteral("Input loss")}};
  return names.value(code, code);
}

}  // namespace
#endif

MonitorRuntime::MonitorRuntime(MonitorModel* model, QObject* parent) : QObject(parent), model_(model) {
#if defined(MATS_GUI_HAVE_MONITOR)
  connect(model_, &MonitorModel::alarmUpdated, this, [this](qint64 id) {  // GUI acknowledge -> engine (SNMP ack trap)
    if (!engine_ || !modelToEngine_.contains(id)) return;
    for (const AlarmRecord& a : model_->alarms())
      if (a.id == id && a.acknowledged) engine_->alarms().acknowledge(modelToEngine_.value(id));
  });
#endif
}

MonitorRuntime::~MonitorRuntime() { stop(); }

bool MonitorRuntime::available() {
#if defined(MATS_GUI_HAVE_MONITOR) && defined(MATS_GUI_HAVE_NET) && defined(MATS_GUI_HAVE_TS)
  return true;
#else
  return false;
#endif
}

#if defined(MATS_GUI_HAVE_MONITOR)

void MonitorRuntime::configureEngine() {
  if (!engine_) return;
  mats::Json cfg = mats::Json::object();
  cfg.set("name", "MATS DVB Monitor");
  mats::Json sources = mats::Json::array();
  for (const InputStatus& in : model_->inputs()) {
    if (in.url.isEmpty()) continue;
    sources.push_back(mats::Json::object()
                          .set("id", in.id.toStdString())
                          .set("name", in.title().toStdString())
                          .set("url", ChannelHub::normalize(in.url).toStdString()));
  }
  cfg.set("sources", sources);
  // default rules + the no-reference video quality threshold events raised by this runtime
  mats::Json rules = mats::monitor::AlarmRules::defaultsJson();
  mats::Json vqRule = mats::Json::object()
                          .set("id", "video_quality_nr")
                          .set("category", "Video")
                          .set("codes", mats::Json::array({mats::Json("vq_*")}))
                          .set("type", "immediate")
                          .set("severity", "warning")
                          .set("autoClearSec", 10);
  if (rules.isObject() && rules["rules"].isArray()) {
    auto& arr = rules["rules"].asArray();
    arr.insert(arr.begin(), vqRule);
  } else if (rules.isArray()) {
    rules.asArray().insert(rules.asArray().begin(), vqRule);
  }
  cfg.set("rules", rules);
  mats::Json snmp = mats::Json::object();
  snmp.set("enabled", settings_.snmpEnabled && !settings_.targets.isEmpty());
  mats::Json targets = mats::Json::array();
  for (const MonitorSettings::SnmpTarget& t : settings_.targets)
    targets.push_back(mats::Json::object().set("host", t.host.toStdString()).set("port", t.port).set("community", t.community.toStdString()).set("version", 2));
  snmp.set("targets", targets);
  snmp.set("heartbeatIntervalSec", double(settings_.heartbeatSec));
  cfg.set("snmp", snmp);
  cfg.set("http", mats::Json::object().set("enabled", false));  // the WebDashboard serves HTTP (it forwards /api/* to the engine)
  const Status st = engine_->configure(cfg);
  if (!st.ok()) Q_EMIT statusMessage(tr("DVB Monitor: engine configuration failed: %1").arg(QString::fromStdString(st.message())));
}

void MonitorRuntime::applyWeb() {
  if (!web_) return;
  mats::monitor::WebDashboard::Options o = web_->options();
  const bool restart = web_->running() && (o.port != settings_.webPort || o.bindAddress != settings_.webBind.toStdString());
  o.port = uint16_t(settings_.webPort);
  o.bindAddress = settings_.webBind.toStdString();
  o.siteName = "MATS";
  o.loudnessTarget = settings_.loudnessTarget;
  o.loudnessTolerance = settings_.loudnessTolerance;
  o.truePeakMax = settings_.maxTruePeak;
  web_->setOptions(o);
  if (restart || !settings_.webEnabled || !running_) web_->stop();
  if (settings_.webEnabled && running_ && !web_->running()) {
    const Status st = web_->start();
    Q_EMIT statusMessage(st.ok() ? tr("DVB Monitor: web dashboard on http://%1:%2/").arg(settings_.webBind).arg(web_->port())
                                 : tr("DVB Monitor: web dashboard failed: %1").arg(QString::fromStdString(st.message())));
  }
}

bool MonitorRuntime::start(const MonitorSettings& settings, QString* error) {
  if (running_) return true;
  settings_ = settings;
  engine_ = std::make_shared<mats::monitor::MonitorEngine>();
  configureEngine();
  // Alarm changes arrive on engine / worker threads: hand them to the GUI thread by value.
  alarmListener_ = engine_->alarms().addListener([this](const mats::monitor::Alarm& a, mats::monitor::AlarmChange c) {
    const qint64 id = a.id;
    const QString code = QString::fromStdString(a.code), source = QString::fromStdString(a.source), msg = QString::fromStdString(a.message);
    const int sev = int(a.severity), change = int(c), pid = a.pid, sid = a.serviceId;
    const qint64 when = (c == mats::monitor::AlarmChange::Cleared ? a.clearedAt : a.raisedAt) / 1000000;
    QMetaObject::invokeMethod(this, [=]() { onEngineAlarm(id, code, source, sev, change, msg, pid, sid, when); }, Qt::QueuedConnection);
  });
  Status st = engine_->start();
  if (!st.ok()) {
    if (error) *error = QString::fromStdString(st.message());
    engine_->alarms().removeListener(alarmListener_);
    engine_.reset();
    return false;
  }
  web_ = std::make_shared<mats::monitor::WebDashboard>(engine_.get());
  running_ = true;
  startedMs_ = QDateTime::currentMSecsSinceEpoch();
  applyWeb();
  for (const InputStatus& in : model_->inputs())
    if (!in.url.isEmpty()) attach(in.id);
  return true;
}

void MonitorRuntime::stop() {
  for (auto it = inputs_.begin(); it != inputs_.end(); ++it) ChannelHub::instance().release(it.value()->url, this);
  ChannelHub::instance().releaseAll(this);  // after this no worker calls engine_->onEvent any more
  inputs_.clear();
  if (web_) web_->stop();
  web_.reset();
  if (engine_) {
    engine_->alarms().removeListener(alarmListener_);
    engine_->stop();
  }
  engine_.reset();
  engineToModel_.clear();
  modelToEngine_.clear();
  running_ = false;
}

void MonitorRuntime::applySettings(const MonitorSettings& settings) {
  settings_ = settings;
  if (!running_) return;
  configureEngine();
  applyWeb();
  engine::DetectionConfig d;
  d.blackSec = settings.blackSec;
  d.freezeSec = settings.freezeSec;
  d.silenceSec = settings.silenceSec;
  for (auto& in : inputs_)
    if (in->processor) in->processor->setDetection(-1, d);
}

bool MonitorRuntime::webRunning() const { return web_ && web_->running(); }
quint16 MonitorRuntime::webPort() const { return web_ ? web_->port() : 0; }

bool MonitorRuntime::sendTestTrap(const MonitorSettings& settings, QString* result) {
  if (settings.targets.isEmpty()) {
    *result = tr("no SNMP target configured");
    return false;
  }
  // A standalone sender so the test also works while monitoring is stopped.
  mats::monitor::SnmpTrapSender sender;
  std::vector<mats::monitor::SnmpTarget> targets;
  for (const MonitorSettings::SnmpTarget& t : settings.targets) {
    mats::monitor::SnmpTarget st;
    st.host = t.host.toStdString();
    st.port = uint16_t(t.port);
    st.community = t.community.toStdString();
    targets.push_back(st);
  }
  sender.setTargets(targets);
  mats::monitor::Alarm a;
  a.id = 0;
  a.code = "test_trap";
  a.source = "MATS DVB Monitor";
  a.severity = Severity::Info;
  a.state = mats::monitor::AlarmState::Active;
  a.raisedAt = a.firstSeenAt = a.lastSeenAt = mats::nowWallNs();
  a.message = "Test trap from the MATS GUI";
  const Status st = sender.sendAlarm(a, mats::monitor::AlarmChange::Raised);
  *result = st.ok() ? tr("test trap sent to %1 target(s)").arg(targets.size()) : QString::fromStdString(st.message());
  return st.ok();
}

void MonitorRuntime::inputAdded(const QString& inputId) {
  if (!running_) return;
  configureEngine();
  attach(inputId);
}

void MonitorRuntime::inputRemoved(const QString& inputId) {
  auto it = inputs_.find(inputId);
  if (it == inputs_.end()) return;
  ChannelHub::instance().release(it.value()->url, this);
  if (web_) {
    web_->removeInput(inputId.toStdString());
    for (const engine::ServiceDesc& s : it.value()->services) web_->removeService(QStringLiteral("%1:%2").arg(inputId).arg(s.serviceId).toStdString());
  }
  inputs_.erase(it);
  configureEngine();
}

void MonitorRuntime::attach(const QString& inputId) {
  const InputStatus* in = model_->input(inputId);
  if (!in || in->url.isEmpty() || inputs_.contains(inputId)) return;
  auto input = std::make_shared<Input>();
  input->id = inputId;
  input->url = ChannelHub::normalize(in->url);
  ChannelProcessor* p = ChannelHub::instance().acquire(input->url, this);
  if (!p) return;
  input->processor = p;
  inputs_.insert(inputId, input);
  const ChannelProcessor::OwnerId owner = ChannelHub::ownerId(this);
  p->setServiceDecode(owner, -1, engine::DecodeMode::KeyFrames);  // thumbnails + VQ for every service
  p->setVideoQuality(owner, true);
  p->setAllAudioPids(owner, true);  // loudness per audio PID
  p->setPictureSize(owner, -1, QSize(320, 180));
  p->addEventSink(owner, engine_.get());
  engine::DetectionConfig d;
  d.blackSec = settings_.blackSec;
  d.freezeSec = settings_.freezeSec;
  d.silenceSec = settings_.silenceSec;
  p->setDetection(-1, d);
  web_->setInput(mats::monitor::DashboardInput{inputId.toStdString(), in->name.toStdString(), in->tuning.toStdString(),
                                               QUrl(in->url).scheme().toUpper().toStdString()});
  connect(p, &ChannelProcessor::servicesChanged, this, [this, inputId](const QVector<engine::ServiceDesc>& s) { onServices(inputId, s); });
  connect(p, &ChannelProcessor::serviceStatus, this, [this, inputId](const QVector<engine::ServiceStatus>& s) { onStatus(inputId, s); });
  connect(p, &ChannelProcessor::videoQuality, this, [this, inputId](const engine::VqInfo& v) { onVq(inputId, v); });
  connect(p, &ChannelProcessor::loudness, this, [this, inputId](const engine::LoudnessInfo& l) { onLoudness(inputId, l); });
  connect(p, &ChannelProcessor::etr290, this, [this, inputId](const QVector<engine::EtrCheck>& c) { onEtr(inputId, c); });
  connect(p, &ChannelProcessor::qos, this, [this, inputId](const engine::QosInfo& q) { onQos(inputId, q); });
  connect(p, &ChannelProcessor::picture, this, [this, inputId](int sid, const QImage& img) { onPicture(inputId, sid, img); });
  const QVector<engine::ServiceDesc> known = p->services();
  if (!known.isEmpty()) onServices(inputId, known);
}

void MonitorRuntime::onServices(const QString& inputId, const QVector<engine::ServiceDesc>& services) {
  auto it = inputs_.find(inputId);
  const InputStatus* cur = model_->input(inputId);
  if (it == inputs_.end() || !cur) return;
  it.value()->services = services;
  InputStatus in = *cur;
  QVector<ProgramStatus> progs;
  for (const engine::ServiceDesc& s : services) {
    ProgramStatus p;
    for (const ProgramStatus& old : cur->programs)
      if (old.programNumber == s.serviceId) p = old;
    p.programNumber = s.serviceId;
    p.name = s.name;
    p.radio = s.radio;
    p.videoPid = s.videoPid;
    progs << p;
    mats::monitor::DashboardService ds;
    ds.key = QStringLiteral("%1:%2").arg(inputId).arg(s.serviceId).toStdString();
    ds.inputId = inputId.toStdString();
    ds.serviceId = s.serviceId;
    ds.name = s.name.toStdString();
    ds.provider = s.provider.toStdString();
    ds.type = s.radio ? "radio" : (s.videoPid >= 0 ? "tv" : "data");
    for (const engine::ComponentDesc& c : s.components)
      ds.pids.push_back(mats::monitor::DashboardPid{c.pid, (c.kind + QLatin1Char(' ') + c.codec + QLatin1Char(' ') + c.language).trimmed().toStdString()});
    ds.videoCodec = s.videoCodec.toStdString();
    web_->setService(ds);
  }
  in.programs = progs;
  model_->updateInput(in);
}

void MonitorRuntime::onStatus(const QString& inputId, const QVector<engine::ServiceStatus>& status) {
  auto it = inputs_.find(inputId);
  const InputStatus* cur = model_->input(inputId);
  if (it == inputs_.end() || !cur) return;
  InputStatus in = *cur;
  bool changed = false;
  for (const engine::ServiceStatus& s : status) {
    it.value()->videoBitrate[s.serviceId] = s.videoBitrateBps;
    for (ProgramStatus& p : in.programs) {
      if (p.programNumber != s.serviceId) continue;
      const QString res = s.width > 0 ? QStringLiteral("%1x%2").arg(s.width).arg(s.height) : QString();
      if (p.resolution != res || p.bitrateBps != s.bitrateBps) {
        p.resolution = res;
        p.bitrateBps = s.bitrateBps;
        changed = true;
      }
    }
    web_->setServiceVideo(QStringLiteral("%1:%2").arg(inputId).arg(s.serviceId).toStdString(), s.width, s.height, s.codec.toStdString(),
                          s.bitrateBps);
  }
  if (changed) model_->updateInput(in);
}

void MonitorRuntime::onPicture(const QString& inputId, int serviceId, const QImage& image) {
  model_->setProgramThumbnail(inputId, serviceId, image);
  auto it = inputs_.find(inputId);
  if (it == inputs_.end() || !web_) return;
  const qint64 now = QDateTime::currentMSecsSinceEpoch();
  qint64& last = it.value()->lastWebThumbMs[serviceId];
  if (now - last < 2000) return;
  last = now;
  QByteArray jpeg;
  QBuffer buf(&jpeg);
  buf.open(QIODevice::WriteOnly);
  if (image.save(&buf, "JPG", 80))
    web_->setThumbnail(QStringLiteral("%1:%2").arg(inputId).arg(serviceId).toStdString(), jpeg.toStdString(), now * 1000000);
}

void MonitorRuntime::onVq(const QString& inputId, const engine::VqInfo& vq) {
  auto it = inputs_.find(inputId);
  if (it == inputs_.end()) return;
  VqSample s;
  s.timeSec = double(startedMs_ > 0 ? QDateTime::currentMSecsSinceEpoch() - startedMs_ : 0) / 1000.0;  // seconds since Start
  s.blocking = vq.blocking;
  s.blurring = vq.blurring;
  s.ringing = vq.ringing;
  const double br = it.value()->videoBitrate.value(vq.serviceId, vq.bitrateBps);
  s.bitrateMbps = br / 1e6;
  model_->addVqSample(inputId, vq.serviceId, s);
  web_->pushVideoQuality(QStringLiteral("%1:%2").arg(inputId).arg(vq.serviceId).toStdString(), mats::nowWallNs(), vq.blocking, vq.blurring,
                         vq.ringing, br);
  // threshold events -> engine rule "video_quality_nr" (immediate, auto-clear 10 s while not repeated)
  const engine::ServiceDesc* sd = it.value()->service(vq.serviceId);
  const struct {
    const char* code;
    const char* name;
    double value, threshold;
  } checks[] = {{"vq_blurring", "Blurring", vq.blurring, settings_.blurringThreshold},
                {"vq_blocking", "Blocking", vq.blocking, settings_.blockingThreshold},
                {"vq_ringing", "Ringing", vq.ringing, settings_.ringingThreshold}};
  for (const auto& c : checks) {
    if (c.value <= c.threshold) continue;
    mats::Event e;
    e.wallTimeNs = mats::nowWallNs();
    e.source = it.value()->url.toStdString();
    e.category = "Video";
    e.code = c.code;
    e.severity = Severity::Warning;
    e.serviceId = vq.serviceId;
    e.pid = sd ? sd->videoPid : -1;
    e.message = QStringLiteral("VQ_%1 threshold %2 % (measured %3 %)").arg(QLatin1String(c.name)).arg(c.threshold).arg(c.value, 0, 'f', 1).toStdString();
    engine_->onEvent(e);
  }
}

void MonitorRuntime::onLoudness(const QString& inputId, const engine::LoudnessInfo& l) {
  auto it = inputs_.find(inputId);
  if (it == inputs_.end()) return;
  const engine::ServiceDesc* sd = it.value()->service(l.serviceId);
  LoudnessEntry e;
  e.inputId = inputId;
  e.program = l.serviceId;
  e.service = sd ? sd->name : QString::number(l.serviceId);
  e.pid = l.pid;
  e.language = l.language;
  e.momentary = l.momentary;
  e.shortTerm = l.shortTerm;
  e.integrated = l.integrated;
  e.range = l.range;
  e.truePeak = l.truePeak;
  model_->updateLoudness(e);
  mats::monitor::LoudnessReading r;
  r.serviceKey = QStringLiteral("%1:%2").arg(inputId).arg(l.serviceId).toStdString();
  r.pid = l.pid;
  r.label = l.label.toStdString();
  r.momentary = l.momentary;
  r.shortTerm = l.shortTerm;
  r.integrated = l.integrated;
  r.lra = l.range;
  r.truePeak = l.truePeak;
  r.timeNs = mats::nowWallNs();
  web_->pushLoudness(r);
}

void MonitorRuntime::onEtr(const QString& inputId, const QVector<engine::EtrCheck>& checks) {
  auto it = inputs_.find(inputId);
  if (it == inputs_.end()) return;
  for (const engine::EtrCheck& c : checks) {
    if (it.value()->etrCounts.value(c.code, -1) == c.count && it.value()->etrActive.value(c.code) == c.active) continue;
    it.value()->etrCounts[c.code] = c.count;
    it.value()->etrActive[c.code] = c.active;
    Etr290Counter ec;
    ec.count = int(c.count);
    ec.last = c.lastMessage;
    ec.active = c.active;
    ec.implemented = c.implemented;
    model_->setEtr290(inputId, c.code, ec);
  }
}

void MonitorRuntime::onQos(const QString& inputId, const engine::QosInfo& q) {
  auto it = inputs_.find(inputId);
  if (it == inputs_.end()) return;
  it.value()->state = q.state;
  it.value()->bitrate = q.bitrateBps;
  if (q.state == QLatin1String("receiving")) engine_->noteActivity(inputId.toStdString());
  refreshStates();
}

void MonitorRuntime::refreshStates() {
  // worst active alarm per input / program from the model's alarm log
  QHash<QString, int> inputSev;
  QHash<QString, int> progSev;  // "input/program"
  for (const AlarmRecord& a : model_->alarms()) {
    if (!a.active()) continue;
    const int sev = a.severity >= Severity::Error ? 2 : (a.severity == Severity::Warning ? 1 : 0);
    inputSev[a.inputId] = qMax(inputSev.value(a.inputId), sev);
    const QString key = a.inputId + QLatin1Char('/') + a.service;
    progSev[key] = qMax(progSev.value(key), sev);
  }
  for (auto it = inputs_.begin(); it != inputs_.end(); ++it) {
    const InputStatus* cur = model_->input(it.key());
    if (!cur) continue;
    const bool receiving = it.value()->state == QLatin1String("receiving");
    const int sev = receiving ? inputSev.value(it.key()) : 2;
    const State st = sev >= 2 ? State::Error : (sev == 1 ? State::Warning : State::Ok);
    InputStatus in = *cur;
    bool changed = in.state != st || in.bitrateBps != it.value()->bitrate;
    in.state = st;
    in.bitrateBps = it.value()->bitrate;
    for (ProgramStatus& p : in.programs) {
      const int ps = receiving ? progSev.value(it.key() + QLatin1Char('/') + p.name) : 2;
      const State pst = ps >= 2 ? State::Error : (ps == 1 ? State::Warning : State::Ok);
      if (p.state != pst) {
        p.state = pst;
        changed = true;
      }
    }
    if (changed) model_->updateInput(in);
  }
}

QString MonitorRuntime::inputIdForSource(const QString& source) const {
  const QString s = source.section(QLatin1Char('#'), 0, 0);
  for (auto it = inputs_.begin(); it != inputs_.end(); ++it)
    if (it.key() == s || it.value()->url == s) return it.key();
  return s;
}

void MonitorRuntime::onEngineAlarm(qint64 engineId, const QString& code, const QString& source, int severity, int change, const QString& message,
                                   int pid, int serviceId, qint64 whenMs) {
  using mats::monitor::AlarmChange;
  const QDateTime when = whenMs > 0 ? QDateTime::fromMSecsSinceEpoch(whenMs) : QDateTime::currentDateTime();
  if (change == int(AlarmChange::Raised)) {
    AlarmRecord r;
    r.start = when;
    r.inputId = inputIdForSource(source);
    r.pid = pid;
    r.severity = Severity(severity);
    r.alarm = alarmTitle(code);
    r.details = message;
    r.category = categoryFor(code);
    if (auto it = inputs_.find(r.inputId); it != inputs_.end()) {
      if (const engine::ServiceDesc* sd = it.value()->service(serviceId)) r.service = sd->name;
      for (const engine::ServiceDesc& sd : it.value()->services)
        for (const engine::ComponentDesc& c : sd.components)
          if (c.pid == pid) {
            r.pidType = QStringLiteral("%1 %2").arg(c.kind, c.codec);
            if (r.service.isEmpty()) r.service = sd.name;
          }
    }
    const qint64 mid = model_->addAlarm(r);
    engineToModel_.insert(engineId, mid);
    modelToEngine_.insert(mid, engineId);
  } else if (change == int(AlarmChange::Cleared)) {
    const qint64 mid = engineToModel_.take(engineId);
    if (mid > 0) {
      modelToEngine_.remove(mid);
      model_->endAlarm(mid, when);
    }
  } else if (change == int(AlarmChange::Acknowledged)) {
    const qint64 mid = engineToModel_.value(engineId);
    if (mid > 0) model_->acknowledge(mid);
  }
  refreshStates();
}

#else  // !MATS_GUI_HAVE_MONITOR

bool MonitorRuntime::start(const MonitorSettings&, QString* error) {
  if (error) *error = tr("built without mats_monitor");
  return false;
}
void MonitorRuntime::stop() {}
void MonitorRuntime::applySettings(const MonitorSettings& s) { settings_ = s; }
void MonitorRuntime::inputAdded(const QString&) {}
void MonitorRuntime::inputRemoved(const QString&) {}
bool MonitorRuntime::sendTestTrap(const MonitorSettings&, QString* result) {
  *result = tr("built without mats_monitor");
  return false;
}
bool MonitorRuntime::webRunning() const { return false; }
quint16 MonitorRuntime::webPort() const { return 0; }
void MonitorRuntime::attach(const QString&) {}
void MonitorRuntime::onServices(const QString&, const QVector<engine::ServiceDesc>&) {}
void MonitorRuntime::onStatus(const QString&, const QVector<engine::ServiceStatus>&) {}
void MonitorRuntime::onVq(const QString&, const engine::VqInfo&) {}
void MonitorRuntime::onLoudness(const QString&, const engine::LoudnessInfo&) {}
void MonitorRuntime::onEtr(const QString&, const QVector<engine::EtrCheck>&) {}
void MonitorRuntime::onQos(const QString&, const engine::QosInfo&) {}
void MonitorRuntime::onPicture(const QString&, int, const QImage&) {}
void MonitorRuntime::onEngineAlarm(qint64, const QString&, const QString&, int, int, const QString&, int, int, qint64) {}
void MonitorRuntime::refreshStates() {}
void MonitorRuntime::configureEngine() {}
void MonitorRuntime::applyWeb() {}
QString MonitorRuntime::inputIdForSource(const QString& s) const { return s; }

#endif

}  // namespace mats::gui::monitor
