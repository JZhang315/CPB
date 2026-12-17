#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "mats/core/Time.h"
#include "mats/monitor/MonitorEngine.h"
#include "mats/monitor/WebDashboard.h"
#include "test_net.h"

using namespace mats;
using namespace mats::monitor;

namespace {
constexpr int64_t kMs = 1000000LL;

Json parseOk(const std::string& body) {
  std::string err;
  Json j = Json::parse(body, &err);
  EXPECT_TRUE(err.empty()) << err << "\n" << body.substr(0, 300);
  return j;
}

DashboardService service(const std::string& key, const std::string& input, int sid, const std::string& name, int vpid,
                         const std::string& type = "tv") {
  DashboardService s;
  s.key = key;
  s.inputId = input;
  s.serviceId = sid;
  s.name = name;
  s.type = type;
  if (vpid >= 0) s.pids.push_back({vpid, type == "radio" ? "Audio MPEG-1" : "Video MPEG-2"});
  return s;
}

Event etrEvent(const std::string& source, int prio, const std::string& code, int pid = -1, int sid = -1) {
  Event e;
  e.wallTimeNs = nowWallNs();
  e.source = source;
  e.category = "ETR290.P" + std::to_string(prio);
  e.code = code;
  e.severity = Severity::Error;
  e.pid = pid;
  e.serviceId = sid;
  e.message = code + " detected";
  return e;
}

// Fills a dashboard with two inputs, three services and some measurements.
void populate(WebDashboard& d) {
  d.setInput({"in1", "ABC-DVBC", "304MHz", "DVB-C"});
  d.setInput({"in2", "Studio feed", "UDP 239.1.1.1:1234", "UDP"});
  d.setService(service("in1:8101", "in1", 8101, "100%NL", 101));
  d.setService(service("in1:8102", "in1", 8102, "Juize FM", 102, "radio"));
  d.setService(service("in2:1", "in2", 1, "Studio", 165));
  d.setServiceVideo("in2:1", 1920, 1080, "H.264", 8e6);
  const int64_t t0 = nowWallNs() - 10000 * kMs;
  for (int i = 0; i < 10; ++i) d.pushVideoQuality("in2:1", t0 + i * 1000 * kMs, 1.0 + i, 40.0 + i, 5.0, 8e6 + i * 1e5);
  LoudnessReading r;
  r.serviceKey = "in1:8102";
  r.pid = 102;
  r.label = "MPEG-1 L2";
  r.momentary = -22.5;
  r.shortTerm = -23.2;
  r.integrated = -27.0;  // outside -23 +-1
  r.lra = 7.0;
  r.truePeak = -0.5;  // above -1 dBTP
  d.pushLoudness(r);
}
}  // namespace

TEST(WebDashboard, AssetsAreSelfContainedAndChunked) {
  const std::string html = WebDashboard::indexHtml();
  EXPECT_NE(html.find("<!DOCTYPE html>"), std::string::npos);
  EXPECT_NE(html.find("MATS"), std::string::npos);
  EXPECT_NE(html.find("Monitor"), std::string::npos);
  EXPECT_NE(html.find("id=\"app\""), std::string::npos);
  EXPECT_NE(html.find("/app.js"), std::string::npos);
  for (const char* nav : {"Home", "Services", "Overviews", "Setup", "Help", "#/Thumbs", "#/Videoquality", "#/Loudness", "#/Etr290"})
    EXPECT_NE(html.find(nav), std::string::npos) << nav;
  const std::string js = WebDashboard::appJs();
  for (const char* page : {"PAGES.Dashboard", "PAGES.Services", "PAGES.Thumbs", "PAGES.Videoquality", "PAGES.Loudness", "PAGES.Etr290",
                           "PAGES.Alarms", "PAGES.Setup", "PAGES.Help", "/api/inputs", "/api/alarms", "/api/thumb/", "/api/vq/"})
    EXPECT_NE(js.find(page), std::string::npos) << page;
  // no external resources
  for (const std::string& a : {html, js, WebDashboard::appCss()}) {
    EXPECT_EQ(a.find("http://"), std::string::npos);
    EXPECT_EQ(a.find("https://"), std::string::npos);
  }
  // MSVC C2026: a single string literal must stay below ~16 KB
  const auto sizes = WebDashboard::assetChunkSizes();
  ASSERT_GE(sizes.size(), 3u);
  for (size_t s : sizes) {
    EXPECT_GT(s, 0u);
    EXPECT_LT(s, 16000u);
  }
}

