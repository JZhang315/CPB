#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "mats/core/Event.h"
#include "mats/monitor/AlarmManager.h"
#include "mats/monitor/AlarmRules.h"
#include "mats/monitor/HeartbeatMonitor.h"

using namespace mats;
using namespace mats::monitor;

namespace {
constexpr int64_t kSec = 1000000000LL;
constexpr int64_t kT0 = 1700000000LL * kSec;  // fixed synthetic wall clock

Event makeEvent(const std::string& category, const std::string& code, Severity sev, int64_t t, int pid = -1,
                const std::string& source = "in1") {
  Event e;
  e.wallTimeNs = t;
  e.source = source;
  e.category = category;
  e.code = code;
  e.severity = sev;
  e.pid = pid;
  e.message = code + " happened";
  return e;
}

struct ChangeLog {
  std::vector<std::pair<std::string, AlarmChange>> changes;
  void attach(AlarmManager& m) {
    m.addListener([this](const Alarm& a, AlarmChange c) { changes.emplace_back(a.code, c); });
  }
  int count(AlarmChange c) const {
    int n = 0;
    for (const auto& x : changes) n += x.second == c;
    return n;
  }
};
}  // namespace

// ---------------------------------------------------------------- AlarmManager
TEST(AlarmManager, RaiseUpdateClear) {
  AlarmManager m;
  ChangeLog log;
  log.attach(m);
  const int64_t id = m.raise("CC_error", "in1", "first", Json(), kT0);
  EXPECT_GT(id, 0);
  EXPECT_EQ(m.activeCount(), 1u);
  EXPECT_EQ(m.raise("CC_error", "in1", "second", Json(), kT0 + kSec), id);  // same key -> same alarm
  Alarm a;
  ASSERT_TRUE(m.findActive("CC_error", "in1", &a));
  EXPECT_EQ(a.count, 2);
  EXPECT_EQ(a.message, "second");
  EXPECT_EQ(a.state, AlarmState::Active);
  EXPECT_EQ(a.raisedAt, kT0);
  EXPECT_TRUE(m.clear("CC_error", "in1", kT0 + 3 * kSec));
  EXPECT_EQ(m.activeCount(), 0u);
  EXPECT_FALSE(m.clear("CC_error", "in1", kT0 + 4 * kSec));
  ASSERT_EQ(log.changes.size(), 3u);
  EXPECT_EQ(log.changes[0].second, AlarmChange::Raised);
  EXPECT_EQ(log.changes[1].second, AlarmChange::Updated);
  EXPECT_EQ(log.changes[2].second, AlarmChange::Cleared);
  auto hist = m.history();
  ASSERT_EQ(hist.size(), 1u);
  EXPECT_EQ(hist[0].state, AlarmState::Cleared);
  auto stats = m.statistics();
  EXPECT_EQ(stats["CC_error"].raised, 1);
  EXPECT_EQ(stats["CC_error"].cleared, 1);
  EXPECT_EQ(stats["CC_error"].totalActiveNs, 3 * kSec);
  // a new raise after a clear creates a new alarm instance
  EXPECT_NE(m.raise("CC_error", "in1", "again", Json(), kT0 + 5 * kSec), id);
}

TEST(AlarmManager, SeparateSourcesAndSeverity) {
  AlarmManager m;
  AlarmDefinition d;
  d.code = "warn_code";
  d.severity = Severity::Warning;
  m.setDefinition(d);
  m.raise("warn_code", "a", "", Json(), kT0);
  m.raise("CC_error", "b", "", Json(), kT0);
  EXPECT_EQ(m.activeCount(), 2u);
  EXPECT_EQ(m.activeCount("a"), 1u);
  bool any = false;
  EXPECT_EQ(m.highestActiveSeverity("a", &any), Severity::Warning);
  EXPECT_TRUE(any);
  EXPECT_EQ(m.highestActiveSeverity(), Severity::Error);  // default definition severity
  m.highestActiveSeverity("nobody", &any);
  EXPECT_FALSE(any);
  m.clearAll("a", kT0 + kSec);
  EXPECT_EQ(m.activeCount(), 1u);
  m.clearAll(std::string(), kT0 + kSec);
  EXPECT_EQ(m.activeCount(), 0u);
}

