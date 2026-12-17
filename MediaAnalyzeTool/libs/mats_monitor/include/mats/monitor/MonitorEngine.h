#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "mats/core/Event.h"
#include "mats/core/Json.h"
#include "mats/core/Status.h"
#include "mats/monitor/AlarmManager.h"
#include "mats/monitor/AlarmRules.h"
#include "mats/monitor/HeartbeatMonitor.h"
#include "mats/monitor/HttpStatusServer.h"
#include "mats/monitor/Snmp.h"
#include "mats/monitor/SnmpAgent.h"

namespace mats {
namespace monitor {

enum class Health { Grey = 0, Green, Yellow, Red };  // Grey = no data yet
const char* healthName(Health h);

struct MonitorSource {
  std::string id;
  std::string name;
  std::string url;
  bool enabled = true;
  bool dynamic = false;  // created automatically from an unknown Event::source
  Json extra;            // opaque, passed through from the configuration
};

struct SourceCounters {
  int64_t events = 0;
  int64_t bySeverity[4] = {0, 0, 0, 0};  // indexed by Severity
  int64_t etr290P1 = 0, etr290P2 = 0, etr290P3 = 0;
  std::map<std::string, int64_t> byCategory;
  std::map<std::string, int64_t> byCode;
  int64_t firstEventNs = 0;
  int64_t lastEventNs = 0;
  Json toJson() const;
};

struct EventFilter {
  std::string source;    // glob
  std::string category;  // glob
  std::string code;      // glob
  Severity minSeverity = Severity::Info;
  int64_t sinceWallNs = 0;
  int pid = -1;          // -1 = any
  bool matches(const Event& e) const;
};

// Event-driven monitoring hub: counts events per source/category/code, maps them to alarms (AlarmRules ->
// AlarmManager), sends SNMP traps, watches heartbeats, writes periodic status JSON / CSV event logs and
// serves an HTTP status API + dashboard. Configuration (all keys optional):
// {
//   "name": "MATS monitor",
//   "sources": [ { "id": "s1", "name": "Service 1", "url": "udp://239.1.1.1:1234", "enabled": true } ],
//   "rules": { "rules": [...] } | "default",
//   "alarmDefinitions": [ { "code": "...", "severity": "error", "debounceSec": 0, "autoClearSec": 0, "snmpEnabled": true } ],
//   "snmp": { "enabled": true, "targets": [ { "host": "127.0.0.1", "port": 162, "community": "public", "version": 2, "inform": false } ],
//             "enterpriseOid": "1.3.6.1.4.1.53535.1", "heartbeatIntervalSec": 60,
//             "agent": { "enabled": false, "port": 161, "bindAddress": "0.0.0.0", "community": "public" } },
//   "heartbeats": [ { "key": "s1", "timeoutSec": 5, "alarmCode": "input_loss", "source": "s1", "message": "..." } ],
//   "reports": { "statusFile": "", "intervalSec": 5, "eventLogCsv": "", "eventLogMaxBytes": 10485760, "maxEventHistory": 10000 },
//   "http": { "enabled": false, "port": 8080, "bindAddress": "0.0.0.0" }
// }
// Event intake: onEvent() normalises Event::source to the configured source id (matching id, url or name;
// unknown sources are added as "dynamic"), counts the event, stores it in the bounded history, appends it to
// the CSV log, fans it out on eventBus() and finally evaluates the alarm rules (not for disabled sources).
// Alarm changes come back as category "Alarm" events (history/log/bus only, never re-evaluated by rules).
// SNMP traps (matsAlarmRaised/Cleared/Acknowledged, OIDs per docs/MATS-MIB.txt) are queued and sent from the
// timer thread (or from tick()/stop() when the engine is not started); "Updated" changes send no trap.
// HTTP routes: / (dashboard), /api/status, /api/health, /api/alarms, /api/alarms/active,
// /api/alarms/history?limit=, /api/events?limit=&source=&category=&code=&minSeverity=&pid=, /api/sources,
// /api/heartbeats, /api/rules, /api/config, /metrics (Prometheus text format). All read-only.
class MonitorEngine : public EventSink {
 public:
  MonitorEngine();
  ~MonitorEngine() override;
  MonitorEngine(const MonitorEngine&) = delete;
  MonitorEngine& operator=(const MonitorEngine&) = delete;

  Status configure(const Json& config);
  Json config() const;
  static Json defaultConfig();

  Status start();  // timer thread, HTTP server, SNMP agent
  void stop();
  bool running() const { return running_.load(); }

