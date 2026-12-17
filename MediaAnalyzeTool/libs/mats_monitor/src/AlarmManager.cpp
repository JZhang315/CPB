#include "mats/monitor/AlarmManager.h"

#include <algorithm>

#include "mats/core/Time.h"

namespace mats {
namespace monitor {

namespace {
int64_t now(int64_t nowNs) { return nowNs > 0 ? nowNs : nowWallNs(); }
int64_t secToNs(double s) { return int64_t(s * 1e9); }
}  // namespace

const char* alarmStateName(AlarmState s) {
  switch (s) {
    case AlarmState::Pending: return "pending";
    case AlarmState::Active: return "active";
    case AlarmState::Cleared: return "cleared";
  }
  return "?";
}

const char* alarmChangeName(AlarmChange c) {
  switch (c) {
    case AlarmChange::Raised: return "raised";
    case AlarmChange::Updated: return "updated";
    case AlarmChange::Cleared: return "cleared";
    case AlarmChange::Acknowledged: return "acknowledged";
  }
  return "?";
}

Json AlarmDefinition::toJson() const {
  Json j = Json::object();
  j["code"] = code;
  if (!name.empty()) j["name"] = name;
  if (!description.empty()) j["description"] = description;
  j["severity"] = severityName(severity);
  j["debounceSec"] = debounceSec;
  j["debounceRequiresRepeat"] = debounceRequiresRepeat;
  j["autoClearSec"] = autoClearSec;
  j["hysteresisSec"] = hysteresisSec;
  j["enabled"] = enabled;
  j["snmpEnabled"] = snmpEnabled;
  return j;
}

AlarmDefinition AlarmDefinition::fromJson(const Json& j) {
  AlarmDefinition d;
  d.code = j.get("code", "");
  d.name = j.get("name", "");
  d.description = j.get("description", "");
  d.severity = severityFromName(j.get("severity", "error"), Severity::Error);
  d.debounceSec = j.get("debounceSec", 0.0);
  d.debounceRequiresRepeat = j.get("debounceRequiresRepeat", true);
  d.autoClearSec = j.get("autoClearSec", 0.0);
  d.hysteresisSec = j.get("hysteresisSec", 0.0);
  d.enabled = j.get("enabled", true);
  d.snmpEnabled = j.get("snmpEnabled", true);
  return d;
}

Json Alarm::toJson() const {
  Json j = Json::object();
  j["id"] = static_cast<long long>(id);
  j["code"] = code;
  j["source"] = source;
  j["severity"] = severityName(severity);
  j["state"] = alarmStateName(state);
  j["firstSeenAt"] = formatIso8601(firstSeenAt);
  if (raisedAt) j["raisedAt"] = formatIso8601(raisedAt);
  if (clearedAt) j["clearedAt"] = formatIso8601(clearedAt);
  j["lastSeenAt"] = formatIso8601(lastSeenAt);
  j["count"] = static_cast<long long>(count);
  j["message"] = message;
  if (!details.isNull()) j["details"] = details;
  j["acknowledged"] = acknowledged;
  if (pid >= 0) j["pid"] = pid;
  if (serviceId >= 0) j["serviceId"] = serviceId;
  const int64_t end = clearedAt ? clearedAt : lastSeenAt;
  if (raisedAt && end > raisedAt) j["durationSec"] = double(end - raisedAt) / 1e9;
  return j;
}

AlarmManager::AlarmManager() {
  default_.code = "*";
  default_.name = "default";
  default_.severity = Severity::Error;
}

void AlarmManager::setDefinition(const AlarmDefinition& def) {
  std::lock_guard<std::mutex> lock(mutex_);
  defs_[def.code] = def;
}

bool AlarmManager::definition(const std::string& code, AlarmDefinition* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = defs_.find(code);
  if (it == defs_.end()) return false;
  if (out) *out = it->second;
  return true;
}

std::vector<AlarmDefinition> AlarmManager::definitions() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<AlarmDefinition> v;
  for (const auto& kv : defs_) v.push_back(kv.second);
  return v;
}

void AlarmManager::setDefaultDefinition(const AlarmDefinition& def) {
  std::lock_guard<std::mutex> lock(mutex_);
  default_ = def;
}

void AlarmManager::loadDefinitions(const Json& array) {
  if (!array.isArray()) return;
  for (const auto& j : array.asArray()) {
    AlarmDefinition d = AlarmDefinition::fromJson(j);
    if (!d.code.empty()) setDefinition(d);
  }
}

Json AlarmManager::definitionsToJson() const {
  Json a = Json::array();
  for (const auto& d : definitions()) a.push_back(d.toJson());
  return a;
}

void AlarmManager::setEventSink(EventSink* sink) {
  std::lock_guard<std::mutex> lock(mutex_);
  sink_ = sink;
}

void AlarmManager::setHistoryLimit(size_t n) {
  std::lock_guard<std::mutex> lock(mutex_);
  historyLimit_ = n;
  while (history_.size() > historyLimit_) history_.erase(history_.begin());
}

const AlarmDefinition& AlarmManager::defFor(const std::string& code) const {
  auto it = defs_.find(code);
  return it == defs_.end() ? default_ : it->second;
}

void AlarmManager::pushHistory(const Alarm& a) {
  history_.push_back(a);
  while (historyLimit_ && history_.size() > historyLimit_) history_.erase(history_.begin());
}

void AlarmManager::activate(Alarm& a, int64_t t, std::vector<Change>& out) {
  a.state = AlarmState::Active;
  a.raisedAt = t;
  CodeStats& s = stats_[a.code];
  ++s.raised;
  s.lastRaisedAt = t;
  out.push_back({a, AlarmChange::Raised});
}

void AlarmManager::doClear(Alarm& a, int64_t t, std::vector<Change>& out) {
  a.state = AlarmState::Cleared;
  a.clearedAt = t;
  a.clearRequested = false;
  CodeStats& s = stats_[a.code];
  ++s.cleared;
  s.lastClearedAt = t;
  if (a.raisedAt && t > a.raisedAt) s.totalActiveNs += t - a.raisedAt;
  pushHistory(a);
  out.push_back({a, AlarmChange::Cleared});
}

int64_t AlarmManager::raise(const std::string& code, const std::string& source, const std::string& message, Json details, int64_t nowNs) {
  AlarmRaise r;
  r.code = code;
  r.source = source;
  r.message = message;
  r.details = std::move(details);
  r.nowNs = nowNs;
  return raise(r);
}

int64_t AlarmManager::raise(const AlarmRaise& r) {
  std::vector<Change> changes;
  int64_t id = 0;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const AlarmDefinition& def = defFor(r.code);
    if (!def.enabled) return 0;
    const int64_t t = now(r.nowNs);
    const std::string key = r.code + "|" + r.source;
    auto it = live_.find(key);
    if (it == live_.end()) {
      Alarm a;
      a.id = nextId_++;
      a.code = r.code;
      a.source = r.source;
      a.severity = r.hasSeverity ? r.severity : def.severity;
      a.firstSeenAt = a.lastSeenAt = t;
      a.count = 1;
      a.message = r.message;
      a.details = r.details;
      a.pid = r.pid;
      a.serviceId = r.serviceId;
      a.state = AlarmState::Pending;
      if (def.debounceSec <= 0.0) activate(a, t, changes);
      it = live_.emplace(key, a).first;
    } else {
      Alarm& a = it->second;
      a.lastSeenAt = t;
      ++a.count;
      if (!r.message.empty()) a.message = r.message;
      if (!r.details.isNull()) a.details = r.details;
      if (r.pid >= 0) a.pid = r.pid;
      if (r.serviceId >= 0) a.serviceId = r.serviceId;
      if (r.hasSeverity && r.severity > a.severity) a.severity = r.severity;
      a.clearRequested = false;
      if (a.state == AlarmState::Pending) {
        if (t - a.firstSeenAt >= secToNs(def.debounceSec)) activate(a, t, changes);
      } else if (a.state == AlarmState::Active) {
        changes.push_back({a, AlarmChange::Updated});
      }
    }
    id = it->second.id;
  }
  dispatch(changes);
  return id;
}

