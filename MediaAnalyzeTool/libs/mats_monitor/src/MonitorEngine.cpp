#include "mats/monitor/MonitorEngine.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <set>
#include <sstream>
#include <system_error>

#include "mats/core/Csv.h"
#include "mats/core/Log.h"
#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

#ifndef MATS_VERSION_STRING
#  define MATS_VERSION_STRING "0.0.0"
#endif

namespace mats {
namespace monitor {

namespace {
constexpr const char* kLogComponent = "monitor";
constexpr size_t kMaxDynamicSources = 4096;
constexpr size_t kMaxTrapQueue = 10000;
constexpr int64_t kTickIntervalNs = 1000000000LL;  // timer thread housekeeping cadence

int64_t secToNs(double s) { return int64_t(s * 1e9); }

std::filesystem::path toPath(const std::string& utf8) { return std::filesystem::u8path(utf8); }

// MATS-MIB matsSystemStatus: green(1) yellow(2) red(3) unknown(4)
int mibStatus(Health h) {
  switch (h) {
    case Health::Green: return 1;
    case Health::Yellow: return 2;
    case Health::Red: return 3;
    case Health::Grey: return 4;
  }
  return 4;
}

bool belongsTo(const std::string& alarmSource, const std::string& sourceId) {
  if (alarmSource == sourceId) return true;
  // per-PID alarms use "source#pid"
  return alarmSource.size() > sourceId.size() && alarmSource.compare(0, sourceId.size(), sourceId) == 0 &&
         alarmSource[sourceId.size()] == '#';
}

std::string htmlEscape(const std::string& s) {
  std::string o;
  o.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      case '\'': o += "&#39;"; break;
      default: o += c;
    }
  }
  return o;
}

std::string promLabel(const std::string& s) {
  std::string o;
  for (char c : s) {
    if (c == '\\' || c == '"') {
      o += '\\';
      o += c;
    } else if (c == '\n') {
      o += "\\n";
    } else {
      o += c;
    }
  }
  return o;
}

Json sourceToJson(const MonitorSource& s) {
  Json j = Json::object();
  j["id"] = s.id;
  j["name"] = s.name;
  j["url"] = s.url;
  j["enabled"] = s.enabled;
  if (s.dynamic) j["dynamic"] = true;
  if (!s.extra.isNull()) j["extra"] = s.extra;
  return j;
}

uint32_t clampU32(int64_t v) { return uint32_t(std::max<int64_t>(0, std::min<int64_t>(v, int64_t(0xFFFFFFFFLL)))); }
}  // namespace

const char* healthName(Health h) {
  switch (h) {
    case Health::Grey: return "grey";
    case Health::Green: return "green";
    case Health::Yellow: return "yellow";
    case Health::Red: return "red";
  }
  return "grey";
}

// ---------------------------------------------------------------- SourceCounters / EventFilter
Json SourceCounters::toJson() const {
  Json j = Json::object();
  j["events"] = static_cast<long long>(events);
  Json sev = Json::object();
  for (int i = 0; i < 4; ++i) sev[severityName(Severity(i))] = static_cast<long long>(bySeverity[i]);
  j["bySeverity"] = sev;
  j["etr290P1"] = static_cast<long long>(etr290P1);
  j["etr290P2"] = static_cast<long long>(etr290P2);
  j["etr290P3"] = static_cast<long long>(etr290P3);
  Json cat = Json::object();
  for (const auto& kv : byCategory) cat[kv.first] = static_cast<long long>(kv.second);
  j["byCategory"] = cat;
  Json code = Json::object();
  for (const auto& kv : byCode) code[kv.first] = static_cast<long long>(kv.second);
  j["byCode"] = code;
  if (firstEventNs) j["firstEvent"] = formatIso8601(firstEventNs);
  if (lastEventNs) j["lastEvent"] = formatIso8601(lastEventNs);
  return j;
}

bool EventFilter::matches(const Event& e) const {
  if (e.severity < minSeverity) return false;
  if (sinceWallNs > 0 && e.wallTimeNs < sinceWallNs) return false;
  if (pid >= 0 && e.pid != pid) return false;
  if (!source.empty() && !AlarmRules::globMatch(source, e.source)) return false;
  if (!category.empty() && !AlarmRules::globMatch(category, e.category)) return false;
  if (!code.empty() && !AlarmRules::globMatch(code, e.code)) return false;
  return true;
}

// ---------------------------------------------------------------- construction / configuration
MonitorEngine::MonitorEngine() {
  startedWallNs_ = nowWallNs();
  startedMonoNs_ = nowMonotonicNs();
  heartbeats_.setAlarmManager(&alarms_);
  alarms_.setEventSink(this);  // alarm changes come back as category "Alarm" events (history, log, bus)
  alarmListenerId_ = alarms_.addListener([this](const Alarm& a, AlarmChange c) { onAlarmChange(a, c); });
  rules_.loadDefaults();
}

MonitorEngine::~MonitorEngine() {
  stop();
  alarms_.removeListener(alarmListenerId_);
  alarms_.setEventSink(nullptr);
}

