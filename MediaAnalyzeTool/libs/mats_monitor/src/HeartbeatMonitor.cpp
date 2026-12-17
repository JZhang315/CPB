#include "mats/monitor/HeartbeatMonitor.h"

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {
namespace monitor {

namespace {
int64_t now(int64_t t) { return t > 0 ? t : nowWallNs(); }
}

HeartbeatMonitor::HeartbeatMonitor(AlarmManager* manager) : manager_(manager) {}

void HeartbeatMonitor::setAlarmManager(AlarmManager* m) {
  std::lock_guard<std::mutex> lock(mutex_);
  manager_ = m;
}

void HeartbeatMonitor::expect(const std::string& key, double timeoutSec, const std::string& alarmCode, const std::string& source,
                              const std::string& message, Severity severity, int pid, int serviceId, int64_t nowNs) {
  Expectation e;
  e.key = key;
  e.timeoutSec = timeoutSec;
  e.alarmCode = alarmCode;
  e.source = source;
  e.message = message;
  e.severity = severity;
  e.pid = pid;
  e.serviceId = serviceId;
  expect(e, nowNs);
}

void HeartbeatMonitor::expect(const Expectation& e, int64_t nowNs) {
  std::lock_guard<std::mutex> lock(mutex_);
  const int64_t t = now(nowNs);
  State& s = states_[e.key];
  const bool existed = s.armedAt != 0;
  s.expectation = e;
  if (!existed) {
    s.armedAt = t;
    s.lastActivityNs = 0;
    s.timedOut = false;
  }
}

void HeartbeatMonitor::remove(const std::string& key, int64_t nowNs) {
  State s;
  bool clearAlarm = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = states_.find(key);
    if (it == states_.end()) return;
    s = it->second;
    clearAlarm = s.timedOut;
    states_.erase(it);
  }
  AlarmManager* mgr = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mgr = manager_;
  }
  if (clearAlarm && mgr) mgr->clear(s.expectation.alarmCode, s.expectation.source, now(nowNs));
}

void HeartbeatMonitor::noteActivity(const std::string& key, int64_t nowNs) {
  State s;
  bool resumed = false;
  AlarmManager* mgr = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = states_.find(key);
    if (it == states_.end()) return;
    it->second.lastActivityNs = now(nowNs);
    if (it->second.timedOut) {
      it->second.timedOut = false;
      resumed = true;
      s = it->second;
    }
    mgr = manager_;
  }
  if (resumed && mgr) mgr->clear(s.expectation.alarmCode, s.expectation.source, now(nowNs));
}

void HeartbeatMonitor::tick(int64_t nowNs) {
  const int64_t t = now(nowNs);
  std::vector<State> fired;
  std::vector<std::pair<std::string, std::string>> stillDown;  // code, source of outstanding timeouts
  AlarmManager* mgr = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mgr = manager_;
    for (auto& kv : states_) {
      State& s = kv.second;
      if (s.timedOut) {
        stillDown.emplace_back(s.expectation.alarmCode, s.expectation.source);
        continue;
      }
      const int64_t ref = s.lastActivityNs ? s.lastActivityNs : s.armedAt;
      if (t - ref > int64_t(s.expectation.timeoutSec * 1e9)) {
        s.timedOut = true;
        ++s.timeouts;
        fired.push_back(s);
      }
    }
  }
  if (!mgr) return;
  // The silence persists: refresh the alarm so an autoClearSec on its definition (e.g. shared with a
  // QoS rule) does not clear it while the key is still timed out.
  for (const auto& cs : stillDown) {
    AlarmDefinition def;
    if (mgr->definition(cs.first, &def) && def.autoClearSec > 0.0) mgr->touch(cs.first, cs.second, t);
  }
  for (const State& s : fired) {
    const Expectation& e = s.expectation;
    const double silent = double(t - (s.lastActivityNs ? s.lastActivityNs : s.armedAt)) / 1e9;
    AlarmRaise r;
    r.code = e.alarmCode;
    r.source = e.source;
    r.message = e.message.empty() ? strf("no activity on '%s' for %.1f s", e.key.c_str(), silent) : e.message;
    r.pid = e.pid;
    r.serviceId = e.serviceId;
    r.nowNs = t;
    r.hasSeverity = true;
    r.severity = e.severity;
    Json d = Json::object();
    d["key"] = e.key;
    d["silentSec"] = silent;
    d["timeoutSec"] = e.timeoutSec;
    d["everSeen"] = s.lastActivityNs != 0;
    r.details = d;
    if (!mgr->definition(e.alarmCode, nullptr)) {
      AlarmDefinition def;
      def.code = e.alarmCode;
      def.name = e.alarmCode;
      def.severity = e.severity;
      mgr->setDefinition(def);
    }
    mgr->raise(r);
  }
}

bool HeartbeatMonitor::isTimedOut(const std::string& key) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = states_.find(key);
  return it != states_.end() && it->second.timedOut;
}

bool HeartbeatMonitor::state(const std::string& key, State* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = states_.find(key);
  if (it == states_.end()) return false;
  if (out) *out = it->second;
  return true;
}

std::vector<HeartbeatMonitor::State> HeartbeatMonitor::states() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<State> v;
  for (const auto& kv : states_) v.push_back(kv.second);
  return v;
}

size_t HeartbeatMonitor::size() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return states_.size();
}

Json HeartbeatMonitor::toJson() const {
  Json a = Json::array();
  for (const auto& s : states()) {
    Json j = Json::object();
    j["key"] = s.expectation.key;
    j["timeoutSec"] = s.expectation.timeoutSec;
    j["alarmCode"] = s.expectation.alarmCode;
    j["source"] = s.expectation.source;
    j["timedOut"] = s.timedOut;
    j["timeouts"] = static_cast<long long>(s.timeouts);
    if (s.lastActivityNs) j["lastActivity"] = formatIso8601(s.lastActivityNs);
    a.push_back(j);
  }
  return a;
}

}  // namespace monitor
}  // namespace mats
