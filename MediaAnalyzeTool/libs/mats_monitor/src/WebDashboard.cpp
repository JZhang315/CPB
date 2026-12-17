#include "mats/monitor/WebDashboard.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"
#include "mats/monitor/MonitorEngine.h"

namespace mats {
namespace monitor {

namespace {
constexpr int64_t kNsPerMs = 1000000;

bool belongsTo(const std::string& alarmSource, const std::string& inputId) {
  if (alarmSource == inputId) return true;
  return alarmSource.size() > inputId.size() && alarmSource.compare(0, inputId.size(), inputId) == 0 &&
         alarmSource[inputId.size()] == '#';
}

std::string inputOfAlarmSource(const std::string& src) {
  const size_t hash = src.rfind('#');
  return hash == std::string::npos ? src : src.substr(0, hash);
}

// Dashboard category chip of an alarm: QoS / ETR290 / Video / Audio / SI / System.
std::string chipFor(const Alarm& a) {
  const std::string cat = a.details.get("eventCategory", "");
  if (startsWith(cat, "ETR290")) return "ETR290";
  if (cat == "QoS") return "QoS";
  if (cat == "Video") return "Video";
  if (cat == "Audio" || cat == "Loudness") return "Audio";
  if (cat == "PSI" || cat == "SI" || cat == "SCTE35" || cat == "PSIP") return "SI";
  if (cat.empty() && endsWith(a.code, "_loss")) return "QoS";  // heartbeat / input loss
  return "System";
}

std::string stateOf(bool any, Severity worst) {
  if (!any) return "ok";
  return worst >= Severity::Error ? "alarm" : "warning";
}

// "ok" < "warning" < "alarm"
int stateRank(const std::string& s) { return s == "alarm" ? 2 : (s == "warning" ? 1 : 0); }

double finiteOr(double v, double def) { return std::isfinite(v) ? v : def; }

const std::string& paramOf(const HttpStatusServer::Request& req, const char* k) {
  static const std::string empty;
  auto it = req.params.find(k);
  return it == req.params.end() ? empty : it->second;
}

bool setJson(HttpStatusServer::Response* resp, const Json& j, int status = 200) {
  resp->status = status;
  resp->contentType = "application/json; charset=utf-8";
  resp->body = j.dump();
  return true;
}

bool setError(HttpStatusServer::Response* resp, int status, const std::string& msg) {
  Json j = Json::object();
  j["error"] = msg;
  return setJson(resp, j, status);
}
}  // namespace

// ---------------------------------------------------------------- plain data
Json DashboardInput::toJson() const {
  Json j = Json::object();
  j["id"] = id;
  j["name"] = name;
  j["tuning"] = tuning;
  j["type"] = type;
  j["title"] = tuning.empty() ? name : name + " (" + tuning + ")";
  return j;
}

Json DashboardService::toJson() const {
  Json j = Json::object();
  j["key"] = key;
  j["inputId"] = inputId;
  j["serviceId"] = serviceId;
  j["name"] = name;
  j["provider"] = provider;
  j["type"] = type;
  Json p = Json::array();
  for (const auto& x : pids) {
    Json jp = Json::object();
    jp["pid"] = x.pid;
    jp["type"] = x.type;
    p.push_back(jp);
  }
  j["pids"] = p;
  j["width"] = width;
  j["height"] = height;
  j["videoCodec"] = videoCodec;
  j["bitrateBps"] = bitrateBps;
  return j;
}

Json WebDashboard::Options::toJson() const {
  Json j = Json::object();
  j["bindAddress"] = bindAddress;
  j["port"] = int(port);
  j["siteName"] = siteName;
  j["pollIntervalMs"] = pollIntervalMs;
  j["vqCapacity"] = static_cast<long long>(vqCapacity);
  j["etrRecentSec"] = etrRecentSec;
  j["loudnessTarget"] = loudnessTarget;
  j["loudnessTolerance"] = loudnessTolerance;
  j["truePeakMax"] = truePeakMax;
  j["lraMax"] = lraMax;
  j["allowSetupPost"] = allowSetupPost;
  j["setupTokenRequired"] = !setupToken.empty();
  return j;
}

const std::vector<std::pair<std::string, int>>& WebDashboard::etr290Checks() {
  // ETR 290 (TR 101 290) check names as emitted by mats::ts::Etr290Checker
  static const std::vector<std::pair<std::string, int>> k = {
      {"TS_sync_loss", 1}, {"Sync_byte_error", 1}, {"PAT_error", 1}, {"PAT_error_2", 1}, {"Continuity_count_error", 1},
      {"PMT_error", 1}, {"PMT_error_2", 1}, {"PID_error", 1}, {"Transport_error", 2}, {"CRC_error", 2}, {"PCR_error", 2},
      {"PCR_repetition_error", 2}, {"PCR_discontinuity_indicator_error", 2}, {"PCR_accuracy_error", 2}, {"PTS_error", 2},
      {"CAT_error", 2}, {"NIT_error", 3}, {"NIT_actual_error", 3}, {"NIT_other_error", 3}, {"SI_repetition_error", 3},
      {"Buffer_error", 3}, {"Unreferenced_PID", 3}, {"SDT_error", 3}, {"SDT_actual_error", 3}, {"SDT_other_error", 3},
      {"EIT_error", 3}, {"EIT_actual_error", 3}, {"EIT_other_error", 3}, {"EIT_PF_error", 3}, {"RST_error", 3}, {"TDT_error", 3},
      {"Empty_buffer_error", 3}, {"Data_delay_error", 3}};
  return k;
}

// ---------------------------------------------------------------- lifecycle
WebDashboard::WebDashboard(MonitorEngine* engine) : engine_(engine) {
  if (engine_) busListener_ = engine_->eventBus().addListener([this](const Event& e) { onEvent(e); });
}

WebDashboard::~WebDashboard() {
  stop();
  if (engine_) engine_->eventBus().removeListener(busListener_);
}

void WebDashboard::setOptions(const Options& o) {
  std::lock_guard<std::mutex> lock(mutex_);
  opt_ = o;
  if (opt_.vqCapacity == 0) opt_.vqCapacity = 1;
  for (auto& kv : vq_)
    while (kv.second.samples.size() > opt_.vqCapacity) kv.second.samples.pop_front();
}

WebDashboard::Options WebDashboard::options() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return opt_;
}

Status WebDashboard::start(const Options& o) {
  setOptions(o);
  return start();
}

Status WebDashboard::start() {
  if (http_ && http_->running()) return Status::Error("dashboard already running");
  const Options o = options();
  HttpStatusServer::Options ho;
  ho.bindAddress = o.bindAddress;
  ho.port = o.port;
  ho.workerThreads = o.workerThreads;
  ho.allowPost = o.allowSetupPost;
  ho.maxRequestBytes = 256 * 1024;  // setup POST bodies
  http_ = std::make_unique<HttpStatusServer>();
  http_->setHandler([this](const HttpStatusServer::Request& rq, HttpStatusServer::Response* rs) { return handleHttp(rq, rs); });
  Status st = http_->start(ho);
  if (!st.ok()) {
    http_.reset();
    return Status::Error("web dashboard: " + st.message());
  }
  return Status::Ok();
}

void WebDashboard::stop() {
  if (http_) {
    http_->stop();
    http_.reset();
  }
}

bool WebDashboard::running() const { return http_ && http_->running(); }
uint16_t WebDashboard::port() const { return http_ ? http_->port() : 0; }

// ---------------------------------------------------------------- producers
void WebDashboard::setInput(const DashboardInput& in) {
  if (in.id.empty()) return;
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto& x : inputs_)
    if (x.id == in.id) {
      x = in;
      return;
    }
  inputs_.push_back(in);
}