TEST(WebDashboard, StandaloneDataModel) {
  WebDashboard d;
  populate(d);
  d.onEvent(etrEvent("in1", 1, "Continuity_count_error", 101));
  d.onEvent(etrEvent("in1", 1, "Continuity_count_error", 101));
  d.onEvent(etrEvent("in1", 3, "Vendor_specific_check"));
  Event other = etrEvent("in1", 1, "x");
  other.category = "Video";
  d.onEvent(other);  // ignored (not ETR 290)

  const Json inputs = d.inputsJson();
  ASSERT_EQ(inputs.size(), 2u);
  EXPECT_EQ(inputs[0]["title"].asString(), "ABC-DVBC (304MHz)");
  EXPECT_EQ(inputs[0]["services"].size(), 2u);
  EXPECT_EQ(inputs[0]["services"][1]["type"].asString(), "radio");
  EXPECT_EQ(inputs[0]["state"].asString(), "ok");
  EXPECT_EQ(inputs[1]["title"].asString(), "Studio feed (UDP 239.1.1.1:1234)");

  const Json svcs = d.servicesJson();
  ASSERT_EQ(svcs.size(), 3u);
  EXPECT_EQ(svcs[2]["width"].asInt(), 1920);
  EXPECT_TRUE(svcs[2]["hasVq"].asBool());
  EXPECT_FALSE(svcs[2]["hasThumb"].asBool());

  const Json vq = d.vqJson("in2:1");
  EXPECT_EQ(vq["sampleCount"].asInt(), 10);
  ASSERT_EQ(vq["samples"].size(), 10u);
  EXPECT_DOUBLE_EQ(vq["samples"][9][2].asDouble(), 49.0);  // blurring of the last sample
  EXPECT_DOUBLE_EQ(vq["actual"]["blurring"]["value"].asDouble(), 49.0);
  EXPECT_DOUBLE_EQ(vq["actual"]["blurring"]["min"].asDouble(), 40.0);
  EXPECT_DOUBLE_EQ(vq["actual"]["blocking"]["max"].asDouble(), 10.0);
  EXPECT_EQ(vq["videoPid"].asInt(), 165);
  const int64_t since = vq["samples"][6][0].asInt64();
  EXPECT_EQ(d.vqJson("in2:1", since)["samples"].size(), 3u);

  const Json loud = d.loudnessJson();
  ASSERT_EQ(loud["rows"].size(), 1u);
  const Json& row = loud["rows"][0];
  EXPECT_EQ(row["service"].asString(), "Juize FM");
  EXPECT_TRUE(row["ok"]["momentary"].asBool());
  EXPECT_TRUE(row["ok"]["shortTerm"].asBool());
  EXPECT_FALSE(row["ok"]["integrated"].asBool());
  EXPECT_FALSE(row["ok"]["truePeak"].asBool());
  EXPECT_TRUE(row["ok"]["lra"].asBool());

  const Json etr = d.etr290Json("in1");
  ASSERT_EQ(etr["priorities"].size(), 3u);
  const Json& p1 = etr["priorities"][0];
  EXPECT_EQ(p1["state"].asString(), "red");
  bool found = false;
  for (const auto& c : p1["checks"].asArray())
    if (c["code"].asString() == "Continuity_count_error") {
      found = true;
      EXPECT_EQ(c["count"].asInt(), 2);
      EXPECT_EQ(c["state"].asString(), "red");
    } else {
      EXPECT_EQ(c["state"].asString(), "green") << c["code"].asString();
    }
  EXPECT_TRUE(found);
  EXPECT_EQ(etr["priorities"][1]["state"].asString(), "green");
  const Json& p3 = etr["priorities"][2]["checks"];
  EXPECT_EQ(p3[p3.size() - 1]["code"].asString(), "Vendor_specific_check");  // non-standard code appended
  EXPECT_EQ(d.etr290Json(std::string()).size(), 2u);

  // ring buffer capacity
  WebDashboard::Options o = d.options();
  o.vqCapacity = 4;
  d.setOptions(o);
  EXPECT_EQ(d.vqJson("in2:1")["sampleCount"].asInt(), 4);
  d.pushVideoQuality("in2:1", 0, 1, 2, 3, 4);
  EXPECT_EQ(d.vqJson("in2:1")["sampleCount"].asInt(), 4);

  d.removeService("in1:8102");
  EXPECT_EQ(d.servicesJson().size(), 2u);
  EXPECT_EQ(d.loudnessJson()["rows"].size(), 0u);
}

