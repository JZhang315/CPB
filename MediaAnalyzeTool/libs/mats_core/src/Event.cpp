#include "mats/core/Event.h"

#include "mats/core/StringUtil.h"
#include "mats/core/Time.h"

namespace mats {

const char* severityName(Severity s) {
  switch (s) {
    case Severity::Info: return "info";
    case Severity::Warning: return "warning";
    case Severity::Error: return "error";
    case Severity::Critical: return "critical";
  }
  return "?";
}

Severity severityFromName(const std::string& name, Severity def) {
  std::string n = toLower(name);
  if (n == "info") return Severity::Info;
  if (n == "warning" || n == "warn") return Severity::Warning;
  if (n == "error") return Severity::Error;
  if (n == "critical" || n == "fatal") return Severity::Critical;
  return def;
}

Json Event::toJson() const {
  Json j = Json::object();
  j["time"] = formatIso8601(wallTimeNs);
  if (streamTimeNs != INT64_MIN) j["streamTime"] = double(streamTimeNs) / 1e9;
  if (byteOffset >= 0) j["offset"] = static_cast<long long>(byteOffset);
  if (!source.empty()) j["source"] = source;
  j["category"] = category;
  j["code"] = code;
  j["severity"] = severityName(severity);
  if (pid >= 0) j["pid"] = pid;
  if (serviceId >= 0) j["serviceId"] = serviceId;
  j["message"] = message;
  if (!details.isNull()) j["details"] = details;
  return j;
}

std::string Event::toString() const {
  std::string s = formatIso8601(wallTimeNs) + " [" + severityName(severity) + "] " + category + "/" + code;
  if (pid >= 0) s += strf(" PID 0x%04X", pid);
  if (serviceId >= 0) s += strf(" svc %d", serviceId);
  if (streamTimeNs != INT64_MIN) s += " @" + formatHms(double(streamTimeNs) / 1e9);
  s += ": " + message;
  return s;
}

int EventBus::addListener(Listener l) {
  std::lock_guard<std::mutex> lock(mutex_);
  int id = nextId_++;
  listeners_.emplace_back(id, std::move(l));
  return id;
}
void EventBus::removeListener(int id) {
  std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = listeners_.begin(); it != listeners_.end(); ++it)
    if (it->first == id) {
      listeners_.erase(it);
      return;
    }
}
void EventBus::onEvent(const Event& e) {
  std::vector<std::pair<int, Listener>> copy;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    copy = listeners_;
  }
  for (auto& l : copy) l.second(e);
}

void EventRecorder::onEvent(const Event& e) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (events_.size() >= max_) {
    events_.erase(events_.begin(), events_.begin() + std::ptrdiff_t(max_ / 10 + 1));
    ++dropped_;
  }
  events_.push_back(e);
}
std::vector<Event> EventRecorder::events() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return events_;
}
size_t EventRecorder::count() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return events_.size();
}
size_t EventRecorder::countBySeverity(Severity s) const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t n = 0;
  for (auto& e : events_) n += (e.severity == s);
  return n;
}
size_t EventRecorder::countByCode(const std::string& code) const {
  std::lock_guard<std::mutex> lock(mutex_);
  size_t n = 0;
  for (auto& e : events_) n += (e.code == code);
  return n;
}
void EventRecorder::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  events_.clear();
}

void EventEmitter::emit(Severity sev, const std::string& code, const std::string& message, int pid, int64_t streamTimeNs,
                        Json details, int serviceId) const {
  if (!sink_) return;
  Event e;
  e.wallTimeNs = nowWallNs();
  e.streamTimeNs = streamTimeNs;
  e.source = source_;
  e.category = category_;
  e.code = code;
  e.severity = sev;
  e.pid = pid;
  e.serviceId = serviceId;
  e.message = message;
  e.details = std::move(details);
  sink_->onEvent(e);
}

void EventEmitter::emit(Event e) const {
  if (!sink_) return;
  if (e.wallTimeNs == 0) e.wallTimeNs = nowWallNs();
  if (e.source.empty()) e.source = source_;
  if (e.category.empty()) e.category = category_;
  sink_->onEvent(e);
}

}  // namespace mats