void WebDashboard::removeInput(const std::string& id) {
  std::lock_guard<std::mutex> lock(mutex_);
  inputs_.erase(std::remove_if(inputs_.begin(), inputs_.end(), [&](const DashboardInput& x) { return x.id == id; }), inputs_.end());
  etr_.erase(id);
}

void WebDashboard::setService(const DashboardService& s) {
  if (s.key.empty()) return;
  std::lock_guard<std::mutex> lock(mutex_);
  if (!services_.count(s.key)) serviceOrder_.push_back(s.key);
  services_[s.key] = s;
}

void WebDashboard::removeService(const std::string& key) {
  std::lock_guard<std::mutex> lock(mutex_);
  services_.erase(key);
  serviceOrder_.erase(std::remove(serviceOrder_.begin(), serviceOrder_.end(), key), serviceOrder_.end());
  thumbs_.erase(key);
  vq_.erase(key);
  for (auto it = loudness_.begin(); it != loudness_.end();)
    it = it->second.serviceKey == key ? loudness_.erase(it) : std::next(it);
}

void WebDashboard::setServiceVideo(const std::string& key, int width, int height, const std::string& codec, double bitrateBps) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = services_.find(key);
  if (it == services_.end()) return;
  it->second.width = width;
  it->second.height = height;
  if (!codec.empty()) it->second.videoCodec = codec;
  it->second.bitrateBps = bitrateBps;
}