void AlarmManager::touch(const std::string& code, const std::string& source, int64_t nowNs) {
  std::vector<Change> changes;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = live_.find(code + "|" + source);
    if (it == live_.end()) return;
    const int64_t t = now(nowNs);
    Alarm& a = it->second;
    a.lastSeenAt = t;
    ++a.count;
    a.clearRequested = false;
    if (a.state == AlarmState::Pending && t - a.firstSeenAt >= secToNs(defFor(code).debounceSec)) activate(a, t, changes);
  }
  dispatch(changes);
}

bool AlarmManager::clear(const std::string& code, const std::string& source, int64_t nowNs) {
  std::vector<Change> changes;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = live_.find(code + "|" + source);
    if (it == live_.end()) return false;
    const int64_t t = now(nowNs);
    Alarm& a = it->second;
    if (a.state == AlarmState::Pending) {
      live_.erase(it);
      return false;
    }
    found = true;
    const AlarmDefinition& def = defFor(code);
    if (def.hysteresisSec > 0.0 && t - a.raisedAt < secToNs(def.hysteresisSec)) {
      a.clearRequested = true;  // deferred to tick()
    } else {
      doClear(a, t, changes);
      live_.erase(it);
    }
  }
  dispatch(changes);
  return found;
}

bool AlarmManager::acknowledge(int64_t id, int64_t nowNs) {
  std::vector<Change> changes;
  bool found = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& kv : live_)
      if (kv.second.id == id) {
        kv.second.acknowledged = true;
        found = true;
        changes.push_back({kv.second, AlarmChange::Acknowledged});
        break;
      }
    if (!found)
      for (auto& h : history_)
        if (h.id == id) {
          h.acknowledged = true;
          found = true;
          changes.push_back({h, AlarmChange::Acknowledged});
          break;
        }
    (void)nowNs;
  }
  dispatch(changes);
  return found;
}

