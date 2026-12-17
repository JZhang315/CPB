#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "mats/core/Csv.h"
#include "mats/core/Time.h"
#include "mats/monitor/MonitorEngine.h"
#include "test_net.h"

using namespace mats;
using namespace mats::monitor;
namespace fs = std::filesystem;

namespace {
constexpr int64_t kSec = 1000000000LL;
constexpr int64_t kT0 = 1700000000LL * kSec;

Event ev(const std::string& source, const std::string& category, const std::string& code, Severity sev, int64_t t, int pid = -1) {
  Event e;
  e.wallTimeNs = t;
  e.source = source;
  e.category = category;
  e.code = code;
  e.severity = sev;
  e.pid = pid;
  e.message = code;
  return e;
}

Json cfg(const std::string& text) {
  std::string err;
  Json j = Json::parse(text, &err);
  EXPECT_TRUE(err.empty()) << err;
  return j;
}

struct TempDir {
  fs::path path;
  TempDir() {
    path = fs::temp_directory_path() / ("mats_monitor_test_" + std::to_string(nowWallNs()));
    fs::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string file(const std::string& name) const { return (path / name).string(); }
};

std::string readAll(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

// Receives datagrams until a trap with the given notification OID arrives (heartbeats etc. are skipped).
bool waitTrap(mats_test::UdpReceiver& rx, const Oid& trapOid, SnmpMessage* out, int timeoutMs = 3000) {
  for (int i = 0; i < 20; ++i) {
    const std::vector<uint8_t> pkt = rx.receive(timeoutMs);
    if (pkt.empty()) return false;
    SnmpMessage m;
    if (!SnmpMessage::decode(pkt.data(), pkt.size(), &m)) continue;
    const VarBind* t = m.find(Oid(oids::kSnmpTrapOid));
    if (t && t->value.oid == trapOid) {
      *out = m;
      return true;
    }
  }
  return false;
}
}  // namespace

TEST(MonitorEngine, DefaultsAndHealthGrey) {
  MonitorEngine e;
  EXPECT_GT(e.rules().size(), 0u);  // built-in rule set loaded by default
  EXPECT_EQ(e.overallHealth(), Health::Grey);
  EXPECT_EQ(e.totalEvents(), 0);
  const Json st = e.status();
  EXPECT_EQ(st["health"].asString(), "grey");
  EXPECT_EQ(st["alarms"]["activeCount"].asInt(), 0);
  EXPECT_STREQ(healthName(Health::Red), "red");
  // default config round trips through configure()
  EXPECT_TRUE(e.configure(MonitorEngine::defaultConfig()).ok());
  EXPECT_TRUE(e.configure(e.config()).ok());
}

TEST(MonitorEngine, EventsBecomeAlarmsAndHealth) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"name": "unit", "sources": [
      {"id": "s1", "name": "Service 1", "url": "udp://239.1.1.1:1234"},
      {"id": "s2", "name": "Service 2", "url": "udp://239.1.1.2:1234"}]})")).ok());
  EventRecorder rec;
  e.eventBus().addListener([&](const Event& x) { rec.onEvent(x); });

  // events may carry the URL: normalised to the source id
  e.onEvent(ev("udp://239.1.1.1:1234", "ETR290.P1", "TS_sync_loss", Severity::Error, kT0));
  e.onEvent(ev("s2", "PSI", "PAT_version_change", Severity::Info, kT0));
  EXPECT_EQ(e.totalEvents(), 2);
  Alarm a;
  ASSERT_TRUE(e.alarms().findActive("TS_sync_loss", "s1", &a));
  EXPECT_EQ(a.severity, Severity::Critical);
  EXPECT_EQ(e.sourceHealth("s1"), Health::Red);
  EXPECT_EQ(e.sourceHealth("s2"), Health::Yellow);  // info alarm (PSI change) -> yellow per MATS-MIB
  EXPECT_EQ(e.overallHealth(), Health::Red);

  // the bus saw the original events plus the alarm echoes
  size_t alarmEvents = 0;
  for (const auto& x : rec.events()) alarmEvents += x.category == "Alarm";
  EXPECT_EQ(alarmEvents, 2u);
  EXPECT_EQ(rec.events()[0].source, "s1");

  // auto clear (sync 5 s, PSI change 5 s)
  e.tick(kT0 + 6 * kSec);
  EXPECT_EQ(e.alarms().activeCount(), 0u);
  EXPECT_EQ(e.sourceHealth("s1"), Health::Green);
  EXPECT_EQ(e.overallHealth(), Health::Green);

  const Json st = e.status();
  EXPECT_EQ(st["name"].asString(), "unit");
  EXPECT_EQ(st["alarms"]["raisedTotal"].asInt(), 2);
  EXPECT_EQ(st["alarms"]["clearedTotal"].asInt(), 2);
  ASSERT_EQ(st["sources"].size(), 2u);
  EXPECT_EQ(st["sources"][0]["id"].asString(), "s1");
  EXPECT_EQ(st["sources"][0]["counters"]["etr290P1"].asInt(), 1);
  EXPECT_EQ(st["sources"][0]["counters"]["byCode"]["TS_sync_loss"].asInt(), 1);
  EXPECT_EQ(st["totals"]["events"].asInt(), 2);
}