void WebDashboard::setThumbnail(const std::string& serviceKey, std::string jpegBytes, int64_t timeNs) {
  if (serviceKey.empty()) return;
  auto data = std::make_shared<const std::string>(std::move(jpegBytes));
  std::lock_guard<std::mutex> lock(mutex_);
  if (data->size() > opt_.maxThumbnailBytes) return;
  Thumb& t = thumbs_[serviceKey];
  t.jpeg = std::move(data);
  t.timeNs = timeNs > 0 ? timeNs : nowWallNs();
}

void WebDashboard::pushVideoQuality(const std::string& serviceKey, const VideoQualitySample& s) {
  if (serviceKey.empty()) return;
  VideoQualitySample x = s;
  if (x.timeNs <= 0) x.timeNs = nowWallNs();
  std::lock_guard<std::mutex> lock(mutex_);
  auto& q = vq_[serviceKey].samples;
  q.push_back(x);
  while (q.size() > opt_.vqCapacity) q.pop_front();
  auto it = services_.find(serviceKey);
  if (it != services_.end() && x.bitrateBps > 0) it->second.bitrateBps = x.bitrateBps;
}

void WebDashboard::pushVideoQuality(const std::string& serviceKey, int64_t timeNs, double blocking, double blurring, double ringing,
                                    double bitrateBps) {
  VideoQualitySample s;
  s.timeNs = timeNs;
  s.blocking = blocking;
  s.blurring = blurring;
  s.ringing = ringing;
  s.bitrateBps = bitrateBps;
  pushVideoQuality(serviceKey, s);
}

void WebDashboard::pushLoudness(const LoudnessReading& r) {
  if (r.serviceKey.empty()) return;
  LoudnessReading x = r;
  if (x.timeNs <= 0) x.timeNs = nowWallNs();
  std::lock_guard<std::mutex> lock(mutex_);
  loudness_[r.serviceKey + "|" + std::to_string(r.pid)] = x;
}

void WebDashboard::onEvent(const Event& e) {
  if (!startsWith(e.category, "ETR290.P") || e.category.size() < 9) return;
  const int prio = e.category[8] - '0';
  if (prio < 1 || prio > 3) return;
  std::lock_guard<std::mutex> lock(mutex_);
  EtrCounter& c = etr_[e.source][e.code];
  c.priority = prio;
  ++c.count;
  c.lastNs = e.wallTimeNs > 0 ? e.wallTimeNs : nowWallNs();
  c.lastMessage = e.message;
}

// ---------------------------------------------------------------- read side
std::string WebDashboard::inputName(const std::string& id) const {
  for (const auto& in : inputs_)
    if (in.id == id) return in.tuning.empty() ? in.name : in.name + " (" + in.tuning + ")";
  return id;
}

