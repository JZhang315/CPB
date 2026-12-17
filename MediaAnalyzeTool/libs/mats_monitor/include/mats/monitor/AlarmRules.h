#pragma once
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/monitor/AlarmManager.h"

namespace mats {
namespace monitor {

// Maps incoming mats::Event to alarms. Rules are evaluated in order; the first matching rule wins
// unless `stop` is false. Glob patterns support '*' and '?'.
struct AlarmRule {
  enum class Type { Immediate, Rate, Persistent };
  std::string id;
  std::string description;
  bool enabled = true;
  // matching
  std::string category;                 // glob, empty = any ("ETR290.P1", "ETR290.*", "Video")
  std::vector<std::string> codes;       // globs, empty = any
  std::vector<std::string> clearCodes;  // events with these codes clear the alarm instead of raising it
  std::vector<int> pids;                // empty = any
  std::vector<int> services;            // empty = any
  std::string source;                   // glob on Event::source, empty = any
  std::optional<Severity> minSeverity;  // ignore events below this severity
  // behaviour
  Type type = Type::Immediate;
  int rateCount = 5;                    // Rate: raise when >= rateCount events within rateWindowSec
  double rateWindowSec = 1.0;
  double autoClearSec = 10.0;           // clear when no matching event for this long (0 = never)
  double debounceSec = 0.0;
  bool debounceRequiresRepeat = true;
  bool hasSeverity = false;             // severity override (otherwise the event's severity is used)
  Severity severity = Severity::Error;
  std::string alarmCode;                // empty = event code
  std::string messageTemplate;          // placeholders: {code} {pid} {service} {message} {category} {source} {severity} {count}
  bool perPid = false;                  // separate alarm per PID (alarm source becomes "source#pid")
  bool stop = true;                     // stop evaluating further rules after this one matched

  bool matches(const Event& e) const;        // raise match (codes)
  bool matchesClear(const Event& e) const;   // clear match (clearCodes)
  Json toJson() const;
  static bool fromJson(const Json& j, AlarmRule* out, std::string* err);
  static const char* typeName(Type t);
};

class AlarmRules {
 public:
  AlarmRules() = default;
  AlarmRules(const AlarmRules&) = delete;
  AlarmRules& operator=(const AlarmRules&) = delete;
  // Built-in default rule set (ETR 290 P1/P2/P3, PSI/SI, SCTE-35, Video/Audio detectors, QoS, catch-all errors).
  Status loadDefaults();
  static const char* defaultsJsonText();
  static Json defaultsJson();

  Status fromJson(const Json& j);  // {"rules": [...]} or a bare array
  Json toJson() const;
  Status load(const std::string& path);
  Status save(const std::string& path) const;

  void add(const AlarmRule& r);
  void clear();
  const std::vector<AlarmRule>& rules() const { return rules_; }
  size_t size() const { return rules_.size(); }

  // Evaluates one event; raises/clears alarms in `mgr`. Returns the number of rules that matched.
  int process(const Event& e, AlarmManager& mgr, int64_t nowNs = 0);
  // Rate rule maintenance (clears rate alarms that fell below the threshold). Call periodically.
  void tick(int64_t nowNs, AlarmManager& mgr);

  static bool globMatch(const std::string& pattern, const std::string& text);
  static std::string expandTemplate(const std::string& tpl, const Event& e, int count);

 private:
  struct RateState {
    std::deque<int64_t> times;
    bool raised = false;
    int64_t lastEvent = 0;
    std::string alarmCode;
    std::string source;
    size_t ruleIndex = 0;
  };
  void ensureDefinition(const AlarmRule& r, const std::string& code, AlarmManager& mgr);
  std::vector<AlarmRule> rules_;
  std::map<std::string, RateState> rate_;
  std::mutex mutex_;
};

}  // namespace monitor
}  // namespace mats