TEST(MonitorEngine, DynamicAndDisabledSources) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"sources": [{"id": "off", "enabled": false}]})")).ok());
  e.onEvent(ev("off", "ETR290.P1", "TS_sync_loss", Severity::Error, kT0));
  EXPECT_EQ(e.alarms().activeCount(), 0u);  // disabled: counted, no alarm
  EXPECT_EQ(e.totalEvents(), 1);
  EXPECT_EQ(e.sourceHealth("off"), Health::Grey);

  e.onEvent(ev("file.ts", "ETR290.P2", "CRC_error", Severity::Error, kT0));
  auto src = e.sources();
  ASSERT_EQ(src.size(), 2u);
  EXPECT_EQ(src[1].id, "file.ts");
  EXPECT_TRUE(src[1].dynamic);
  EXPECT_EQ(e.sourceHealth("file.ts"), Health::Red);

  // reconfiguring keeps dynamic sources, config() does not export them
  ASSERT_TRUE(e.configure(cfg(R"({"sources": [{"id": "a"}]})")).ok());
  EXPECT_EQ(e.sources().size(), 2u);
  EXPECT_EQ(e.config()["sources"].size(), 1u);

  EXPECT_TRUE(e.removeSource("file.ts"));
  EXPECT_FALSE(e.removeSource("file.ts"));
  EXPECT_EQ(e.alarms().activeCount(), 0u);  // its alarms were cleared

  MonitorSource s;
  s.id = "manual";
  s.name = "Manual";
  e.addSource(s);
  EXPECT_EQ(e.sources().back().name, "Manual");
}

TEST(MonitorEngine, PerPidAlarmCountsForSourceHealth) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"sources": [{"id": "s1"}]})")).ok());
  for (int i = 0; i < 6; ++i) e.onEvent(ev("s1", "ETR290.P1", "CC_error", Severity::Error, kT0 + i * 1000000LL, 0x44));
  EXPECT_TRUE(e.alarms().findActive("CC_error", "s1#68", nullptr));
  EXPECT_EQ(e.sourceHealth("s1"), Health::Red);
  EXPECT_EQ(e.status()["sources"][0]["activeAlarms"].asInt(), 1);
}