TEST(AlarmManager, DisabledDefinitionSuppresses) {
  AlarmManager m;
  AlarmDefinition d;
  d.code = "noise";
  d.enabled = false;
  m.setDefinition(d);
  EXPECT_EQ(m.raise("noise", "x", "", Json(), kT0), 0);
  EXPECT_EQ(m.activeCount(), 0u);
}

TEST(AlarmManager, DebounceRequiresRepeat) {
  AlarmManager m;
  AlarmDefinition d;
  d.code = "flaky";
  d.debounceSec = 2.0;
  m.setDefinition(d);
  m.raise("flaky", "s", "", Json(), kT0);
  EXPECT_EQ(m.activeCount(), 0u);
  EXPECT_EQ(m.pendingAlarms().size(), 1u);
  m.tick(kT0 + 1 * kSec);
  EXPECT_EQ(m.pendingAlarms().size(), 1u);
  // not repeated within the window -> dropped
  m.tick(kT0 + 3 * kSec);
  EXPECT_EQ(m.pendingAlarms().size(), 0u);
  EXPECT_EQ(m.activeCount(), 0u);
  // repeated -> becomes active once the debounce time has elapsed
  m.raise("flaky", "s", "", Json(), kT0 + 10 * kSec);
  m.raise("flaky", "s", "", Json(), kT0 + 11 * kSec);
  EXPECT_EQ(m.activeCount(), 0u);
  m.raise("flaky", "s", "", Json(), kT0 + 12 * kSec);
  EXPECT_EQ(m.activeCount(), 1u);
}

TEST(AlarmManager, DebounceWithoutRepeatActivatesUnlessCleared) {
  AlarmManager m;
  AlarmDefinition d;
  d.code = "black";
  d.debounceSec = 2.0;
  d.debounceRequiresRepeat = false;
  m.setDefinition(d);
  m.raise("black", "s", "", Json(), kT0);
  m.tick(kT0 + kSec);
  EXPECT_EQ(m.activeCount(), 0u);
  m.tick(kT0 + 2 * kSec);
  EXPECT_EQ(m.activeCount(), 1u);
  // a short condition that ends inside the debounce window never becomes active
  m.raise("black", "t", "", Json(), kT0 + 10 * kSec);
  EXPECT_FALSE(m.clear("black", "t", kT0 + 11 * kSec));
  m.tick(kT0 + 20 * kSec);
  EXPECT_EQ(m.activeCount("t"), 0u);
}

TEST(AlarmManager, AutoClearAndHysteresis) {
  AlarmManager m;
  AlarmDefinition d;
  d.code = "auto";
  d.autoClearSec = 5.0;
  m.setDefinition(d);
  m.raise("auto", "s", "", Json(), kT0);
  m.touch("auto", "s", kT0 + 4 * kSec);
  m.tick(kT0 + 8 * kSec);  // 4 s since the touch
  EXPECT_EQ(m.activeCount(), 1u);
  m.tick(kT0 + 10 * kSec);
  EXPECT_EQ(m.activeCount(), 0u);

  AlarmDefinition h;
  h.code = "hyst";
  h.hysteresisSec = 3.0;
  m.setDefinition(h);
  m.raise("hyst", "s", "", Json(), kT0);
  EXPECT_TRUE(m.clear("hyst", "s", kT0 + kSec));  // accepted but deferred
  EXPECT_EQ(m.activeCount(), 1u);
  m.tick(kT0 + 2 * kSec);
  EXPECT_EQ(m.activeCount(), 1u);
  m.tick(kT0 + 3 * kSec);
  EXPECT_EQ(m.activeCount(), 0u);
}