Json MonitorEngine::defaultConfig() {
  Json j = Json::object();
  j["name"] = "MATS monitor";
  j["sources"] = Json::array();
  j["rules"] = "default";
  j["alarmDefinitions"] = Json::array();
  Json snmp = Json::object();
  snmp["enabled"] = false;
  snmp["targets"] = Json::array();
  snmp["enterpriseOid"] = oids::kDefaultEnterprise;
  snmp["heartbeatIntervalSec"] = 60.0;
  Json agent = Json::object();
  agent["enabled"] = false;
  agent["port"] = 161;
  agent["bindAddress"] = "0.0.0.0";
  agent["community"] = "public";
  snmp["agent"] = agent;
  j["snmp"] = snmp;
  j["heartbeats"] = Json::array();
  Json rep = Json::object();
  rep["statusFile"] = "";
  rep["intervalSec"] = 5.0;
  rep["eventLogCsv"] = "";
  rep["eventLogMaxBytes"] = static_cast<long long>(10 * 1024 * 1024);
  rep["maxEventHistory"] = 10000;
  j["reports"] = rep;
  Json http = Json::object();
  http["enabled"] = false;
  http["port"] = 8080;
  http["bindAddress"] = "0.0.0.0";
  j["http"] = http;
  return j;
}

Status MonitorEngine::configure(const Json& config) {
  if (!config.isObject() && !config.isNull()) return Status::Error("monitor config must be a JSON object");
  const Json cfg = config.isNull() ? Json::object() : config;

  // ---- parse and validate everything first; nothing is applied on error
  const std::string name = cfg.get("name", "MATS monitor");

  std::vector<MonitorSource> sources;
  if (const Json* a = cfg.find("sources")) {
    if (!a->isArray()) return Status::Error("sources: expected an array");
    std::set<std::string> ids;
    for (const auto& js : a->asArray()) {
      if (!js.isObject()) return Status::Error("sources: each entry must be an object");
      MonitorSource s;
      s.url = js.get("url", "");
      s.name = js.get("name", "");
      s.id = js.get("id", "");
      if (s.id.empty()) s.id = !s.name.empty() ? s.name : s.url;
      if (s.id.empty()) return Status::Error("sources: entry without id/name/url");
      if (s.name.empty()) s.name = s.id;
      s.enabled = js.get("enabled", true);
      if (const Json* x = js.find("extra")) s.extra = *x;
      if (!ids.insert(s.id).second) return Status::Error("sources: duplicate id '" + s.id + "'");
      sources.push_back(s);
    }
  }

  // rules: absent / "default" -> built-in set, "none" -> empty, object/array -> custom
  enum class RulesMode { Defaults, None, Custom } rulesMode = RulesMode::Defaults;
  const Json* rulesJson = cfg.find("rules");
  if (rulesJson && rulesJson->isString()) {
    const std::string m = toLower(rulesJson->asString());
    if (m == "none" || m == "off") rulesMode = RulesMode::None;
    else if (m != "default" && m != "defaults") return Status::Error("rules: unknown keyword '" + rulesJson->asString() + "'");
  } else if (rulesJson && !rulesJson->isNull()) {
    AlarmRules probe;
    Status st = probe.fromJson(*rulesJson);
    if (!st.ok()) return st;
    rulesMode = RulesMode::Custom;
  }

  const Json* defs = cfg.find("alarmDefinitions");
  if (defs && !defs->isArray() && !defs->isNull()) return Status::Error("alarmDefinitions: expected an array");

  const Json& snmp = cfg["snmp"];
  if (!snmp.isNull() && !snmp.isObject()) return Status::Error("snmp: expected an object");
  std::vector<SnmpTarget> targets;
  if (const Json* t = snmp.find("targets")) {
    if (!t->isArray()) return Status::Error("snmp.targets: expected an array");
    for (const auto& jt : t->asArray()) {
      if (!jt.isObject()) return Status::Error("snmp.targets: each entry must be an object");
      const int port = jt.get("port", 162);
      if (port <= 0 || port > 65535) return Status::Error("snmp.targets: invalid port");
      SnmpTarget st = SnmpTarget::fromJson(jt);
      if (st.host.empty()) return Status::Error("snmp.targets: empty host");
      targets.push_back(st);
    }
  }
  const bool snmpEnabled = snmp.get("enabled", !targets.empty());
  const std::string enterprise = snmp.get("enterpriseOid", oids::kDefaultEnterprise);
  {
    Oid probe;
    if (!Oid::parse(enterprise, &probe) || probe.size() < 2) return Status::Error("snmp.enterpriseOid: invalid OID '" + enterprise + "'");
  }
  const double hbInterval = snmp.get("heartbeatIntervalSec", 60.0);
  const Json& agentJ = snmp["agent"];
  const bool agentEnabled = agentJ.get("enabled", false);
  SnmpAgent::Options agentOpt;
  {
    const int port = agentJ.get("port", 161);
    if (port < 0 || port > 65535) return Status::Error("snmp.agent.port: invalid port");
    agentOpt.port = uint16_t(port);
    agentOpt.bindAddress = agentJ.get("bindAddress", "0.0.0.0");
    agentOpt.community = agentJ.get("community", "public");
  }

  std::vector<HeartbeatMonitor::Expectation> hbs;
  if (const Json* a = cfg.find("heartbeats")) {
    if (!a->isArray()) return Status::Error("heartbeats: expected an array");
    for (const auto& jh : a->asArray()) {
      HeartbeatMonitor::Expectation e;
      e.key = jh.get("key", "");
      if (e.key.empty()) return Status::Error("heartbeats: entry without key");
      e.timeoutSec = jh.get("timeoutSec", 5.0);
      if (!(e.timeoutSec > 0.0)) return Status::Error("heartbeats: timeoutSec must be > 0 for '" + e.key + "'");
      e.alarmCode = jh.get("alarmCode", "input_loss");
      e.source = jh.get("source", e.key);
      e.message = jh.get("message", "");
      e.severity = severityFromName(jh.get("severity", "error"), Severity::Error);
      e.pid = jh.get("pid", -1);
      e.serviceId = jh.get("serviceId", -1);
      hbs.push_back(e);
    }
  }

  const Json& rep = cfg["reports"];
  const std::string statusFile = rep.get("statusFile", "");
  const double statusInterval = std::max(0.1, rep.get("intervalSec", 5.0));
  const std::string eventLog = rep.get("eventLogCsv", "");
  const int64_t eventLogMax = rep.get("eventLogMaxBytes", int64_t(10 * 1024 * 1024));
  const int maxHist = rep.get("maxEventHistory", 10000);
  if (maxHist < 0) return Status::Error("reports.maxEventHistory must be >= 0");

  const Json& httpJ = cfg["http"];
  const bool httpEnabled = httpJ.get("enabled", false);
  HttpStatusServer::Options httpOpt;
  {
    const int port = httpJ.get("port", 8080);
    if (port < 0 || port > 65535) return Status::Error("http.port: invalid port");
    httpOpt.port = uint16_t(port);
    httpOpt.bindAddress = httpJ.get("bindAddress", "0.0.0.0");
  }

  // ---- apply
  const bool wasRunning = running();
  if (wasRunning) stop();

  switch (rulesMode) {
    case RulesMode::Defaults: rules_.loadDefaults(); break;
    case RulesMode::None: rules_.clear(); break;
    case RulesMode::Custom: rules_.fromJson(*rulesJson); break;
  }
  if (defs) alarms_.loadDefinitions(*defs);

  for (const auto& st : heartbeats_.states()) heartbeats_.remove(st.expectation.key);
  for (const auto& e : hbs) heartbeats_.expect(e);

  snmp_.setEnterpriseOid(enterprise);
  snmp_.setTargets(targets);

  {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = cfg;
    name_ = name;
    // keep dynamically discovered sources that are not part of the new configuration
    std::vector<MonitorSource> merged = sources;
    for (const auto& old : sources_)
      if (old.dynamic && std::none_of(merged.begin(), merged.end(), [&](const MonitorSource& s) { return s.id == old.id; }))
        merged.push_back(old);
    sources_ = std::move(merged);
    snmpEnabled_ = snmpEnabled;
    heartbeatIntervalSec_ = hbInterval;
    agentEnabled_ = agentEnabled;
    agentOptions_ = agentOpt;
    statusFile_ = statusFile;
    statusIntervalSec_ = statusInterval;
    maxEventHistory_ = size_t(maxHist);
    while (history_.size() > maxEventHistory_) history_.pop_front();
    httpEnabled_ = httpEnabled;
    httpOptions_ = httpOpt;
    lastStatusWriteNs_ = 0;
    lastHeartbeatTrapNs_ = 0;
  }
  {
    std::lock_guard<std::mutex> lock(logMutex_);
    if (eventLog != eventLogCsv_ && log_.is_open()) log_.close();
    eventLogCsv_ = eventLog;
    eventLogMaxBytes_ = eventLogMax;
    logOpenFailed_ = false;
  }
  if (wasRunning) return start();
  return Status::Ok();
}