std::vector<DashboardInput> WebDashboard::allInputsLocked(const std::vector<MonitorSource>& engineSources) const {
  std::vector<DashboardInput> v = inputs_;
  for (const auto& s : engineSources) {
    if (std::any_of(v.begin(), v.end(), [&](const DashboardInput& x) { return x.id == s.id; })) continue;
    DashboardInput in;
    in.id = s.id;
    in.name = s.name.empty() ? s.id : s.name;
    in.tuning = s.url == s.id ? std::string() : s.url;
    in.type = s.dynamic ? "dynamic" : "";
    v.push_back(in);
  }
  // inputs only known from services
  for (const auto& key : serviceOrder_) {
    const auto& svc = services_.at(key);
    if (svc.inputId.empty() || std::any_of(v.begin(), v.end(), [&](const DashboardInput& x) { return x.id == svc.inputId; })) continue;
    DashboardInput in;
    in.id = svc.inputId;
    in.name = svc.inputId;
    v.push_back(in);
  }
  return v;
}

std::string WebDashboard::serviceStateLocked(const DashboardService& s, const std::vector<Alarm>& active) const {
  bool any = false;
  Severity worst = Severity::Info;
  for (const auto& a : active) {
    if (!belongsTo(a.source, s.inputId)) continue;
    bool mine = s.serviceId >= 0 && a.serviceId == s.serviceId;
    if (!mine && a.pid >= 0)
      for (const auto& p : s.pids) mine = mine || p.pid == a.pid;
    if (!mine) continue;
    any = true;
    if (a.severity > worst) worst = a.severity;
  }
  return stateOf(any, worst);
}

Json WebDashboard::statusJson() const {
  Json j = engine_ ? engine_->status() : Json::object();
  std::lock_guard<std::mutex> lock(mutex_);
  if (!engine_) {
    j["health"] = "grey";
    j["time"] = formatIso8601(nowWallNs());
  }
  j["product"] = "MATS Monitor";
  j["site"] = opt_.siteName;
  j["pollIntervalMs"] = opt_.pollIntervalMs;
  j["serverTimeMs"] = static_cast<long long>(nowWallNs() / kNsPerMs);
  j["serviceCount"] = static_cast<long long>(services_.size());
  j["thumbnailCount"] = static_cast<long long>(thumbs_.size());
  return j;
}

Json WebDashboard::inputsJson() const {
  std::vector<Alarm> active;
  std::vector<MonitorSource> sources;
  std::map<std::string, Health> health;
  if (engine_) {
    active = engine_->alarms().activeAlarms();
    sources = engine_->sources();
    for (const auto& s : sources) health[s.id] = engine_->sourceHealth(s.id);
  }
  std::lock_guard<std::mutex> lock(mutex_);
  Json arr = Json::array();
  for (const auto& in : allInputsLocked(sources)) {
    Json j = in.toJson();
    bool any = false;
    Severity worst = Severity::Info;
    int64_t n = 0;
    for (const auto& a : active)
      if (belongsTo(a.source, in.id)) {
        any = true;
        ++n;
        if (a.severity > worst) worst = a.severity;
      }
    std::string state = stateOf(any, worst);
    auto h = health.find(in.id);
    if (!any && h != health.end() && h->second == Health::Grey) state = "unknown";
    Json svcs = Json::array();
    bool hasServices = false;
    for (const auto& key : serviceOrder_) {
      const DashboardService& s = services_.at(key);
      if (s.inputId != in.id) continue;
      hasServices = true;
      Json js = Json::object();
      js["key"] = s.key;
      js["serviceId"] = s.serviceId;
      js["name"] = s.name;
      js["type"] = s.type;
      const std::string ss = serviceStateLocked(s, active);
      js["state"] = ss;
      if (state != "unknown" && stateRank(ss) > stateRank(state)) state = ss;
      svcs.push_back(js);
    }
    if (state == "unknown" && (hasServices || etr_.count(in.id))) state = "ok";
    j["state"] = state;
    j["activeAlarms"] = static_cast<long long>(n);
    j["services"] = svcs;
    arr.push_back(j);
  }
  return arr;
}