TEST(WebDashboard, EngineAlarmsDriveCardsAndAlarmLog) {
  MonitorEngine engine;
  ASSERT_TRUE(engine.configure(Json::parse(R"({"name": "Amsterdam", "sources": [{"id": "in1", "name": "ABC-DVBC"}, {"id": "in3"}]})")).ok());
  WebDashboard d(&engine);
  populate(d);
  // CC burst on PID 101 (service 8101) -> per-PID error alarm "in1#101"
  for (int i = 0; i < 6; ++i) engine.onEvent(etrEvent("in1", 1, "Continuity_count_error", 101));
  // QoS warning for service 1 on in2
  Event q;
  q.source = "in2";
  q.category = "QoS";
  q.code = "rtp_jitter_high";
  q.severity = Severity::Warning;
  q.serviceId = 1;
  q.message = "jitter 45 ms > 30 ms";
  engine.onEvent(q);

  const Json inputs = d.inputsJson();
  ASSERT_EQ(inputs.size(), 3u);  // in1, in2 (registered) + in3 (engine source)
  EXPECT_EQ(inputs[0]["state"].asString(), "alarm");
  EXPECT_EQ(inputs[0]["activeAlarms"].asInt(), 1);
  EXPECT_EQ(inputs[0]["services"][0]["state"].asString(), "alarm");
  EXPECT_EQ(inputs[0]["services"][1]["state"].asString(), "ok");
  EXPECT_EQ(inputs[1]["state"].asString(), "warning");
  EXPECT_EQ(inputs[1]["services"][0]["state"].asString(), "warning");
  EXPECT_EQ(inputs[2]["id"].asString(), "in3");
  EXPECT_EQ(inputs[2]["state"].asString(), "unknown");

  const Json log = d.alarmsJson();
  ASSERT_EQ(log.size(), 2u);
  bool sawEtr = false, sawQos = false;
  for (const auto& a : log.asArray()) {
    if (a["category"].asString() == "ETR290") {
      sawEtr = true;
      EXPECT_EQ(a["input"].asString(), "ABC-DVBC (304MHz)");
      EXPECT_EQ(a["service"].asString(), "100%NL");
      EXPECT_EQ(a["pidType"].asString(), "0101 - Video MPEG-2");
      EXPECT_EQ(a["alarm"].asString(), "Continuity_count_error");
      EXPECT_TRUE(a["active"].asBool());
      EXPECT_EQ(a["end"].asString(), "");
    } else if (a["category"].asString() == "QoS") {
      sawQos = true;
      EXPECT_EQ(a["service"].asString(), "Studio");
      EXPECT_EQ(a["details"].asString(), "jitter 45 ms > 30 ms");
    }
  }
  EXPECT_TRUE(sawEtr);
  EXPECT_TRUE(sawQos);
  // ETR 290 counters arrive through the engine's event bus
  EXPECT_EQ(d.etr290Json("in1")["priorities"][0]["state"].asString(), "red");
  // since filter
  EXPECT_EQ(d.alarmsJson(nowWallNs() / kMs + 60000).size(), 0u);
  EXPECT_EQ(d.alarmsJson(0, 1).size(), 1u);
  EXPECT_EQ(d.statusJson()["site"].asString(), "MATS");
  EXPECT_EQ(d.statusJson()["name"].asString(), "Amsterdam");
}