Json MonitorEngine::config() const {
  Json j = defaultConfig();
  std::lock_guard<std::mutex> lock(mutex_);
  j["name"] = name_;
  Json src = Json::array();
  for (const auto& s : sources_)
    if (!s.dynamic) src.push_back(sourceToJson(s));
  j["sources"] = src;
  j["rules"] = rules_.toJson();
  j["alarmDefinitions"] = alarms_.definitionsToJson();
  Json& snmp = j["snmp"];
  snmp["enabled"] = snmpEnabled_;
  Json targets = Json::array();
  for (const auto& t : snmp_.targets()) targets.push_back(t.toJson());
  snmp["targets"] = targets;
  snmp["enterpriseOid"] = snmp_.enterpriseOid().toString();
  snmp["heartbeatIntervalSec"] = heartbeatIntervalSec_;
  Json& agent = snmp["agent"];
  agent["enabled"] = agentEnabled_;
  agent["port"] = int(agentOptions_.port);
  agent["bindAddress"] = agentOptions_.bindAddress;
  agent["community"] = agentOptions_.community;
  Json hbs = Json::array();
  for (const auto& st : heartbeats_.states()) {
    const auto& e = st.expectation;
    Json h = Json::object();
    h["key"] = e.key;
    h["timeoutSec"] = e.timeoutSec;
    h["alarmCode"] = e.alarmCode;
    h["source"] = e.source;
    if (!e.message.empty()) h["message"] = e.message;
    h["severity"] = severityName(e.severity);
    if (e.pid >= 0) h["pid"] = e.pid;
    if (e.serviceId >= 0) h["serviceId"] = e.serviceId;
    hbs.push_back(h);
  }
  j["heartbeats"] = hbs;
  Json& rep = j["reports"];
  rep["statusFile"] = statusFile_;
  rep["intervalSec"] = statusIntervalSec_;
  rep["eventLogCsv"] = eventLogCsv_;
  rep["eventLogMaxBytes"] = static_cast<long long>(eventLogMaxBytes_);
  rep["maxEventHistory"] = static_cast<long long>(maxEventHistory_);
  Json& http = j["http"];
  http["enabled"] = httpEnabled_;
  http["port"] = int(httpOptions_.port);
  http["bindAddress"] = httpOptions_.bindAddress;
  return j;
}