void AlarmManager::clearAll(const std::string& source, int64_t nowNs) {
  std::vector<Change> changes;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const int64_t t = now(nowNs);
    for (auto it = live_.begin(); it != live_.end();) {
      if (!source.empty() && it->second.source != source) {
        ++it;
        continue;
      }
      if (it->second.state == AlarmState::Active) doClear(it->second, t, changes);
      it = live_.erase(it);
    }
  }
  dispatch(changes);
}

void AlarmManager::tick(int64_t nowWall) {
  std::vector<Change> changes;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    const int64_t t = now(nowWall);
    for (auto it = live_.begin(); it != live_.end();) {
      Alarm& a = it->second;
      const AlarmDefinition& def = defFor(a.code);
      bool erase = false;
      if (a.state == AlarmState::Pending) {
        const int64_t debounce = secToNs(def.debounceSec);
        if (def.debounceRequiresRepeat) {
          // the condition must have been re-reported recently; otherwise it is gone
          if (t - a.lastSeenAt > debounce) erase = true;
          else if (t - a.firstSeenAt >= debounce && a.count > 1) activate(a, t, changes);
        } else if (t - a.firstSeenAt >= debounce) {
          activate(a, t, changes);
        }
      } else if (a.state == AlarmState::Active) {
        if (a.clearRequested && t - a.raisedAt >= secToNs(def.hysteresisSec)) {
          doClear(a, t, changes);
          erase = true;
        } else if (def.autoClearSec > 0.0 && t - a.lastSeenAt > secToNs(def.autoClearSec) &&
                   (def.hysteresisSec <= 0.0 || t - a.raisedAt >= secToNs(def.hysteresisSec))) {
          doClear(a, t, changes);
          erase = true;
        }
      }
      it = erase ? live_.erase(it) : std::next(it);
    }
  }
  dispatch(changes);
}

void AlarmManager::dispatch(const std::vector<Change>& changes) {
  if (changes.empty()) return;
  std::vector<std::pair<int, Listener>> listeners;
  EventSink* sink = nullptr;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    listeners = listeners_;
    sink = sink_;
  }
  for (const auto& c : changes) {
    for (auto& l : listeners) l.second(c.alarm, c.change);
    if (sink && c.change != AlarmChange::Updated) {
      Event e;
      e.wallTimeNs = c.change == AlarmChange::Cleared ? c.alarm.clearedAt : (c.alarm.raisedAt ? c.alarm.raisedAt : c.alarm.lastSeenAt);
      e.source = c.alarm.source;
      e.category = "Alarm";
      e.code = c.alarm.code;
      e.severity = c.change == AlarmChange::Raised ? c.alarm.severity : Severity::Info;
      e.pid = c.alarm.pid;
      e.serviceId = c.alarm.serviceId;
      e.message = std::string(alarmChangeName(c.change)) + ": " + c.alarm.message;
      Json d = Json::object();
      d["alarmId"] = static_cast<long long>(c.alarm.id);
      d["change"] = alarmChangeName(c.change);
      d["state"] = alarmStateName(c.alarm.state);
      d["alarmSeverity"] = severityName(c.alarm.severity);
      d["count"] = static_cast<long long>(c.alarm.count);
      if (!c.alarm.details.isNull()) d["details"] = c.alarm.details;
      e.details = d;
      sink->onEvent(e);
    }
  }
}