TEST(MonitorEngine, InvalidConfigurationRejectedAtomically) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"name": "keep"})")).ok());
  EXPECT_FALSE(e.configure(cfg(R"({"name": "x", "rules": {"rules": [{"type": "nope"}]}})")).ok());
  EXPECT_FALSE(e.configure(cfg(R"({"name": "x", "snmp": {"enterpriseOid": "abc"}})")).ok());
  EXPECT_FALSE(e.configure(cfg(R"({"name": "x", "snmp": {"targets": [{"host": "h", "port": 70000}]}})")).ok());
  EXPECT_FALSE(e.configure(cfg(R"({"name": "x", "sources": [{"id": "a"}, {"id": "a"}]})")).ok());
  EXPECT_FALSE(e.configure(cfg(R"({"name": "x", "heartbeats": [{"key": "k", "timeoutSec": 0}]})")).ok());
  EXPECT_FALSE(e.configure(cfg(R"({"name": "x", "rules": "whatever"})")).ok());
  EXPECT_FALSE(e.configure(Json(5)).ok());
  EXPECT_EQ(e.name(), "keep");
  ASSERT_TRUE(e.configure(cfg(R"({"rules": "none"})")).ok());
  EXPECT_EQ(e.rules().size(), 0u);
  ASSERT_TRUE(e.configure(cfg(R"({"rules": [{"id": "only", "category": "QoS", "alarmCode": "qos"}]})")).ok());
  EXPECT_EQ(e.rules().size(), 1u);
  e.onEvent(ev("x", "QoS", "rtp_loss", Severity::Warning, kT0));
  EXPECT_TRUE(e.alarms().findActive("qos", "x", nullptr));
}

TEST(MonitorEngine, RecentEventsFilter) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"rules": "none", "reports": {"maxEventHistory": 5}})")).ok());
  for (int i = 0; i < 8; ++i)
    e.onEvent(ev(i % 2 ? "a" : "b", "ETR290.P" + std::to_string(1 + i % 3), "code" + std::to_string(i),
                 i % 2 ? Severity::Error : Severity::Info, kT0 + i * kSec, i));
  auto all = e.recentEvents(100);
  ASSERT_EQ(all.size(), 5u);  // bounded history
  EXPECT_EQ(all[0].code, "code7");  // newest first
  EventFilter f;
  f.source = "a";
  EXPECT_EQ(e.recentEvents(100, f).size(), 3u);  // 3,5,7
  f = EventFilter();
  f.minSeverity = Severity::Error;
  f.category = "ETR290.P?";
  EXPECT_EQ(e.recentEvents(2, f).size(), 2u);
  f = EventFilter();
  f.code = "code[*";
  EXPECT_EQ(e.recentEvents(100, f).size(), 0u);
  f = EventFilter();
  f.pid = 6;
  ASSERT_EQ(e.recentEvents(100, f).size(), 1u);
  f = EventFilter();
  f.sinceWallNs = kT0 + 6 * kSec;
  EXPECT_EQ(e.recentEvents(100, f).size(), 2u);
}

TEST(MonitorEngine, HeartbeatAlarmFromConfig) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"sources": [{"id": "s1"}],
      "heartbeats": [{"key": "s1", "timeoutSec": 2, "alarmCode": "input_loss", "severity": "critical"}]})")).ok());
  const int64_t now = nowWallNs();  // heartbeat armed at configure() time (wall clock)
  e.noteActivity("s1", now);
  e.tick(now + 1 * kSec);
  EXPECT_EQ(e.alarms().activeCount(), 0u);
  EXPECT_EQ(e.sourceHealth("s1"), Health::Green);  // activity counts as data
  e.tick(now + 4 * kSec);
  Alarm a;
  ASSERT_TRUE(e.alarms().findActive("input_loss", "s1", &a));
  EXPECT_EQ(a.severity, Severity::Critical);
  EXPECT_EQ(e.sourceHealth("s1"), Health::Red);
  e.noteActivity("s1", now + 5 * kSec);
  EXPECT_EQ(e.alarms().activeCount(), 0u);
  EXPECT_EQ(e.config()["heartbeats"].size(), 1u);
}