// ---------------------------------------------------------------- lifecycle
Status MonitorEngine::start() {
  if (running_.load()) return Status::Error("monitor engine already running");
  bool httpOn = false, agentOn = false;
  HttpStatusServer::Options httpOpt;
  SnmpAgent::Options agentOpt;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    startedWallNs_ = nowWallNs();
    startedMonoNs_ = nowMonotonicNs();
    lastStatusWriteNs_ = 0;
    lastHeartbeatTrapNs_ = 0;
    httpOn = httpEnabled_;
    httpOpt = httpOptions_;
    agentOn = agentEnabled_;
    agentOpt = agentOptions_;
  }
  snmp_.setSysUpTimeBase(startedMonoNs_);
  if (httpOn) {
    http_ = std::make_unique<HttpStatusServer>();
    http_->setHandler([this](const HttpStatusServer::Request& rq, HttpStatusServer::Response* rs) { return handleHttp(rq, rs); });
    Status st = http_->start(httpOpt);
    if (!st.ok()) {
      http_.reset();
      return Status::Error("HTTP status server: " + st.message());
    }
  }
  if (agentOn) {
    agent_ = std::make_unique<SnmpAgent>();
    Status st = agent_->start(agentOpt);
    if (!st.ok()) {
      agent_.reset();
      if (http_) {
        http_->stop();
        http_.reset();
      }
      return Status::Error("SNMP agent: " + st.message());
    }
    updateAgentValues();
  }
  running_.store(true);
  timer_ = std::thread([this] { timerMain(); });
  MATS_LOG_INFO(kLogComponent, "monitor engine '%s' started", name().c_str());
  return Status::Ok();
}

void MonitorEngine::stop() {
  if (!running_.exchange(false)) return;
  {
    std::lock_guard<std::mutex> lock(timerMutex_);
    timerCv_.notify_all();
  }
  if (timer_.joinable()) timer_.join();
  if (http_) {
    http_->stop();
    http_.reset();
  }
  if (agent_) {
    agent_->stop();
    agent_.reset();
  }
  sendPendingTraps();  // best effort flush of the last changes
  std::string statusFile;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    statusFile = statusFile_;
  }
  if (!statusFile.empty()) writeStatusFile(statusFile);
  {
    std::lock_guard<std::mutex> lock(logMutex_);
    if (log_.is_open()) log_.close();
  }
  MATS_LOG_INFO(kLogComponent, "monitor engine stopped");
}

void MonitorEngine::timerMain() {
  int64_t lastTick = 0;
  while (running_.load()) {
    {
      std::unique_lock<std::mutex> lock(timerMutex_);
      timerCv_.wait_for(lock, std::chrono::milliseconds(250), [this] { return !running_.load() || trapPending_.load(); });
    }
    if (!running_.load()) break;
    const int64_t mono = nowMonotonicNs();
    if (mono - lastTick >= kTickIntervalNs) {
      lastTick = mono;
      tick(0);  // includes sendPendingTraps()
    } else if (trapPending_.load()) {
      sendPendingTraps();
    }
  }
}

// ---------------------------------------------------------------- event intake
std::string MonitorEngine::sourceIdFor(const Event& e, bool* enabled) {
  *enabled = true;
  if (e.source.empty()) return std::string();
  for (const auto& s : sources_)
    if (s.id == e.source) {
      *enabled = s.enabled;
      return s.id;
    }
  for (const auto& s : sources_)
    if ((!s.url.empty() && s.url == e.source) || (!s.name.empty() && s.name == e.source)) {
      *enabled = s.enabled;
      return s.id;
    }
  if (sources_.size() < kMaxDynamicSources) {
    MonitorSource s;
    s.id = e.source;
    s.name = e.source;
    s.dynamic = true;
    sources_.push_back(s);
  }
  return e.source;
}

void MonitorEngine::onEvent(const Event& in) {
  Event e = in;
  if (e.wallTimeNs <= 0) e.wallTimeNs = nowWallNs();
  const bool isAlarmEcho = e.category == "Alarm";
  bool enabled = true;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!isAlarmEcho) {
      // normalise the source to the configured id (events may carry the URL or display name)
      e.source = sourceIdFor(e, &enabled);
      const int sev = std::max(0, std::min(3, int(e.severity)));
      auto count = [&](SourceCounters& c) {
        ++c.events;
        ++c.bySeverity[sev];
        if (e.category == "ETR290.P1") ++c.etr290P1;
        else if (e.category == "ETR290.P2") ++c.etr290P2;
        else if (e.category == "ETR290.P3") ++c.etr290P3;
        ++c.byCategory[e.category];
        ++c.byCode[e.code];
        if (!c.firstEventNs) c.firstEventNs = e.wallTimeNs;
        c.lastEventNs = e.wallTimeNs;
      };
      count(totals_);
      if (!e.source.empty()) count(counters_[e.source]);
    }
    if (maxEventHistory_ > 0) {
      history_.push_back(e);
      while (history_.size() > maxEventHistory_) history_.pop_front();
    }
  }
  logEventCsv(e);
  bus_.onEvent(e);
  // Alarm echoes are never fed back into the rules; disabled sources are counted but raise no alarms.
  if (!isAlarmEcho && enabled) rules_.process(e, alarms_);
}

void MonitorEngine::noteActivity(const std::string& key, int64_t nowNs) {
  const int64_t t = nowNs > 0 ? nowNs : nowWallNs();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    activity_[key] = t;
  }
  heartbeats_.noteActivity(key, t);
}

void MonitorEngine::onAlarmChange(const Alarm& a, AlarmChange change) {
  bool snmpOn = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (change == AlarmChange::Raised) ++alarmsRaised_;
    else if (change == AlarmChange::Cleared) ++alarmsCleared_;
    snmpOn = snmpEnabled_;
  }
  if (change == AlarmChange::Updated || !snmpOn) return;  // no trap storm for repeated raises
  AlarmDefinition def;
  if (!alarms_.definition(a.code, &def)) def = alarms_.defaultDefinition();
  if (!def.snmpEnabled) return;
  {
    std::lock_guard<std::mutex> lock(trapMutex_);
    trapQueue_.push_back({a, change});
    while (trapQueue_.size() > kMaxTrapQueue) {
      trapQueue_.pop_front();
      ++trapsDropped_;
    }
  }
  trapPending_.store(true);
  std::lock_guard<std::mutex> lock(timerMutex_);
  timerCv_.notify_all();
}