Json WebDashboard::servicesJson() const {
  std::vector<Alarm> active;
  if (engine_) active = engine_->alarms().activeAlarms();
  std::lock_guard<std::mutex> lock(mutex_);
  Json arr = Json::array();
  for (const auto& key : serviceOrder_) {
    const DashboardService& s = services_.at(key);
    Json j = s.toJson();
    j["input"] = inputName(s.inputId);
    j["state"] = serviceStateLocked(s, active);
    auto t = thumbs_.find(key);
    j["hasThumb"] = t != thumbs_.end();
    if (t != thumbs_.end()) j["thumbTimeMs"] = static_cast<long long>(t->second.timeNs / kNsPerMs);
    j["hasVq"] = vq_.count(key) > 0;
    arr.push_back(j);
  }
  return arr;
}

Json WebDashboard::alarmsJson(int64_t sinceMs, size_t limit) const {
  if (limit == 0) limit = 500;
  std::vector<Alarm> hist;
  if (engine_) hist = engine_->alarms().history(std::max<size_t>(limit, 1000));
  std::lock_guard<std::mutex> lock(mutex_);
  Json arr = Json::array();
  for (const auto& a : hist) {
    const int64_t lastChange = std::max(a.lastSeenAt, a.clearedAt);
    if (sinceMs > 0 && lastChange / kNsPerMs < sinceMs) continue;
    const std::string inputId = inputOfAlarmSource(a.source);
    Json j = Json::object();
    j["id"] = static_cast<long long>(a.id);
    const int64_t start = a.raisedAt ? a.raisedAt : a.firstSeenAt;
    j["date"] = formatLocalTime(start);
    j["dateMs"] = static_cast<long long>(start / kNsPerMs);
    j["inputId"] = inputId;
    j["input"] = inputName(inputId);
    // service name: by program number, else by PID membership
    std::string svcName, pidType;
    for (const auto& key : serviceOrder_) {
      const DashboardService& s = services_.at(key);
      if (s.inputId != inputId) continue;
      bool pidMatch = false;
      for (const auto& p : s.pids)
        if (a.pid >= 0 && p.pid == a.pid) {
          pidMatch = true;
          pidType = p.type;
        }
      if ((a.serviceId >= 0 && s.serviceId == a.serviceId) || pidMatch) {
        svcName = s.name;
        if (pidMatch) break;
      }
    }
    j["service"] = svcName.empty() && a.serviceId >= 0 ? strf("Program %05d", a.serviceId) : svcName;
    j["serviceId"] = a.serviceId;
    j["pid"] = a.pid;
    j["pidType"] = a.pid >= 0 ? (pidType.empty() ? strf("%04d", a.pid) : strf("%04d - %s", a.pid, pidType.c_str())) : std::string();
    j["category"] = chipFor(a);
    j["alarm"] = a.code;
    j["severity"] = severityName(a.severity);
    j["details"] = a.message;
    j["count"] = static_cast<long long>(a.count);
    j["active"] = a.state == AlarmState::Active;
    j["acknowledged"] = a.acknowledged;
    j["end"] = a.clearedAt ? formatLocalTime(a.clearedAt) : std::string();
    j["endMs"] = static_cast<long long>(a.clearedAt / kNsPerMs);
    arr.push_back(j);
    if (arr.size() >= limit) break;
  }
  return arr;
}