TEST(MonitorEngine, SnmpTrapsOnRaiseAndClear) {
  mats_test::UdpReceiver rx;
  ASSERT_TRUE(rx.ok());
  MonitorEngine e;
  const std::string c = R"({"name": "trap-test", "snmp": {"targets": [{"host": "127.0.0.1", "port": )" + std::to_string(rx.port()) +
                        R"(, "community": "mon"}], "heartbeatIntervalSec": 10},
      "alarmDefinitions": [{"code": "quiet_code", "snmpEnabled": false}]})";
  ASSERT_TRUE(e.configure(cfg(c)).ok());
  EXPECT_TRUE(e.config()["snmp"]["enabled"].asBool());  // enabled implicitly by having targets

  e.onEvent(ev("s1", "ETR290.P1", "TS_sync_loss", Severity::Error, kT0));
  e.onEvent(ev("s1", "ETR290.P1", "TS_sync_loss", Severity::Error, kT0 + 100));  // Updated: no second trap
  e.tick(kT0 + kSec);  // engine not started: tick() flushes the trap queue
  SnmpMessage m;
  ASSERT_TRUE(waitTrap(rx, e.snmp().mib().alarmRaised(), &m));
  EXPECT_EQ(m.community, "mon");
  EXPECT_EQ(m.find(e.snmp().mib().alarmCode().child(0))->value.bytes, "TS_sync_loss");
  EXPECT_EQ(m.find(e.snmp().mib().alarmSeverity().child(0))->value.intValue, 4);
  EXPECT_EQ(m.find(e.snmp().mib().alarmSource().child(0))->value.bytes, "s1");

  e.tick(kT0 + 7 * kSec);  // auto clear after 5 s
  ASSERT_TRUE(waitTrap(rx, e.snmp().mib().alarmCleared(), &m));
  EXPECT_EQ(m.find(e.snmp().mib().alarmSeverity().child(0))->value.intValue, 5);
  EXPECT_EQ(m.find(e.snmp().mib().alarmState().child(0))->value.intValue, 2);

  // heartbeat trap: first tick arms the interval, the next after 10 s sends
  e.tick(kT0 + 20 * kSec);
  ASSERT_TRUE(waitTrap(rx, e.snmp().mib().heartbeat(), &m));
  EXPECT_EQ(m.find(e.snmp().mib().name().child(0))->value.bytes, "trap-test");
  EXPECT_EQ(m.find(e.snmp().mib().systemStatus().child(0))->value.intValue, 1);  // green

  // alarm definition with snmpEnabled=false -> no trap
  e.onEvent(ev("s1", "Container", "quiet_code", Severity::Error, kT0 + 21 * kSec));
  e.tick(kT0 + 21 * kSec);
  EXPECT_TRUE(rx.receive(300).empty());
  EXPECT_TRUE(e.alarms().findActive("quiet_code", "s1", nullptr));
  EXPECT_GE(e.status()["snmp"]["stats"]["sent"].asInt(), 3);
}

TEST(MonitorEngine, StartedEngineSendsTrapsFromTimerThread) {
  mats_test::UdpReceiver rx;
  ASSERT_TRUE(rx.ok());
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"snmp": {"enabled": true, "heartbeatIntervalSec": 0, "targets": [{"port": )" +
                              std::to_string(rx.port()) + "}]}}"))
                  .ok());
  ASSERT_TRUE(e.start().ok());
  EXPECT_TRUE(e.running());
  EXPECT_FALSE(e.start().ok());
  Event x = ev("live", "QoS", "service_loss", Severity::Error, 0);  // wall time filled in by the engine
  e.onEvent(x);
  SnmpMessage m;
  EXPECT_TRUE(waitTrap(rx, e.snmp().mib().alarmRaised(), &m));
  e.stop();
  EXPECT_FALSE(e.running());
  e.stop();  // idempotent
}