void MonitorEngine::sendPendingTraps() {
  std::deque<TrapJob> jobs;
  {
    std::lock_guard<std::mutex> lock(trapMutex_);
    jobs.swap(trapQueue_);
    trapPending_.store(false);
  }
  for (const auto& j : jobs) {
    Status st = snmp_.sendAlarm(j.alarm, j.change);
    if (!st.ok()) {
      {
        std::lock_guard<std::mutex> lock(trapMutex_);
        ++trapsFailed_;
        lastTrapError_ = st.message();
      }
      MATS_LOG_WARN(kLogComponent, "SNMP trap for alarm %s failed: %s", j.alarm.code.c_str(), st.message().c_str());
    }
  }
}

void MonitorEngine::logEventCsv(const Event& e) {
  std::lock_guard<std::mutex> lock(logMutex_);
  if (eventLogCsv_.empty() || logOpenFailed_) return;
  const auto path = toPath(eventLogCsv_);
  if (!log_.is_open()) {
    std::error_code ec;
    const auto sz = std::filesystem::file_size(path, ec);
    logBytes_ = ec ? 0 : int64_t(sz);
    log_.open(path, std::ios::out | std::ios::app | std::ios::binary);
    if (!log_.is_open()) {
      logOpenFailed_ = true;
      MATS_LOG_WARN(kLogComponent, "cannot open event log %s", eventLogCsv_.c_str());
      return;
    }
  }
  std::ostringstream row;
  CsvWriter csv(row);
  if (logBytes_ == 0) csv.row({"time", "source", "category", "code", "severity", "pid", "serviceId", "streamTimeSec", "message"});
  csv.row({formatIso8601(e.wallTimeNs), e.source, e.category, e.code, severityName(e.severity), e.pid >= 0 ? std::to_string(e.pid) : "",
           e.serviceId >= 0 ? std::to_string(e.serviceId) : "", e.streamTimeNs != INT64_MIN ? strf("%.3f", double(e.streamTimeNs) / 1e9) : "",
           e.message});
  const std::string text = row.str();
  log_ << text;
  log_.flush();
  logBytes_ += int64_t(text.size());
  if (eventLogMaxBytes_ > 0 && logBytes_ >= eventLogMaxBytes_) {
    // rotate: <log> -> <log>.1 (previous .1 is replaced)
    log_.close();
    std::error_code ec;
    const auto rotated = toPath(eventLogCsv_ + ".1");
    std::filesystem::remove(rotated, ec);
    std::filesystem::rename(path, rotated, ec);
    if (ec) MATS_LOG_WARN(kLogComponent, "event log rotation failed: %s", ec.message().c_str());
    logBytes_ = 0;  // reopened (with header) on the next event
  }
}

// ---------------------------------------------------------------- queries
std::vector<Event> MonitorEngine::recentEvents(size_t limit, const EventFilter& filter) const {
  std::vector<Event> out;
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
    if (limit && out.size() >= limit) break;
    if (filter.matches(*it)) out.push_back(*it);
  }
  return out;
}

int64_t MonitorEngine::totalEvents() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return totals_.events;
}

double MonitorEngine::uptimeSec() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return double(nowMonotonicNs() - startedMonoNs_) / 1e9;
}

Health MonitorEngine::healthFor(const std::string& sourceId, const SourceCounters* counters, bool enabled,
                                const std::vector<Alarm>& active) const {
  if (!enabled) return Health::Grey;
  bool any = false;
  Severity worst = Severity::Info;
  for (const auto& a : active) {
    if (!belongsTo(a.source, sourceId)) continue;
    any = true;
    if (a.severity > worst) worst = a.severity;
  }
  if (any) return worst >= Severity::Error ? Health::Red : Health::Yellow;
  if ((counters && counters->events > 0) || activity_.count(sourceId)) return Health::Green;
  return Health::Grey;
}

Health MonitorEngine::overallHealthLocked(const std::vector<Alarm>& active) const {
  Health h = (totals_.events > 0 || !activity_.empty()) ? Health::Green : Health::Grey;
  for (const auto& s : sources_) {
    auto it = counters_.find(s.id);
    h = std::max(h, healthFor(s.id, it == counters_.end() ? nullptr : &it->second, s.enabled, active));
  }
  // alarms not attributable to a known source (empty source, heartbeat keys...) still count
  for (const auto& a : active) h = std::max(h, a.severity >= Severity::Error ? Health::Red : Health::Yellow);
  return h;
}

Health MonitorEngine::overallHealth() const {
  const std::vector<Alarm> active = alarms_.activeAlarms();
  std::lock_guard<std::mutex> lock(mutex_);
  return overallHealthLocked(active);
}

Health MonitorEngine::sourceHealth(const std::string& sourceId) const {
  const std::vector<Alarm> active = alarms_.activeAlarms();
  std::lock_guard<std::mutex> lock(mutex_);
  bool enabled = true;
  for (const auto& s : sources_)
    if (s.id == sourceId) enabled = s.enabled;
  auto it = counters_.find(sourceId);
  return healthFor(sourceId, it == counters_.end() ? nullptr : &it->second, enabled, active);
}

std::vector<MonitorSource> MonitorEngine::sources() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return sources_;
}

void MonitorEngine::addSource(const MonitorSource& s) {
  if (s.id.empty()) return;
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& x : sources_)
    if (x.id == s.id) {
      x = s;
      return;
    }
  sources_.push_back(s);
}