TEST(AlarmManager, AcknowledgeAndEventSink) {
  AlarmManager m;
  EventRecorder rec;
  m.setEventSink(&rec);
  const int64_t id = m.raise("x", "s", "msg", Json(), kT0);
  EXPECT_TRUE(m.acknowledge(id));
  EXPECT_FALSE(m.acknowledge(9999));
  Alarm a;
  ASSERT_TRUE(m.find(id, &a));
  EXPECT_TRUE(a.acknowledged);
  m.raise("x", "s", "msg2", Json(), kT0 + kSec);  // Updated: not re-emitted as event
  m.clear("x", "s", kT0 + 2 * kSec);
  const auto ev = rec.events();
  ASSERT_EQ(ev.size(), 3u);  // raised, acknowledged, cleared
  EXPECT_EQ(ev[0].category, "Alarm");
  EXPECT_EQ(ev[0].code, "x");
  EXPECT_EQ(ev[0].details.get("change", ""), "raised");
  EXPECT_EQ(ev[1].details.get("change", ""), "acknowledged");
  EXPECT_EQ(ev[2].details.get("change", ""), "cleared");
  EXPECT_EQ(ev[2].severity, Severity::Info);
  EXPECT_EQ(ev[2].wallTimeNs, kT0 + 2 * kSec);
  m.setEventSink(nullptr);
}

TEST(AlarmManager, JsonRoundTripOfDefinitions) {
  AlarmDefinition d;
  d.code = "abc";
  d.severity = Severity::Critical;
  d.debounceSec = 1.5;
  d.autoClearSec = 7;
  d.snmpEnabled = false;
  const AlarmDefinition r = AlarmDefinition::fromJson(d.toJson());
  EXPECT_EQ(r.code, "abc");
  EXPECT_EQ(r.severity, Severity::Critical);
  EXPECT_DOUBLE_EQ(r.debounceSec, 1.5);
  EXPECT_DOUBLE_EQ(r.autoClearSec, 7.0);
  EXPECT_FALSE(r.snmpEnabled);
  AlarmManager m;
  m.raise("abc", "s", "m", Json(), kT0);
  const Json j = m.toJson();
  EXPECT_EQ(j["activeCount"].asInt(), 1);
  EXPECT_EQ(j["active"][0]["code"].asString(), "abc");
}

TEST(AlarmManager, HistoryLimit) {
  AlarmManager m;
  m.setHistoryLimit(3);
  for (int i = 0; i < 10; ++i) {
    m.raise("c" + std::to_string(i), "s", "", Json(), kT0 + i * kSec);
    m.clear("c" + std::to_string(i), "s", kT0 + i * kSec + 1);
  }
  const auto h = m.history(100);
  ASSERT_EQ(h.size(), 3u);
  EXPECT_EQ(h[0].code, "c9");  // newest first
}

// ---------------------------------------------------------------- AlarmRules
TEST(AlarmRules, GlobMatch) {
  EXPECT_TRUE(AlarmRules::globMatch("", "anything"));
  EXPECT_TRUE(AlarmRules::globMatch("ETR290.*", "ETR290.P1"));
  EXPECT_FALSE(AlarmRules::globMatch("ETR290.*", "PSI"));
  EXPECT_TRUE(AlarmRules::globMatch("*CC*", "CC_error"));
  EXPECT_TRUE(AlarmRules::globMatch("P?T_error", "PAT_error"));
  EXPECT_FALSE(AlarmRules::globMatch("P?T_error", "PAT_error_2"));
  EXPECT_TRUE(AlarmRules::globMatch("*_loss", "input_loss"));
  EXPECT_TRUE(AlarmRules::globMatch("a*b*c", "aXXbYYc"));
  EXPECT_FALSE(AlarmRules::globMatch("a*b*c", "aXXbYY"));
  EXPECT_TRUE(AlarmRules::globMatch("*", ""));
}

TEST(AlarmRules, DefaultsLoad) {
  AlarmRules r;
  ASSERT_TRUE(r.loadDefaults().ok());
  EXPECT_GT(r.size(), 20u);
  // round trip through JSON keeps the rule count
  AlarmRules r2;
  ASSERT_TRUE(r2.fromJson(r.toJson()).ok());
  EXPECT_EQ(r2.size(), r.size());
}

TEST(AlarmRules, InvalidJsonRejected) {
  AlarmRules r;
  EXPECT_FALSE(r.fromJson(Json::parse(R"({"rules": [{"id": "x", "type": "bogus"}]})")).ok());
  EXPECT_FALSE(r.fromJson(Json::parse(R"({"rules": [{"id": "x", "codes": [1, 2]}]})")).ok());
  EXPECT_FALSE(r.fromJson(Json::parse(R"({"norules": 1})")).ok());
  EXPECT_TRUE(r.fromJson(Json::parse(R"([{"id": "x", "codes": "CC_error"}])")).ok());
  EXPECT_EQ(r.size(), 1u);
}