Json WebDashboard::etr290Json(const std::string& inputId) const {
  std::vector<MonitorSource> sources;
  if (engine_) sources = engine_->sources();
  std::lock_guard<std::mutex> lock(mutex_);
  const int64_t now = nowWallNs();
  const int64_t recent = int64_t(opt_.etrRecentSec * 1e9);
  auto one = [&](const std::string& id) {
    Json j = Json::object();
    j["id"] = id;
    j["input"] = inputName(id);
    auto it = etr_.find(id);
    static const std::map<std::string, EtrCounter> kEmpty;
    const auto& counters = it == etr_.end() ? kEmpty : it->second;
    j["seen"] = it != etr_.end();
    Json prios = Json::array();
    for (int p = 1; p <= 3; ++p) {
      Json jp = Json::object();
      jp["priority"] = p;
      Json checks = Json::array();
      std::string worst = "green";
      auto add = [&](const std::string& code, const EtrCounter* c) {
        Json jc = Json::object();
        jc["code"] = code;
        jc["count"] = static_cast<long long>(c ? c->count : 0);
        std::string led = "green";
        if (c && c->count > 0) led = (now - c->lastNs <= recent) ? "red" : "amber";
        jc["state"] = led;
        if (c && c->lastNs) {
          jc["last"] = formatLocalTime(c->lastNs);
          jc["message"] = c->lastMessage;
        }
        if (led == "red" || (led == "amber" && worst == "green")) worst = led;
        checks.push_back(jc);
      };
      for (const auto& chk : etr290Checks()) {
        if (chk.second != p) continue;
        auto c = counters.find(chk.first);
        add(chk.first, c == counters.end() ? nullptr : &c->second);
      }
      for (const auto& kv : counters) {  // codes outside the standard list
        if (kv.second.priority != p) continue;
        const bool known = std::any_of(etr290Checks().begin(), etr290Checks().end(), [&](const std::pair<std::string, int>& x) { return x.first == kv.first; });
        if (!known) add(kv.first, &kv.second);
      }
      jp["state"] = worst;
      jp["checks"] = checks;
      prios.push_back(jp);
    }
    j["priorities"] = prios;
    return j;
  };
  if (!inputId.empty()) return one(inputId);
  Json arr = Json::array();
  std::vector<std::string> ids;
  for (const auto& in : allInputsLocked(sources)) ids.push_back(in.id);
  for (const auto& kv : etr_)
    if (std::find(ids.begin(), ids.end(), kv.first) == ids.end()) ids.push_back(kv.first);
  for (const auto& id : ids) arr.push_back(one(id));
  return arr;
}

Json WebDashboard::vqJson(const std::string& serviceKey, int64_t sinceMs) const {
  std::lock_guard<std::mutex> lock(mutex_);
  Json j = Json::object();
  j["key"] = serviceKey;
  auto s = services_.find(serviceKey);
  if (s != services_.end()) {
    j["name"] = s->second.name;
    j["input"] = inputName(s->second.inputId);
    j["width"] = s->second.width;
    j["height"] = s->second.height;
    j["videoCodec"] = s->second.videoCodec;
    j["bitrateBps"] = s->second.bitrateBps;
    int vpid = -1;
    for (const auto& p : s->second.pids)
      if (vpid < 0 && startsWith(toLower(p.type), "video")) vpid = p.pid;
    j["videoPid"] = vpid;
  } else {
    j["name"] = serviceKey;
  }
  j["hasThumb"] = thumbs_.count(serviceKey) > 0;
  Json samples = Json::array();
  auto it = vq_.find(serviceKey);
  if (it != vq_.end() && !it->second.samples.empty()) {
    const auto& q = it->second.samples;
    double mn[3] = {1e300, 1e300, 1e300}, mx[3] = {-1e300, -1e300, -1e300};
    for (const auto& x : q) {
      const double v[3] = {x.blocking, x.blurring, x.ringing};
      for (int i = 0; i < 3; ++i) {
        mn[i] = std::min(mn[i], v[i]);
        mx[i] = std::max(mx[i], v[i]);
      }
      if (sinceMs > 0 && x.timeNs / kNsPerMs <= sinceMs) continue;
      Json row = Json::array();
      row.push_back(static_cast<long long>(x.timeNs / kNsPerMs));
      row.push_back(finiteOr(x.blocking, 0.0));
      row.push_back(finiteOr(x.blurring, 0.0));
      row.push_back(finiteOr(x.ringing, 0.0));
      row.push_back(finiteOr(x.bitrateBps, 0.0));
      samples.push_back(row);
    }
    const auto& last = q.back();
    const char* names[3] = {"blocking", "blurring", "ringing"};
    const double cur[3] = {last.blocking, last.blurring, last.ringing};
    Json actual = Json::object();
    for (int i = 0; i < 3; ++i) {
      Json g = Json::object();
      g["value"] = finiteOr(cur[i], 0.0);
      g["min"] = finiteOr(mn[i], 0.0);
      g["max"] = finiteOr(mx[i], 0.0);
      actual[names[i]] = g;
    }
    actual["bitrateBps"] = finiteOr(last.bitrateBps, 0.0);
    actual["timeMs"] = static_cast<long long>(last.timeNs / kNsPerMs);
    j["actual"] = actual;
    j["sampleCount"] = static_cast<long long>(q.size());
  } else {
    j["sampleCount"] = 0;
  }
  j["samples"] = samples;
  return j;
}