bool MonitorEngine::removeSource(const std::string& id) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(sources_.begin(), sources_.end(), [&](const MonitorSource& s) { return s.id == id; });
    if (it == sources_.end()) return false;
    sources_.erase(it);
    counters_.erase(id);
    activity_.erase(id);
  }
  for (const auto& a : alarms_.activeAlarms())
    if (belongsTo(a.source, id)) alarms_.clear(a.code, a.source);
  for (const auto& a : alarms_.pendingAlarms())
    if (belongsTo(a.source, id)) alarms_.clear(a.code, a.source);
  return true;
}

Json MonitorEngine::status() const {
  const std::vector<Alarm> active = alarms_.activeAlarms();
  const size_t pending = alarms_.pendingAlarms().size();
  Json j = Json::object();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const Health overall = overallHealthLocked(active);
    j["name"] = name_;
    j["version"] = MATS_VERSION_STRING;
    j["running"] = running_.load();
    j["time"] = formatIso8601(nowWallNs());
    j["startedAt"] = formatIso8601(startedWallNs_);
    j["uptimeSec"] = double(nowMonotonicNs() - startedMonoNs_) / 1e9;
    j["health"] = healthName(overall);
    j["totals"] = totals_.toJson();
    Json al = Json::object();
    al["activeCount"] = static_cast<long long>(active.size());
    al["pendingCount"] = static_cast<long long>(pending);
    al["raisedTotal"] = static_cast<long long>(alarmsRaised_);
    al["clearedTotal"] = static_cast<long long>(alarmsCleared_);
    Json act = Json::array();
    for (const auto& a : active) act.push_back(a.toJson());
    al["active"] = act;
    j["alarms"] = al;
    Json src = Json::array();
    for (const auto& s : sources_) {
      Json js = sourceToJson(s);
      auto it = counters_.find(s.id);
      const SourceCounters* c = it == counters_.end() ? nullptr : &it->second;
      js["health"] = healthName(healthFor(s.id, c, s.enabled, active));
      int64_t n = 0;
      for (const auto& a : active) n += belongsTo(a.source, s.id) ? 1 : 0;
      js["activeAlarms"] = static_cast<long long>(n);
      js["counters"] = c ? c->toJson() : SourceCounters().toJson();
      auto act2 = activity_.find(s.id);
      if (act2 != activity_.end()) js["lastActivity"] = formatIso8601(act2->second);
      src.push_back(js);
    }
    j["sources"] = src;
    Json sn = Json::object();
    sn["enabled"] = snmpEnabled_;
    sn["enterpriseOid"] = snmp_.enterpriseOid().toString();
    sn["heartbeatIntervalSec"] = heartbeatIntervalSec_;
    j["snmp"] = sn;
  }
  j["heartbeats"] = heartbeats_.toJson();
  Json& sn = j["snmp"];
  Json targets = Json::array();
  for (const auto& t : snmp_.targets()) targets.push_back(t.toJson());
  sn["targets"] = targets;
  const SnmpTrapSender::Stats ss = snmp_.stats();
  Json st = Json::object();
  st["sent"] = static_cast<long long>(ss.sent);
  st["failed"] = static_cast<long long>(ss.failed);
  st["informsAcked"] = static_cast<long long>(ss.informsAcked);
  st["informsTimedOut"] = static_cast<long long>(ss.informsTimedOut);
  {
    std::lock_guard<std::mutex> lock(trapMutex_);
    st["queued"] = static_cast<long long>(trapQueue_.size());
    st["dropped"] = static_cast<long long>(trapsDropped_);
    if (!lastTrapError_.empty()) st["lastError"] = lastTrapError_;
  }
  sn["stats"] = st;
  if (agent_) {
    Json ag = Json::object();
    ag["running"] = agent_->running();
    ag["port"] = int(agent_->port());
    const SnmpAgent::Stats as = agent_->stats();
    ag["requests"] = static_cast<long long>(as.requests);
    ag["responses"] = static_cast<long long>(as.responses);
    ag["badCommunity"] = static_cast<long long>(as.badCommunity);
    ag["malformed"] = static_cast<long long>(as.malformed);
    sn["agent"] = ag;
  }
  if (http_) {
    Json h = Json::object();
    h["running"] = http_->running();
    h["port"] = int(http_->port());
    const HttpStatusServer::Stats hs = http_->stats();
    h["requests"] = static_cast<long long>(hs.requests);
    h["errors"] = static_cast<long long>(hs.errors);
    j["http"] = h;
  }
  return j;
}

// ---------------------------------------------------------------- periodic work
void MonitorEngine::tick(int64_t nowNs) {
  const int64_t t = nowNs > 0 ? nowNs : nowWallNs();
  alarms_.tick(t);
  rules_.tick(t, alarms_);
  heartbeats_.tick(t);
  sendPendingTraps();

  std::string statusFile;
  bool writeStatus = false, sendHb = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    statusFile = statusFile_;
    if (!statusFile_.empty() && (lastStatusWriteNs_ == 0 || t - lastStatusWriteNs_ >= secToNs(statusIntervalSec_))) {
      writeStatus = true;
      lastStatusWriteNs_ = t;
    }
    if (snmpEnabled_ && heartbeatIntervalSec_ > 0.0) {
      if (lastHeartbeatTrapNs_ == 0) {
        lastHeartbeatTrapNs_ = t;  // first heartbeat one interval after start
      } else if (t - lastHeartbeatTrapNs_ >= secToNs(heartbeatIntervalSec_)) {
        sendHb = true;
        lastHeartbeatTrapNs_ = t;
      }
    }
  }
  if (writeStatus) {
    Status st = writeStatusFile(statusFile);
    if (!st.ok()) MATS_LOG_WARN(kLogComponent, "%s", st.message().c_str());
  }
  if (sendHb) {
    const Health h = overallHealth();
    std::string name;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      name = name_;
    }
    Status st = snmp_.sendHeartbeat(int(alarms_.activeCount()), mibStatus(h), name);
    if (!st.ok()) MATS_LOG_WARN(kLogComponent, "SNMP heartbeat failed: %s", st.message().c_str());
  }
  updateAgentValues();
}

