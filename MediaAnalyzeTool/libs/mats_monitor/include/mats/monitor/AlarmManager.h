#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"

namespace mats {
namespace monitor {

enum class AlarmState { Pending = 0, Active, Cleared };
enum class AlarmChange { Raised = 0, Updated, Cleared, Acknowledged };
const char* alarmStateName(AlarmState s);
const char* alarmChangeName(AlarmChange c);

// Static behaviour of an alarm code.
struct AlarmDefinition {
  std::string code;
  std::string name;              // human readable
  std::string description;
  Severity severity = Severity::Error;
  double debounceSec = 0.0;      // condition must persist this long before the alarm becomes active
  bool debounceRequiresRepeat = true;  // true: raise()/touch() must be repeated within the debounce window;
                                       // false: the alarm activates after debounceSec unless clear() was called
  double autoClearSec = 0.0;     // clear automatically when not re-raised/touched for this long (0 = never)
  double hysteresisSec = 0.0;    // minimum active time before a clear() takes effect
  bool enabled = true;
  bool snmpEnabled = true;
  Json toJson() const;
  static AlarmDefinition fromJson(const Json& j);
};

struct Alarm {
  int64_t id = 0;
  std::string code;
  std::string source;
  Severity severity = Severity::Error;
  AlarmState state = AlarmState::Pending;
  int64_t firstSeenAt = 0;   // wall ns of the first raise
  int64_t raisedAt = 0;      // wall ns when it became active
  int64_t clearedAt = 0;
  int64_t lastSeenAt = 0;
  int64_t count = 0;         // number of raise()/touch() calls
  std::string message;
  Json details;
  bool acknowledged = false;
  int pid = -1;
  int serviceId = -1;
  bool clearRequested = false;  // internal: clear deferred by hysteresis
  std::string key() const { return code + "|" + source; }
  Json toJson() const;
};

struct AlarmRaise {  // optional per-raise overrides
  std::string code;
  std::string source;
  std::string message;
  Json details;
  int pid = -1;
  int serviceId = -1;
  int64_t nowNs = 0;         // 0 = wall clock now
  bool hasSeverity = false;  // override the definition's severity
  Severity severity = Severity::Error;
};

// Thread-safe alarm state machine with debounce, auto-clear, hysteresis, acknowledgement, history and
// per-code statistics. Alarm changes are reported to listeners and (optionally) re-emitted as mats::Event
// (category "Alarm", code = alarm code; details carry change/state/id).
class AlarmManager {
 public:
  using Listener = std::function<void(const Alarm&, AlarmChange)>;

  AlarmManager();

  // definitions
  void setDefinition(const AlarmDefinition& def);
  bool definition(const std::string& code, AlarmDefinition* out) const;
  std::vector<AlarmDefinition> definitions() const;
  void setDefaultDefinition(const AlarmDefinition& def);  // used for codes without a definition
  const AlarmDefinition& defaultDefinition() const { return default_; }
  void loadDefinitions(const Json& array);
  Json definitionsToJson() const;

  void setEventSink(EventSink* sink);  // re-emit alarm changes as events (nullptr disables)
  void setHistoryLimit(size_t n);

  // Raise (or refresh) an alarm. Returns the alarm id, 0 when the code is disabled.
  int64_t raise(const std::string& code, const std::string& source, const std::string& message, Json details = Json(), int64_t nowNs = 0);
  int64_t raise(const AlarmRaise& r);
  // Refresh lastSeen without changing message/details (keeps auto-clear from firing).
  void touch(const std::string& code, const std::string& source, int64_t nowNs = 0);
  // Clear an active alarm (returns false if none). Pending alarms are dropped silently.
  bool clear(const std::string& code, const std::string& source, int64_t nowNs = 0);
  bool acknowledge(int64_t id, int64_t nowNs = 0);
  void clearAll(const std::string& source = std::string(), int64_t nowNs = 0);

  // Time driven processing: debounce expiry, activation, auto-clear, deferred clears.
  void tick(int64_t nowWallNs);

  std::vector<Alarm> activeAlarms() const;             // state Active
  std::vector<Alarm> pendingAlarms() const;
  std::vector<Alarm> history(size_t limit = 100) const;  // newest first (active + cleared)
  bool find(int64_t id, Alarm* out) const;
  bool findActive(const std::string& code, const std::string& source, Alarm* out) const;
  size_t activeCount() const;
  size_t activeCount(const std::string& source) const;
  Severity highestActiveSeverity(const std::string& source = std::string(), bool* any = nullptr) const;

  struct CodeStats {
    int64_t raised = 0;
    int64_t cleared = 0;
    int64_t lastRaisedAt = 0;
    int64_t lastClearedAt = 0;
    int64_t totalActiveNs = 0;  // accumulated active duration of cleared alarms
  };
  std::map<std::string, CodeStats> statistics() const;

  int addListener(Listener l);
  void removeListener(int id);

  Json toJson() const;  // { active: [...], pending: n, history: [...], statistics: {...} }

 private:
  struct Change {
    Alarm alarm;
    AlarmChange change;
  };
  const AlarmDefinition& defFor(const std::string& code) const;
  void activate(Alarm& a, int64_t now, std::vector<Change>& out);
  void doClear(Alarm& a, int64_t now, std::vector<Change>& out);
  void dispatch(const std::vector<Change>& changes);
  void pushHistory(const Alarm& a);

  mutable std::mutex mutex_;
  std::map<std::string, AlarmDefinition> defs_;
  AlarmDefinition default_;
  std::map<std::string, Alarm> live_;  // pending + active, keyed by code|source
  std::vector<Alarm> history_;
  size_t historyLimit_ = 1000;
  std::map<std::string, CodeStats> stats_;
  int64_t nextId_ = 1;
  std::vector<std::pair<int, Listener>> listeners_;
  int nextListener_ = 1;
  EventSink* sink_ = nullptr;
};

}  // namespace monitor
}  // namespace mats