TEST(MonitorEngine, StatusFileAndCsvLog) {
  TempDir dir;
  const std::string status = dir.file("status.json");
  const std::string log = dir.file("events.csv");
  MonitorEngine e;
  Json c = cfg(R"({"reports": {"intervalSec": 1, "eventLogMaxBytes": 600}})");
  c["reports"]["statusFile"] = status;
  c["reports"]["eventLogCsv"] = log;
  ASSERT_TRUE(e.configure(c).ok());
  e.onEvent(ev("s1", "ETR290.P1", "TS_sync_loss", Severity::Error, kT0));
  e.tick(kT0 + kSec);
  ASSERT_TRUE(fs::exists(status));
  Json parsed;
  std::string err;
  ASSERT_TRUE(Json::parseFile(status, &parsed, &err)) << err;
  EXPECT_EQ(parsed["alarms"]["activeCount"].asInt(), 1);
  EXPECT_FALSE(fs::exists(status + ".tmp"));

  const auto rows = parseCsv(readAll(log));
  ASSERT_GE(rows.size(), 3u);  // header, event, alarm echo
  EXPECT_EQ(rows[0][0], "time");
  EXPECT_EQ(rows[1][3], "TS_sync_loss");
  EXPECT_EQ(rows[2][2], "Alarm");

  // rotation once the log exceeds eventLogMaxBytes
  for (int i = 0; i < 20; ++i) e.onEvent(ev("s1", "Info", "filler_event_" + std::to_string(i), Severity::Info, kT0 + 2 * kSec));
  e.onEvent(ev("s1", "Info", "last", Severity::Info, kT0 + 3 * kSec));  // the loop may have ended on a rotation
  EXPECT_TRUE(fs::exists(log + ".1"));
  EXPECT_LE(fs::file_size(log), 700u);
  EXPECT_EQ(parseCsv(readAll(log))[0][0], "time");  // new file starts with a header
}

TEST(MonitorEngine, HandleHttpRoutes) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"name": "<b>x</b>", "sources": [{"id": "s1"}]})")).ok());
  e.onEvent(ev("s1", "ETR290.P1", "TS_sync_loss", Severity::Error, kT0));
  HttpStatusServer::Request rq;
  HttpStatusServer::Response rs;
  rq.method = "GET";
  rq.path = "/api/status";
  ASSERT_TRUE(e.handleHttp(rq, &rs));
  EXPECT_EQ(Json::parse(rs.body)["alarms"]["activeCount"].asInt(), 1);
  rq.path = "/api/events";
  rq.params["category"] = "ETR290.*";
  ASSERT_TRUE(e.handleHttp(rq, &rs));
  EXPECT_EQ(Json::parse(rs.body).size(), 1u);
  rq.params.clear();
  rq.path = "/";
  ASSERT_TRUE(e.handleHttp(rq, &rs));
  EXPECT_NE(rs.body.find("&lt;b&gt;x&lt;/b&gt;"), std::string::npos);  // name is HTML escaped
  EXPECT_EQ(rs.body.find("<b>x</b>"), std::string::npos);
  rq.path = "/metrics";
  ASSERT_TRUE(e.handleHttp(rq, &rs));
  EXPECT_NE(rs.body.find("mats_active_alarms 1"), std::string::npos) << rs.body;
  EXPECT_NE(rs.body.find("mats_health 3"), std::string::npos);
  for (const char* p : {"/api/health", "/api/alarms", "/api/alarms/active", "/api/alarms/history", "/api/sources", "/api/heartbeats",
                        "/api/rules", "/api/config"}) {
    rq.path = p;
    ASSERT_TRUE(e.handleHttp(rq, &rs)) << p;
    std::string err;
    Json::parse(rs.body, &err);
    EXPECT_TRUE(err.empty()) << p << ": " << err;
  }
  rq.path = "/nope";
  EXPECT_FALSE(e.handleHttp(rq, &rs));
}