void MonitorEngine::updateAgentValues() {
  if (!agent_) return;
  const MatsMib& mib = snmp_.mib();
  const Health h = overallHealth();
  std::string name;
  size_t nSources = 0;
  int64_t upNs = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    name = name_;
    nSources = sources_.size();
    upNs = nowMonotonicNs() - startedMonoNs_;
  }
  agent_->setValue(mib.systemStatus().child(0), ber::Value::integer(mibStatus(h)));
  agent_->setValue(mib.activeAlarmCount().child(0), ber::Value::gauge32(clampU32(int64_t(alarms_.activeCount()))));
  agent_->setValue(mib.uptime().child(0), ber::Value::timeTicks(uint32_t((upNs / 10000000) & 0xFFFFFFFF)));
  agent_->setValue(mib.version().child(0), ber::Value::octetString(MATS_VERSION_STRING));
  if (!agent_->value(mib.inputBitrate().child(0), nullptr)) agent_->setValue(mib.inputBitrate().child(0), ber::Value::gauge32(0));
  agent_->setValue(mib.sourceCount().child(0), ber::Value::gauge32(clampU32(int64_t(nSources))));
  agent_->setValue(mib.name().child(0), ber::Value::octetString(name));
}

Status MonitorEngine::writeStatusFile(const std::string& path) const {
  if (path.empty()) return Status::Error("status file path is empty");
  const std::string text = status().dump(2);
  const auto target = toPath(path);
  const auto tmp = toPath(path + ".tmp");
  {
    std::ofstream f(tmp, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!f) return Status::Error("cannot write status file " + path + ".tmp");
    f << text << "\n";
    if (!f) return Status::Error("write error on " + path + ".tmp");
  }
  std::error_code ec;
  std::filesystem::rename(tmp, target, ec);  // atomic replace on POSIX, MoveFileEx(REPLACE_EXISTING) on Windows
  if (ec) {
    std::filesystem::remove(target, ec);
    ec.clear();
    std::filesystem::rename(tmp, target, ec);
    if (ec) return Status::Error("cannot replace status file " + path + ": " + ec.message());
  }
  return Status::Ok();
}

// ---------------------------------------------------------------- HTTP API
std::string MonitorEngine::metricsText() const {
  const Json st = status();
  std::string o;
  o += "# HELP mats_health Overall health (0 grey/unknown, 1 green, 2 yellow, 3 red)\n# TYPE mats_health gauge\n";
  const std::string h = st.get("health", "grey");
  o += strf("mats_health %d\n", h == "green" ? 1 : h == "yellow" ? 2 : h == "red" ? 3 : 0);
  o += "# TYPE mats_uptime_seconds gauge\n";
  o += strf("mats_uptime_seconds %.3f\n", st.get("uptimeSec", 0.0));
  const Json& al = st["alarms"];
  o += "# TYPE mats_active_alarms gauge\n";
  o += strf("mats_active_alarms %lld\n", static_cast<long long>(al.get("activeCount", int64_t(0))));
  o += "# TYPE mats_alarms_raised_total counter\n";
  o += strf("mats_alarms_raised_total %lld\n", static_cast<long long>(al.get("raisedTotal", int64_t(0))));
  o += "# TYPE mats_alarms_cleared_total counter\n";
  o += strf("mats_alarms_cleared_total %lld\n", static_cast<long long>(al.get("clearedTotal", int64_t(0))));
  o += "# TYPE mats_events_total counter\n";
  for (const auto& s : st["sources"].asArray()) {
    const std::string id = promLabel(s.get("id", ""));
    const Json& bySev = s["counters"]["bySeverity"];
    for (const auto& kv : bySev.asObject())
      o += strf("mats_events_total{source=\"%s\",severity=\"%s\"} %lld\n", id.c_str(), kv.first.c_str(),
                static_cast<long long>(kv.second.asInt64()));
  }
  o += "# TYPE mats_source_health gauge\n";
  for (const auto& s : st["sources"].asArray()) {
    const std::string sh = s.get("health", "grey");
    o += strf("mats_source_health{source=\"%s\"} %d\n", promLabel(s.get("id", "")).c_str(),
              sh == "green" ? 1 : sh == "yellow" ? 2 : sh == "red" ? 3 : 0);
  }
  return o;
}