TEST(AlarmRules, DefaultSyncLossIsCriticalAndAutoClears) {
  AlarmRules rules;
  ASSERT_TRUE(rules.loadDefaults().ok());
  AlarmManager m;
  EXPECT_EQ(rules.process(makeEvent("ETR290.P1", "TS_sync_loss", Severity::Error, kT0), m), 1);
  Alarm a;
  ASSERT_TRUE(m.findActive("TS_sync_loss", "in1", &a));
  EXPECT_EQ(a.severity, Severity::Critical);
  EXPECT_EQ(a.details.get("rule", ""), "etr290_sync");
  m.tick(kT0 + 4 * kSec);
  EXPECT_EQ(m.activeCount(), 1u);
  m.tick(kT0 + 6 * kSec);  // autoClearSec 5
  EXPECT_EQ(m.activeCount(), 0u);
}

TEST(AlarmRules, RateRulePerPid) {
  AlarmRules rules;
  ASSERT_TRUE(rules.loadDefaults().ok());
  AlarmManager m;
  // 4 CC errors within 1 s: below the threshold (5)
  for (int i = 0; i < 4; ++i) rules.process(makeEvent("ETR290.P1", "CC_error", Severity::Error, kT0 + i * 100000000LL, 0x100), m);
  EXPECT_EQ(m.activeCount(), 0u);
  rules.process(makeEvent("ETR290.P1", "CC_error", Severity::Error, kT0 + 400000000LL, 0x100), m);
  Alarm a;
  ASSERT_TRUE(m.findActive("CC_error", "in1#256", &a));
  EXPECT_EQ(a.pid, 0x100);
  EXPECT_NE(a.message.find("5 continuity errors"), std::string::npos) << a.message;
  EXPECT_NE(a.message.find("0x0100"), std::string::npos) << a.message;
  // another PID is tracked separately
  rules.process(makeEvent("ETR290.P1", "CC_error", Severity::Error, kT0, 0x200), m);
  EXPECT_FALSE(m.findActive("CC_error", "in1#512", nullptr));
  // below threshold events keep the alarm alive; then silence -> rule tick clears it
  rules.process(makeEvent("ETR290.P1", "CC_error", Severity::Error, kT0 + 8 * kSec, 0x100), m);
  rules.tick(kT0 + 12 * kSec, m);
  m.tick(kT0 + 12 * kSec);
  EXPECT_TRUE(m.findActive("CC_error", "in1#256", nullptr));
  rules.tick(kT0 + 19 * kSec, m);
  EXPECT_FALSE(m.findActive("CC_error", "in1#256", nullptr));
}

TEST(AlarmRules, ClearCodesAndDebounce) {
  AlarmRules rules;
  ASSERT_TRUE(rules.loadDefaults().ok());
  AlarmManager m;
  rules.process(makeEvent("Video", "black_frame_start", Severity::Warning, kT0), m);
  EXPECT_EQ(m.activeCount(), 0u);  // debounce 2 s, no repeat needed
  m.tick(kT0 + 2 * kSec);
  Alarm a;
  ASSERT_TRUE(m.findActive("video_black", "in1", &a));
  EXPECT_EQ(a.severity, Severity::Error);
  m.tick(kT0 + 100 * kSec);  // autoClearSec 0: stays until the end event
  EXPECT_EQ(m.activeCount(), 1u);
  rules.process(makeEvent("Video", "black_frame_end", Severity::Info, kT0 + 101 * kSec), m);
  EXPECT_EQ(m.activeCount(), 0u);
}

TEST(AlarmRules, AlarmEchoAndInfoIgnored) {
  AlarmRules rules;
  ASSERT_TRUE(rules.loadDefaults().ok());
  AlarmManager m;
  EXPECT_EQ(rules.process(makeEvent("Alarm", "CC_error", Severity::Critical, kT0), m), 0);
  EXPECT_EQ(rules.process(makeEvent("Container", "some_info", Severity::Info, kT0), m), 0);
  EXPECT_EQ(rules.process(makeEvent("Container", "broken_box", Severity::Error, kT0), m), 1);  // any_error catch-all
  EXPECT_TRUE(m.findActive("broken_box", "in1", nullptr));
}