Json WebDashboard::loudnessJson() const {
  std::lock_guard<std::mutex> lock(mutex_);
  Json j = Json::object();
  j["target"] = opt_.loudnessTarget;
  j["tolerance"] = opt_.loudnessTolerance;
  j["truePeakMax"] = opt_.truePeakMax;
  j["lraMax"] = opt_.lraMax;
  Json rows = Json::array();
  auto within = [&](double v) { return std::isfinite(v) && std::fabs(v - opt_.loudnessTarget) <= opt_.loudnessTolerance; };
  for (const auto& kv : loudness_) {
    const LoudnessReading& r = kv.second;
    Json row = Json::object();
    row["serviceKey"] = r.serviceKey;
    auto s = services_.find(r.serviceKey);
    row["service"] = s != services_.end() ? s->second.name : r.serviceKey;
    row["input"] = s != services_.end() ? inputName(s->second.inputId) : std::string();
    row["pid"] = r.pid;
    row["label"] = r.label;
    row["momentary"] = finiteOr(r.momentary, -70.0);
    row["shortTerm"] = finiteOr(r.shortTerm, -70.0);
    row["integrated"] = finiteOr(r.integrated, -70.0);
    row["lra"] = finiteOr(r.lra, 0.0);
    row["truePeak"] = finiteOr(r.truePeak, -70.0);
    Json ok = Json::object();
    ok["momentary"] = within(r.momentary);
    ok["shortTerm"] = within(r.shortTerm);
    ok["integrated"] = within(r.integrated);
    ok["lra"] = std::isfinite(r.lra) && r.lra <= opt_.lraMax;
    ok["truePeak"] = std::isfinite(r.truePeak) && r.truePeak <= opt_.truePeakMax;
    row["ok"] = ok;
    row["time"] = formatLocalTime(r.timeNs);
    rows.push_back(row);
  }
  j["rows"] = rows;
  return j;
}

Json WebDashboard::setupJson() const {
  Json j = Json::object();
  if (engine_) {
    const Json cfg = engine_->config();
    j["config"] = cfg;
    j["snmpTargets"] = cfg["snmp"]["targets"];
    j["rules"] = cfg["rules"];
  } else {
    j["config"] = Json::object();
    j["snmpTargets"] = Json::array();
  }
  std::lock_guard<std::mutex> lock(mutex_);
  j["dashboard"] = opt_.toJson();
  Json th = Json::object();
  th["loudnessTargetLufs"] = opt_.loudnessTarget;
  th["loudnessToleranceLu"] = opt_.loudnessTolerance;
  th["truePeakMaxDbtp"] = opt_.truePeakMax;
  th["lraMaxLu"] = opt_.lraMax;
  th["etr290RecentSec"] = opt_.etrRecentSec;
  j["thresholds"] = th;
  j["editable"] = opt_.allowSetupPost && engine_ != nullptr;
  j["tokenRequired"] = !opt_.setupToken.empty();
  return j;
}