TEST(WebDashboard, HttpLoopback) {
  MonitorEngine engine;
  ASSERT_TRUE(engine.configure(Json::parse(R"({"sources": [{"id": "in1"}],
      "snmp": {"targets": [{"host": "127.0.0.1", "port": 9, "community": "c1"}], "heartbeatIntervalSec": 0}})")).ok());
  WebDashboard d(&engine);
  populate(d);
  const std::string jpeg("\xFF\xD8\xFF\xE0" "fakejpeg\x00\x01\x02" "\xFF\xD9", 17);
  d.setThumbnail("in2:1", jpeg);
  engine.onEvent(etrEvent("in1", 2, "CRC_error", 101));
  WebDashboard::Options o;
  o.bindAddress = "127.0.0.1";
  o.port = 0;
  o.siteName = "Amsterdam";
  ASSERT_TRUE(d.start(o).ok());
  ASSERT_TRUE(d.running());
  const uint16_t port = d.port();
  ASSERT_NE(port, 0);
  EXPECT_FALSE(d.start().ok());  // already running

  auto get = [&](const std::string& p) { return mats_test::httpRequest(port, p); };
  auto shell = get("/");
  ASSERT_EQ(shell.status, 200);
  EXPECT_NE(shell.headers.find("text/html"), std::string::npos);
  EXPECT_NE(shell.body.find("id=\"app\""), std::string::npos);
  EXPECT_EQ(get("/app.js").status, 200);
  EXPECT_NE(get("/app.css").headers.find("text/css"), std::string::npos);

  const Json status = parseOk(get("/api/status").body);
  EXPECT_EQ(status["site"].asString(), "Amsterdam");
  EXPECT_EQ(status["product"].asString(), "MATS Monitor");
  const Json inputs = parseOk(get("/api/inputs").body);
  ASSERT_GE(inputs.size(), 2u);
  EXPECT_EQ(inputs[0]["title"].asString(), "ABC-DVBC (304MHz)");
  const Json svcs = parseOk(get("/api/services").body);
  ASSERT_EQ(svcs.size(), 3u);
  EXPECT_TRUE(svcs[2]["hasThumb"].asBool());
  const Json alarms = parseOk(get("/api/alarms?limit=10&since=0").body);
  ASSERT_EQ(alarms.size(), 1u);
  EXPECT_EQ(alarms[0]["category"].asString(), "ETR290");
  EXPECT_EQ(parseOk(get("/api/etr290").body).size(), 2u);  // in1 (registered + engine source), in2
  EXPECT_EQ(parseOk(get("/api/etr290/in1").body)["priorities"][1]["state"].asString(), "red");
  const Json vq = parseOk(get("/api/vq/in2:1").body);
  EXPECT_EQ(vq["samples"].size(), 10u);
  EXPECT_EQ(vq["width"].asInt(), 1920);
  EXPECT_EQ(get("/api/vq/nope").status, 404);
  EXPECT_EQ(parseOk(get("/api/loudness").body)["rows"].size(), 1u);
  const Json setup = parseOk(get("/api/setup").body);
  ASSERT_EQ(setup["snmpTargets"].size(), 1u);
  EXPECT_EQ(setup["snmpTargets"][0]["community"].asString(), "c1");
  EXPECT_FALSE(setup["editable"].asBool());
  EXPECT_DOUBLE_EQ(setup["thresholds"]["loudnessTargetLufs"].asDouble(), -23.0);

  const auto thumb = get("/api/thumb/in2:1.jpg");
  ASSERT_EQ(thumb.status, 200);
  EXPECT_NE(thumb.headers.find("image/jpeg"), std::string::npos);
  EXPECT_EQ(thumb.body, jpeg);
  EXPECT_EQ(get("/api/thumb/in1:8101.jpg").status, 404);
  EXPECT_EQ(get("/no/such/page").status, 404);
  EXPECT_EQ(get("/api/nonexistent").status, 404);
  // routes not owned by the dashboard are served by the engine
  EXPECT_EQ(parseOk(get("/api/events?limit=1").body).size(), 1u);
  EXPECT_EQ(get("/metrics").status, 200);
  // POST is rejected unless setup editing is enabled
  EXPECT_EQ(mats_test::httpRequest(port, "/api/setup", "POST", "", "{}").status, 405);
  d.stop();
  EXPECT_FALSE(d.running());
}

TEST(WebDashboard, SetupPostWithToken) {
  MonitorEngine engine;
  WebDashboard d(&engine);
  WebDashboard::Options o;
  o.bindAddress = "127.0.0.1";
  o.port = 0;
  o.allowSetupPost = true;
  o.setupToken = "s3cret";
  ASSERT_TRUE(d.start(o).ok());
  const uint16_t port = d.port();
  EXPECT_TRUE(parseOk(mats_test::httpRequest(port, "/api/setup").body)["editable"].asBool());
  const std::string body = R"({"config": {"name": "Rotterdam"}})";
  EXPECT_EQ(mats_test::httpRequest(port, "/api/setup", "POST", "Content-Type: application/json\r\n", body).status, 401);
  EXPECT_EQ(mats_test::httpRequest(port, "/api/setup", "POST", "X-MATS-Token: wrong\r\n", body).status, 401);
  EXPECT_EQ(mats_test::httpRequest(port, "/api/setup", "POST", "X-MATS-Token: s3cret\r\n", "{not json").status, 400);
  EXPECT_EQ(mats_test::httpRequest(port, "/api/setup", "POST", "X-MATS-Token: s3cret\r\n",
                                   R"({"config": {"rules": "bogus"}})").status, 400);
  const auto ok = mats_test::httpRequest(port, "/api/setup", "POST", "X-MATS-Token: s3cret\r\n", body);
  EXPECT_EQ(ok.status, 200) << ok.body;
  EXPECT_EQ(engine.name(), "Rotterdam");
  EXPECT_EQ(mats_test::httpRequest(port, "/api/setup?token=s3cret", "POST", "", R"({"config": {"name": "Utrecht"}})").status, 200);
  EXPECT_EQ(engine.name(), "Utrecht");
  EXPECT_EQ(mats_test::httpRequest(port, "/api/status", "POST", "X-MATS-Token: s3cret\r\n", "{}").status, 405);
  d.stop();
}

TEST(WebDashboard, ConcurrentProducersAndReaders) {
  MonitorEngine engine;
  WebDashboard d(&engine);
  WebDashboard::Options o;
  o.bindAddress = "127.0.0.1";
  o.port = 0;
  o.vqCapacity = 200;
  ASSERT_TRUE(d.start(o).ok());
  std::atomic<bool> stop{false};
  std::vector<std::thread> producers;
  for (int t = 0; t < 3; ++t)
    producers.emplace_back([&, t] {
      int i = 0;
      while (!stop.load()) {
        const std::string key = "in" + std::to_string(t) + ":" + std::to_string(i % 5);
        d.setService(service(key, "in" + std::to_string(t), i % 5, "svc", 100 + i % 5));
        d.pushVideoQuality(key, 0, i % 10, i % 20, i % 30, 1e6);
        d.setThumbnail(key, std::string(100 + size_t(i % 50), 'x'));
        LoudnessReading r;
        r.serviceKey = key;
        r.pid = 100;
        d.pushLoudness(r);
        engine.onEvent(etrEvent("in" + std::to_string(t), 1 + i % 3, "PCR_error", 100 + i % 5, i % 5));
        ++i;
      }
    });
  int ok = 0;
  for (int i = 0; i < 20; ++i) {
    for (const char* p : {"/api/inputs", "/api/services", "/api/alarms", "/api/vq/in0:1", "/api/loudness", "/api/etr290"}) {
      const auto r = mats_test::httpRequest(d.port(), p);
      if (r.status == 200) {
        parseOk(r.body);
        ++ok;
      }
    }
  }
  stop = true;
  for (auto& t : producers) t.join();
  EXPECT_GE(ok, 100);
  d.stop();
}