TEST(AlarmRules, CustomRuleFilteringAndTemplate) {
  AlarmRules rules;
  ASSERT_TRUE(rules.fromJson(Json::parse(R"({"rules": [
    {"id": "only_pid", "category": "PES", "codes": ["PES_*"], "pids": [33], "alarmCode": "pes_problem",
     "severity": "warning", "message": "{code} on {pid} svc {service} from {source}", "stop": false},
    {"id": "second", "category": "PES", "minSeverity": "error", "alarmCode": "pes_error"}
  ]})")).ok());
  AlarmManager m;
  Event e = makeEvent("PES", "PES_header_error", Severity::Error, kT0, 33);
  e.serviceId = 7;
  EXPECT_EQ(rules.process(e, m), 2);  // stop=false -> both rules
  Alarm a;
  ASSERT_TRUE(m.findActive("pes_problem", "in1", &a));
  EXPECT_EQ(a.severity, Severity::Warning);
  EXPECT_EQ(a.message, "PES_header_error on 33 (0x0021) svc 7 from in1");
  EXPECT_TRUE(m.findActive("pes_error", "in1", nullptr));
  Event other = makeEvent("PES", "PES_header_error", Severity::Warning, kT0, 34);
  EXPECT_EQ(rules.process(other, m), 0);  // wrong PID, below minSeverity
}

// ---------------------------------------------------------------- HeartbeatMonitor
TEST(HeartbeatMonitor, TimeoutRaisesAndActivityClears) {
  AlarmManager m;
  HeartbeatMonitor hb(&m);
  hb.expect("in1", 5.0, "input_loss", "in1", "", Severity::Critical, -1, -1, kT0);
  hb.tick(kT0 + 4 * kSec);
  EXPECT_FALSE(hb.isTimedOut("in1"));
  hb.tick(kT0 + 6 * kSec);  // never seen, armed 6 s ago
  EXPECT_TRUE(hb.isTimedOut("in1"));
  Alarm a;
  ASSERT_TRUE(m.findActive("input_loss", "in1", &a));
  EXPECT_EQ(a.severity, Severity::Critical);
  EXPECT_FALSE(a.details.get("everSeen", true));
  hb.tick(kT0 + 7 * kSec);  // no duplicate raise
  ASSERT_TRUE(m.findActive("input_loss", "in1", &a));
  EXPECT_EQ(a.count, 1);
  hb.noteActivity("in1", kT0 + 8 * kSec);
  EXPECT_FALSE(hb.isTimedOut("in1"));
  EXPECT_EQ(m.activeCount(), 0u);
  hb.tick(kT0 + 12 * kSec);
  EXPECT_FALSE(hb.isTimedOut("in1"));
  hb.tick(kT0 + 14 * kSec);
  EXPECT_TRUE(hb.isTimedOut("in1"));
  HeartbeatMonitor::State st;
  ASSERT_TRUE(hb.state("in1", &st));
  EXPECT_EQ(st.timeouts, 2);
  hb.remove("in1", kT0 + 15 * kSec);  // also clears the outstanding alarm
  EXPECT_EQ(m.activeCount(), 0u);
  EXPECT_EQ(hb.size(), 0u);
  hb.noteActivity("unknown", kT0);  // ignored
}

TEST(HeartbeatMonitor, OutstandingTimeoutSurvivesAutoClearDefinition) {
  AlarmManager m;
  AlarmDefinition d;
  d.code = "input_loss";
  d.autoClearSec = 5.0;  // e.g. created by the QoS rule
  m.setDefinition(d);
  HeartbeatMonitor hb(&m);
  hb.expect("in1", 2.0, "input_loss", "in1", "", Severity::Error, -1, -1, kT0);
  for (int s = 1; s <= 30; ++s) {
    hb.tick(kT0 + s * kSec);
    m.tick(kT0 + s * kSec);
  }
  EXPECT_TRUE(m.findActive("input_loss", "in1", nullptr));
}