std::vector<Alarm> AlarmManager::activeAlarms() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<Alarm> v;
  for (const auto& kv : live_)
    if (kv.second.state == AlarmState::Active) v.push_back(kv.second);
  std::sort(v.begin(), v.end(), [](const Alarm& a, const Alarm& b) { return a.raisedAt > b.raisedAt; });
  return v;
}

std::vector<Alarm> AlarmManager::pendingAlarms() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<Alarm> v;
  for (const auto& kv : live_)
    if (kv.second.state == AlarmState::Pending) v.push_back(kv.second);
  return v;
}

std::vector<Alarm> AlarmManager::history(size_t limit) const {
  std::vector<Alarm> v = activeAlarms();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) v.push_back(*it);
  }
  std::sort(v.begin(), v.end(), [](const Alarm& a, const Alarm& b) {
    const int64_t ta = a.clearedAt ? a.clearedAt : a.lastSeenAt;
    const int64_t tb = b.clearedAt ? b.clearedAt : b.lastSeenAt;
    return ta > tb;
  });
  if (limit && v.size() > limit) v.resize(limit);
  return v;
}

bool AlarmManager::find(int64_t id, Alarm* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  for (const auto& kv : live_)
    if (kv.second.id == id) {
      if (out) *out = kv.second;
      return true;
    }
  for (const auto& h : history_)
    if (h.id == id) {
      if (out) *out = h;
      return true;
    }
  return false;
}

bool AlarmManager::findActive(const std::string& code, const std::string& source, Alarm* out) const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = live_.find(code + "|" + source);
  if (it == live_.end() || it->second.state != AlarmState::Active) return false;
  if (out) *out = it->second;
  return true;
}

size_t AlarmManager::activeCount() const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t n = 0;
  for (const auto& kv : live_) n += (kv.second.state == AlarmState::Active);
  return n;
}

size_t AlarmManager::activeCount(const std::string& source) const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t n = 0;
  for (const auto& kv : live_) n += (kv.second.state == AlarmState::Active && kv.second.source == source);
  return n;
}

Severity AlarmManager::highestActiveSeverity(const std::string& source, bool* any) const {
  std::lock_guard<std::mutex> lock(mutex_);
  Severity s = Severity::Info;
  bool found = false;
  for (const auto& kv : live_) {
    if (kv.second.state != AlarmState::Active) continue;
    if (!source.empty() && kv.second.source != source) continue;
    found = true;
    if (kv.second.severity > s) s = kv.second.severity;
  }
  if (any) *any = found;
  return s;
}

std::map<std::string, AlarmManager::CodeStats> AlarmManager::statistics() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return stats_;
}

int AlarmManager::addListener(Listener l) {
  std::lock_guard<std::mutex> lock(mutex_);
  const int id = nextListener_++;
  listeners_.emplace_back(id, std::move(l));
  return id;
}

void AlarmManager::removeListener(int id) {
  std::lock_guard<std::mutex> lock(mutex_);
  listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(), [id](const std::pair<int, Listener>& p) { return p.first == id; }),
                   listeners_.end());
}

Json AlarmManager::toJson() const {
  Json j = Json::object();
  Json act = Json::array();
  for (const auto& a : activeAlarms()) act.push_back(a.toJson());
  j["active"] = act;
  j["activeCount"] = static_cast<long long>(act.size());
  j["pending"] = static_cast<long long>(pendingAlarms().size());
  Json hist = Json::array();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) hist.push_back(it->toJson());
  }
  j["history"] = hist;
  Json st = Json::object();
  for (const auto& kv : statistics()) {
    Json s = Json::object();
    s["raised"] = static_cast<long long>(kv.second.raised);
    s["cleared"] = static_cast<long long>(kv.second.cleared);
    if (kv.second.lastRaisedAt) s["lastRaisedAt"] = formatIso8601(kv.second.lastRaisedAt);
    if (kv.second.lastClearedAt) s["lastClearedAt"] = formatIso8601(kv.second.lastClearedAt);
    s["totalActiveSec"] = double(kv.second.totalActiveNs) / 1e9;
    st[kv.first] = s;
  }
  j["statistics"] = st;
  return j;
}

}  // namespace monitor
}  // namespace mats
