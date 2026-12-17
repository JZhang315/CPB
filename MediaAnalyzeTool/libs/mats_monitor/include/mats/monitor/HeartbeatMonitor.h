#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/monitor/AlarmManager.h"

namespace mats {
namespace monitor {

// Watches keys (input, service, PID...) that must show activity periodically. When a key is silent for
// longer than its timeout an alarm is raised through the AlarmManager; the next activity clears it.
class HeartbeatMonitor {
 public:
  struct Expectation {
    std::string key;
    double timeoutSec = 5.0;
    std::string alarmCode = "input_loss";
    std::string source;
    std::string message;
    Severity severity = Severity::Error;
    int pid = -1;
    int serviceId = -1;
  };
  struct State {
    Expectation expectation;
    int64_t armedAt = 0;         // when expect() was called
    int64_t lastActivityNs = 0;  // 0 = never seen
    bool timedOut = false;
    int64_t timeouts = 0;
  };

  explicit HeartbeatMonitor(AlarmManager* manager = nullptr);
  void setAlarmManager(AlarmManager* m);

  // Starts (or updates) watching `key`. The timeout counts from now, so an input that never delivers
  // anything is reported as well.
  void expect(const std::string& key, double timeoutSec, const std::string& alarmCode, const std::string& source,
              const std::string& message = std::string(), Severity severity = Severity::Error, int pid = -1, int serviceId = -1,
              int64_t nowNs = 0);
  void expect(const Expectation& e, int64_t nowNs = 0);
  void remove(const std::string& key, int64_t nowNs = 0);  // also clears an outstanding alarm
  void noteActivity(const std::string& key, int64_t nowNs = 0);
  void tick(int64_t nowNs = 0);

  bool isTimedOut(const std::string& key) const;
  bool state(const std::string& key, State* out) const;
  std::vector<State> states() const;
  size_t size() const;
  Json toJson() const;

 private:
  mutable std::mutex mutex_;
  AlarmManager* manager_;
  std::map<std::string, State> states_;
};

}  // namespace monitor
}  // namespace mats