bool WebDashboard::thumbnail(const std::string& serviceKey, std::string* jpeg) const {
  std::shared_ptr<const std::string> data;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = thumbs_.find(serviceKey);
    if (it == thumbs_.end() || !it->second.jpeg) return false;
    data = it->second.jpeg;
  }
  if (jpeg) *jpeg = *data;  // copy outside the lock
  return true;
}

// ---------------------------------------------------------------- HTTP
bool WebDashboard::handleHttp(const HttpStatusServer::Request& req, HttpStatusServer::Response* resp) {
  const std::string& p = req.path;
  auto sinceParam = [&]() { return int64_t(std::atoll(paramOf(req, "since").c_str())); };
  if (req.method == "POST") {
    if (p != "/api/setup") return setError(resp, 405, "POST only supported on /api/setup");
    Options o = options();
    if (!o.allowSetupPost || !engine_) return setError(resp, 403, "setup editing disabled");
    if (!o.setupToken.empty()) {
      auto h = req.headers.find("x-mats-token");
      const std::string tok = h != req.headers.end() ? h->second : paramOf(req, "token");
      if (tok != o.setupToken) return setError(resp, 401, "invalid token");
    }
    std::string err;
    const Json body = Json::parse(req.body, &err);
    if (!err.empty() || !body.isObject()) return setError(resp, 400, "invalid JSON body: " + err);
    const Json* cfg = body.find("config");
    if (!cfg || !cfg->isObject()) return setError(resp, 400, "body must be {\"config\": {...}}");
    const Status st = engine_->configure(*cfg);
    if (!st.ok()) return setError(resp, 400, st.message());
    Json ok = Json::object();
    ok["ok"] = true;
    return setJson(resp, ok);
  }
  if (p == "/" || p == "/index.html") {
    resp->status = 200;
    resp->contentType = "text/html; charset=utf-8";
    resp->body = indexHtml();
    return true;
  }
  if (p == "/app.css") {
    resp->status = 200;
    resp->contentType = "text/css; charset=utf-8";
    resp->body = appCss();
    return true;
  }
  if (p == "/app.js") {
    resp->status = 200;
    resp->contentType = "application/javascript; charset=utf-8";
    resp->body = appJs();
    return true;
  }
  if (p == "/api/status") return setJson(resp, statusJson());
  if (p == "/api/inputs") return setJson(resp, inputsJson());
  if (p == "/api/services") return setJson(resp, servicesJson());
  if (p == "/api/alarms") {
    const long long lim = std::atoll(paramOf(req, "limit").c_str());
    return setJson(resp, alarmsJson(sinceParam(), lim > 0 ? size_t(lim) : 500));
  }
  if (p == "/api/loudness") return setJson(resp, loudnessJson());
  if (p == "/api/setup") return setJson(resp, setupJson());
  if (p == "/api/etr290") return setJson(resp, etr290Json(std::string()));
  if (startsWith(p, "/api/etr290/")) return setJson(resp, etr290Json(p.substr(12)));
  if (startsWith(p, "/api/vq/")) {
    const std::string key = p.substr(8);
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (!services_.count(key) && !vq_.count(key)) return setError(resp, 404, "unknown service " + key);
    }
    return setJson(resp, vqJson(key, sinceParam()));
  }
  if (startsWith(p, "/api/thumb/")) {
    std::string key = p.substr(11);
    if (endsWith(key, ".jpg")) key.resize(key.size() - 4);
    std::string jpeg;
    if (!thumbnail(key, &jpeg)) return setError(resp, 404, "no thumbnail for " + key);
    resp->status = 200;
    resp->contentType = "image/jpeg";
    resp->body = std::move(jpeg);
    return true;
  }
  // everything else (/api/events, /api/alarms/active, /metrics, ...) from the engine
  if (engine_ && p != "/dashboard" && engine_->handleHttp(req, resp)) return true;
  return false;
}

}  // namespace monitor
}  // namespace mats