  // EventSink: feed every event here (thread-safe).
  void onEvent(const Event& e) override;
  // Heartbeat activity (service/PID/input alive), forwarded to HeartbeatMonitor.
  void noteActivity(const std::string& key, int64_t nowNs = 0);

  Json status() const;
  std::vector<Event> recentEvents(size_t limit = 100, const EventFilter& filter = EventFilter()) const;
  int64_t totalEvents() const;
  double uptimeSec() const;
  Health overallHealth() const;
  Health sourceHealth(const std::string& sourceId) const;
  std::vector<MonitorSource> sources() const;
  void addSource(const MonitorSource& s);
  bool removeSource(const std::string& id);
  const std::string& name() const { return name_; }

  AlarmManager& alarms() { return alarms_; }
  const AlarmManager& alarms() const { return alarms_; }
  AlarmRules& rules() { return rules_; }
  HeartbeatMonitor& heartbeats() { return heartbeats_; }
  SnmpTrapSender& snmp() { return snmp_; }
  HttpStatusServer* http() { return http_.get(); }
  SnmpAgent* snmpAgent() { return agent_.get(); }
  // All events (including re-emitted "Alarm" events) are fanned out here for GUI subscribers.
  EventBus& eventBus() { return bus_; }

  // Periodic work (normally driven by the internal timer thread; public for tests).
  void tick(int64_t nowWallNs = 0);
  Status writeStatusFile(const std::string& path) const;
  std::string dashboardHtml() const;
  bool handleHttp(const HttpStatusServer::Request& req, HttpStatusServer::Response* resp);

 private:
  struct TrapJob {
    Alarm alarm;
    AlarmChange change;
  };
  void timerMain();
  void onAlarmChange(const Alarm& a, AlarmChange change);
  std::string sourceIdFor(const Event& e, bool* enabled);  // caller holds mutex_
  // caller holds mutex_; `active` = alarms_.activeAlarms() snapshot
  Health healthFor(const std::string& sourceId, const SourceCounters* counters, bool enabled, const std::vector<Alarm>& active) const;
  Health overallHealthLocked(const std::vector<Alarm>& active) const;
  void logEventCsv(const Event& e);
  void sendPendingTraps();
  void updateAgentValues();
  std::string metricsText() const;

  // configuration
  Json config_;
  std::string name_ = "MATS monitor";
  std::vector<MonitorSource> sources_;
  bool snmpEnabled_ = false;
  double heartbeatIntervalSec_ = 60.0;
  std::string statusFile_;
  double statusIntervalSec_ = 5.0;
  std::string eventLogCsv_;
  int64_t eventLogMaxBytes_ = 10 * 1024 * 1024;
  size_t maxEventHistory_ = 10000;
  bool httpEnabled_ = false;
  HttpStatusServer::Options httpOptions_;
  bool agentEnabled_ = false;
  SnmpAgent::Options agentOptions_;

  // components
  AlarmManager alarms_;
  AlarmRules rules_;
  HeartbeatMonitor heartbeats_;
  SnmpTrapSender snmp_;
  std::unique_ptr<HttpStatusServer> http_;
  std::unique_ptr<SnmpAgent> agent_;
  EventBus bus_;

  // state
  mutable std::mutex mutex_;
  std::deque<Event> history_;
  std::map<std::string, SourceCounters> counters_;
  SourceCounters totals_;
  int64_t startedWallNs_ = 0;
  int64_t startedMonoNs_ = 0;
  int64_t alarmsRaised_ = 0, alarmsCleared_ = 0;
  std::map<std::string, int64_t> activity_;  // noteActivity() key -> last wall ns
  // trap queue
  mutable std::mutex trapMutex_;
  std::deque<TrapJob> trapQueue_;
  std::atomic<bool> trapPending_{false};
  int64_t trapsDropped_ = 0;
  int64_t trapsFailed_ = 0;
  std::string lastTrapError_;
  // csv log
  std::mutex logMutex_;
  std::ofstream log_;
  int64_t logBytes_ = 0;
  bool logOpenFailed_ = false;
  // timer
  std::thread timer_;
  std::atomic<bool> running_{false};
  std::mutex timerMutex_;
  std::condition_variable timerCv_;
  int64_t lastStatusWriteNs_ = 0;
  int64_t lastHeartbeatTrapNs_ = 0;
  int alarmListenerId_ = 0;
};

}  // namespace monitor
}  // namespace mats