bool MonitorEngine::handleHttp(const HttpStatusServer::Request& req, HttpStatusServer::Response* resp) {
  auto json = [&](const Json& j) {
    resp->status = 200;
    resp->contentType = "application/json; charset=utf-8";
    resp->body = j.dump(2);
    return true;
  };
  auto param = [&](const char* k) -> std::string {
    auto it = req.params.find(k);
    return it == req.params.end() ? std::string() : it->second;
  };
  const std::string& p = req.path;
  if (p == "/" || p == "/index.html" || p == "/dashboard") {
    resp->status = 200;
    resp->contentType = "text/html; charset=utf-8";
    resp->body = dashboardHtml();
    return true;
  }
  if (p == "/api/status" || p == "/status.json") return json(status());
  if (p == "/api/health") {
    Json j = Json::object();
    j["health"] = healthName(overallHealth());
    j["activeAlarms"] = static_cast<long long>(alarms_.activeCount());
    return json(j);
  }
  if (p == "/api/alarms") return json(alarms_.toJson());
  if (p == "/api/alarms/active") {
    Json a = Json::array();
    for (const auto& al : alarms_.activeAlarms()) a.push_back(al.toJson());
    return json(a);
  }
  if (p == "/api/alarms/history") {
    const std::string lim = param("limit");
    const size_t limit = lim.empty() ? 100 : size_t(std::max(0, std::atoi(lim.c_str())));
    Json a = Json::array();
    for (const auto& al : alarms_.history(limit)) a.push_back(al.toJson());
    return json(a);
  }
  if (p == "/api/events") {
    EventFilter f;
    f.source = param("source");
    f.category = param("category");
    f.code = param("code");
    if (!param("minSeverity").empty()) f.minSeverity = severityFromName(param("minSeverity"), Severity::Info);
    if (!param("pid").empty()) f.pid = int(std::strtol(param("pid").c_str(), nullptr, 0));
    const std::string lim = param("limit");
    const size_t limit = lim.empty() ? 100 : size_t(std::max(0, std::atoi(lim.c_str())));
    Json a = Json::array();
    for (const auto& e : recentEvents(limit, f)) a.push_back(e.toJson());
    return json(a);
  }
  if (p == "/api/sources") return json(status()["sources"]);
  if (p == "/api/heartbeats") return json(heartbeats_.toJson());
  if (p == "/api/rules") return json(rules_.toJson());
  if (p == "/api/config") return json(config());
  if (p == "/metrics") {
    resp->status = 200;
    resp->contentType = "text/plain; version=0.0.4; charset=utf-8";
    resp->body = metricsText();
    return true;
  }
  return false;
}

std::string MonitorEngine::dashboardHtml() const {
  std::string title;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    title = htmlEscape(name_);
  }
  std::string html = R"HTML(<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>@TITLE@</title>
<meta name="viewport" content="width=device-width, initial-scale=1">
<style>
body{font-family:Segoe UI,Arial,sans-serif;margin:0;background:#1e1e22;color:#ddd}
header{padding:10px 16px;background:#2b2b31;display:flex;align-items:center;gap:16px}
h1{font-size:18px;margin:0}h2{font-size:15px;margin:16px 16px 6px}
.badge{padding:3px 10px;border-radius:10px;font-weight:bold;color:#111}
.green{background:#3c3}.yellow{background:#ec3}.red{background:#e44}.grey{background:#888}
table{border-collapse:collapse;margin:0 16px;width:calc(100% - 32px);font-size:13px}
th,td{border-bottom:1px solid #333;padding:4px 6px;text-align:left}th{color:#aaa}
.sev-critical,.sev-error{color:#f66}.sev-warning{color:#ec3}.sev-info{color:#8bd}
#meta{font-size:12px;color:#999}
</style></head><body>
<header><h1>@TITLE@</h1><span id="health" class="badge grey">?</span><span id="meta"></span></header>
<h2>Sources</h2><table id="sources"><thead><tr><th>Source</th><th>Health</th><th>Active alarms</th><th>Events</th><th>Errors</th><th>Last event</th></tr></thead><tbody></tbody></table>
<h2>Active alarms</h2><table id="alarms"><thead><tr><th>Since</th><th>Severity</th><th>Source</th><th>Code</th><th>Count</th><th>Message</th></tr></thead><tbody></tbody></table>
<h2>Recent events</h2><table id="events"><thead><tr><th>Time</th><th>Severity</th><th>Source</th><th>Category</th><th>Code</th><th>Message</th></tr></thead><tbody></tbody></table>
<script>
function esc(s){return String(s===undefined||s===null?'':s).replace(/[&<>"']/g,function(c){return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c];});}
function rows(id,list,f){document.querySelector('#'+id+' tbody').innerHTML=list.map(f).join('');}
function refresh(){
 fetch('/api/status').then(function(r){return r.json();}).then(function(s){
  var h=document.getElementById('health');h.className='badge '+s.health;h.textContent=s.health.toUpperCase();
  document.getElementById('meta').textContent='up '+Math.round(s.uptimeSec)+' s, '+s.totals.events+' events, '+s.alarms.activeCount+' active alarms';
  rows('sources',s.sources,function(x){var c=x.counters,e=(c.bySeverity.error||0)+(c.bySeverity.critical||0);
   return '<tr><td>'+esc(x.name)+'</td><td><span class="badge '+esc(x.health)+'">'+esc(x.health)+'</span></td><td>'+x.activeAlarms+'</td><td>'+c.events+'</td><td>'+e+'</td><td>'+esc(c.lastEvent)+'</td></tr>';});
  rows('alarms',s.alarms.active,function(a){return '<tr><td>'+esc(a.raisedAt)+'</td><td class="sev-'+esc(a.severity)+'">'+esc(a.severity)+'</td><td>'+esc(a.source)+'</td><td>'+esc(a.code)+'</td><td>'+a.count+'</td><td>'+esc(a.message)+'</td></tr>';});
 }).catch(function(){var h=document.getElementById('health');h.className='badge grey';h.textContent='OFFLINE';});
 fetch('/api/events?limit=50').then(function(r){return r.json();}).then(function(ev){
  rows('events',ev,function(e){return '<tr><td>'+esc(e.time||e.wallTime)+'</td><td class="sev-'+esc(e.severity)+'">'+esc(e.severity)+'</td><td>'+esc(e.source)+'</td><td>'+esc(e.category)+'</td><td>'+esc(e.code)+'</td><td>'+esc(e.message)+'</td></tr>';});
 }).catch(function(){});
}
refresh();setInterval(refresh,2000);
</script></body></html>
)HTML";
  return replaceAll(html, "@TITLE@", title);
}

}  // namespace monitor
}  // namespace mats