TEST(MonitorEngine, HttpAndSnmpAgentLoopback) {
  MonitorEngine e;
  ASSERT_TRUE(e.configure(cfg(R"({"name": "loop", "http": {"enabled": true, "port": 0, "bindAddress": "127.0.0.1"},
      "snmp": {"agent": {"enabled": true, "port": 0, "bindAddress": "127.0.0.1", "community": "ro"}}})")).ok());
  ASSERT_TRUE(e.start().ok());
  ASSERT_NE(e.http(), nullptr);
  ASSERT_NE(e.snmpAgent(), nullptr);
  e.onEvent(ev("s1", "Video", "video_decode_error", Severity::Warning, 0));
  e.onEvent(ev("s1", "ETR290.P2", "CRC_error", Severity::Error, 0));

  const auto st = mats_test::httpRequest(e.http()->port(), "/api/status");
  ASSERT_EQ(st.status, 200) << st.headers;
  EXPECT_NE(st.headers.find("application/json"), std::string::npos);
  std::string err;
  const Json j = Json::parse(st.body, &err);
  ASSERT_TRUE(err.empty()) << err;
  EXPECT_EQ(j["name"].asString(), "loop");
  EXPECT_EQ(j["health"].asString(), "red");
  EXPECT_EQ(j["totals"]["events"].asInt(), 2);

  const auto ev2 = mats_test::httpRequest(e.http()->port(), "/api/events?limit=1&minSeverity=error");
  ASSERT_EQ(ev2.status, 200);
  const Json evj = Json::parse(ev2.body);
  ASSERT_EQ(evj.size(), 1u);
  EXPECT_EQ(evj[0]["severity"].asString(), "error");

  const auto home = mats_test::httpRequest(e.http()->port(), "/");
  EXPECT_EQ(home.status, 200);
  EXPECT_NE(home.body.find("<html"), std::string::npos);
  EXPECT_EQ(mats_test::httpRequest(e.http()->port(), "/does/not/exist").status, 404);
  EXPECT_EQ(mats_test::httpRequest(e.http()->port(), "/api/status", "DELETE").status, 405);
  const auto head = mats_test::httpRequest(e.http()->port(), "/api/status", "HEAD");
  EXPECT_EQ(head.status, 200);
  EXPECT_TRUE(head.body.empty());

  // SNMP agent answers with the MATS-MIB status scalars
  mats_test::UdpReceiver client;
  const MatsMib& mib = e.snmp().mib();
  SnmpMessage rq;
  rq.version = 1;
  rq.community = "ro";
  rq.pduType = ber::kGetRequest;
  rq.requestId = 9;
  rq.varbinds.emplace_back(mib.systemStatus().child(0), ber::Value::null());
  rq.varbinds.emplace_back(mib.name().child(0), ber::Value::null());
  rq.varbinds.emplace_back(mib.sourceCount().child(0), ber::Value::null());
  e.tick();  // refresh agent values now
  ASSERT_TRUE(client.sendTo(rq.encode(), e.snmpAgent()->port()));
  const auto pkt = client.receive(3000);
  SnmpMessage resp;
  ASSERT_TRUE(SnmpMessage::decode(pkt.data(), pkt.size(), &resp));
  ASSERT_EQ(resp.varbinds.size(), 3u);
  EXPECT_EQ(resp.varbinds[0].value.intValue, 3);  // red
  EXPECT_EQ(resp.varbinds[1].value.bytes, "loop");
  EXPECT_EQ(resp.varbinds[2].value.uintValue, 1u);
  e.stop();
}

TEST(MonitorEngine, StartFailsCleanlyOnPortConflict) {
  MonitorEngine a;
  ASSERT_TRUE(a.configure(cfg(R"({"http": {"enabled": true, "port": 0, "bindAddress": "127.0.0.1"}})")).ok());
  ASSERT_TRUE(a.start().ok());
  MonitorEngine b;
  Json c = cfg(R"({"http": {"enabled": true, "bindAddress": "127.0.0.1"}})");
  c["http"]["port"] = int(a.http()->port());
  ASSERT_TRUE(b.configure(c).ok());
  EXPECT_FALSE(b.start().ok());
  EXPECT_FALSE(b.running());
  a.stop();
}
