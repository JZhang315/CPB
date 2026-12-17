#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "mats/monitor/Snmp.h"
#include "mats/monitor/SnmpAgent.h"
#include "test_net.h"

using namespace mats;
using namespace mats::monitor;
using Bytes = std::vector<uint8_t>;

namespace {
Bytes enc(const ber::Value& v) { return ber::encode(v); }

ber::Value dec(const Bytes& b) {
  ber::Value v;
  size_t used = 0;
  std::string err;
  EXPECT_TRUE(ber::decode(b.data(), b.size(), &v, &used, &err)) << err;
  EXPECT_EQ(used, b.size());
  return v;
}

Alarm sampleAlarm() {
  Alarm a;
  a.id = 42;
  a.code = "TS_sync_loss";
  a.source = "in1";
  a.severity = Severity::Critical;
  a.state = AlarmState::Active;
  a.message = "sync lost";
  a.pid = 0x100;
  a.serviceId = 7;
  a.count = 3;
  a.firstSeenAt = a.raisedAt = a.lastSeenAt = 1700000000LL * 1000000000LL;
  return a;
}
}  // namespace

// ---------------------------------------------------------------- OID
TEST(Oid, ParseFormatCompare) {
  Oid o;
  ASSERT_TRUE(Oid::parse(".1.3.6.1.4.1.53535.1", &o));
  EXPECT_EQ(o.toString(), "1.3.6.1.4.1.53535.1");
  EXPECT_FALSE(Oid::parse("1..3", nullptr));
  EXPECT_FALSE(Oid::parse("1.3.", nullptr));
  EXPECT_FALSE(Oid::parse("1.x.3", nullptr));
  EXPECT_FALSE(Oid::parse("", nullptr));
  EXPECT_FALSE(Oid::parse("1.4294967296", nullptr));
  EXPECT_TRUE(Oid("garbage").empty());
  EXPECT_TRUE(Oid("1.3.6.1.2").startsWith(Oid("1.3.6")));
  EXPECT_FALSE(Oid("1.3").startsWith(Oid("1.3.6")));
  EXPECT_LT(Oid("1.3.6"), Oid("1.3.6.0"));
  EXPECT_LT(Oid("1.3.6.1"), Oid("1.3.7"));
  EXPECT_EQ(Oid("1.3").child(6).append(Oid{1, 2}).toString(), "1.3.6.1.2");
}

// ---------------------------------------------------------------- BER encoding vs hand computed bytes
TEST(Ber, IntegerEncoding) {
  using ber::Value;
  EXPECT_EQ(enc(Value::integer(0)), (Bytes{0x02, 0x01, 0x00}));
  EXPECT_EQ(enc(Value::integer(127)), (Bytes{0x02, 0x01, 0x7F}));
  EXPECT_EQ(enc(Value::integer(128)), (Bytes{0x02, 0x02, 0x00, 0x80}));
  EXPECT_EQ(enc(Value::integer(256)), (Bytes{0x02, 0x02, 0x01, 0x00}));
  EXPECT_EQ(enc(Value::integer(-1)), (Bytes{0x02, 0x01, 0xFF}));
  EXPECT_EQ(enc(Value::integer(-128)), (Bytes{0x02, 0x01, 0x80}));
  EXPECT_EQ(enc(Value::integer(-129)), (Bytes{0x02, 0x02, 0xFF, 0x7F}));
  EXPECT_EQ(enc(Value::integer(2147483647)), (Bytes{0x02, 0x04, 0x7F, 0xFF, 0xFF, 0xFF}));
  EXPECT_EQ(enc(Value::integer(-2147483647LL - 1)), (Bytes{0x02, 0x04, 0x80, 0x00, 0x00, 0x00}));
  for (int64_t v : {int64_t(0), int64_t(1), int64_t(-1), int64_t(255), int64_t(-256), int64_t(65535), int64_t(-2147483647LL - 1),
                    int64_t(2147483647), int64_t(-9000000000LL)})
    EXPECT_EQ(dec(enc(Value::integer(v))).intValue, v) << v;
}

TEST(Ber, UnsignedAndApplicationTypes) {
  using ber::Value;
  EXPECT_EQ(enc(Value::counter32(128)), (Bytes{0x41, 0x02, 0x00, 0x80}));
  EXPECT_EQ(enc(Value::gauge32(0xFFFFFFFFu)), (Bytes{0x42, 0x05, 0x00, 0xFF, 0xFF, 0xFF, 0xFF}));
  EXPECT_EQ(enc(Value::timeTicks(0)), (Bytes{0x43, 0x01, 0x00}));
  EXPECT_EQ(enc(Value::timeTicks(360000)), (Bytes{0x43, 0x03, 0x05, 0x7E, 0x40}));
  EXPECT_EQ(enc(Value::counter64(0x0123456789ABCDEFull)), (Bytes{0x46, 0x08, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF}));
  EXPECT_EQ(enc(Value::counter64(0xFFFFFFFFFFFFFFFFull)), (Bytes{0x46, 0x09, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
  EXPECT_EQ(dec(enc(Value::counter64(0xFFFFFFFFFFFFFFFFull))).uintValue, 0xFFFFFFFFFFFFFFFFull);
  EXPECT_EQ(enc(Value::ipAddress("192.0.2.1")), (Bytes{0x40, 0x04, 0xC0, 0x00, 0x02, 0x01}));
  EXPECT_EQ(dec(enc(Value::ipAddress("10.1.2.3"))).ipAddressString(), "10.1.2.3");
  EXPECT_EQ(enc(Value::null()), (Bytes{0x05, 0x00}));
  EXPECT_EQ(enc(Value::exception(ber::kNoSuchObject)), (Bytes{0x80, 0x00}));
  EXPECT_EQ(enc(Value::exception(ber::kEndOfMibView)), (Bytes{0x82, 0x00}));
  EXPECT_EQ(enc(Value::octetString("public")), (Bytes{0x04, 0x06, 'p', 'u', 'b', 'l', 'i', 'c'}));
  EXPECT_EQ(enc(Value::octetString("")), (Bytes{0x04, 0x00}));
}

TEST(Ber, OidEncoding) {
  using ber::Value;
  // sysUpTime.0
  EXPECT_EQ(enc(Value::oidValue(Oid(oids::kSysUpTime))), (Bytes{0x06, 0x08, 0x2B, 0x06, 0x01, 0x02, 0x01, 0x01, 0x03, 0x00}));
  // MATS enterprise base 1.3.6.1.4.1.53535.1 : 53535 = 3*128^2 + 34*128 + 31 -> 83 A2 1F
  EXPECT_EQ(enc(Value::oidValue(Oid(oids::kDefaultEnterprise))),
            (Bytes{0x06, 0x09, 0x2B, 0x06, 0x01, 0x04, 0x01, 0x83, 0xA2, 0x1F, 0x01}));
  // 2.999.3 (X.690 example): 40*2+999 = 1079 = 0x88 0x37
  EXPECT_EQ(enc(Value::oidValue(Oid("2.999.3"))), (Bytes{0x06, 0x03, 0x88, 0x37, 0x03}));
  EXPECT_EQ(dec(Bytes{0x06, 0x03, 0x88, 0x37, 0x03}).oid.toString(), "2.999.3");
  // 4294967295 sub-identifier: 0x8F 0xFF 0xFF 0xFF 0x7F
  EXPECT_EQ(enc(Value::oidValue(Oid("1.3.4294967295"))), (Bytes{0x06, 0x06, 0x2B, 0x8F, 0xFF, 0xFF, 0xFF, 0x7F}));
  EXPECT_EQ(dec(enc(Value::oidValue(Oid("1.3.4294967295")))).oid.toString(), "1.3.4294967295");
  EXPECT_EQ(dec(enc(Value::oidValue(Oid(oids::kSnmpTrapOid)))).oid.toString(), oids::kSnmpTrapOid);
}

TEST(Ber, LengthEncoding) {
  Bytes b;
  ber::encodeLength(b, 0x7F);
  EXPECT_EQ(b, (Bytes{0x7F}));
  b.clear();
  ber::encodeLength(b, 200);
  EXPECT_EQ(b, (Bytes{0x81, 0xC8}));
  b.clear();
  ber::encodeLength(b, 300);
  EXPECT_EQ(b, (Bytes{0x82, 0x01, 0x2C}));
  size_t v = 0, h = 0;
  ASSERT_TRUE(ber::decodeLength(b.data(), b.size(), &v, &h));
  EXPECT_EQ(v, 300u);
  EXPECT_EQ(h, 3u);
  const std::string longStr(300, 'x');
  const Bytes e = enc(ber::Value::octetString(longStr));
  ASSERT_EQ(e.size(), 304u);
  EXPECT_EQ(e[0], 0x04);
  EXPECT_EQ(e[1], 0x82);
  EXPECT_EQ(dec(e).bytes, longStr);
}

TEST(Ber, MalformedInputRejected) {
  ber::Value v;
  std::string err;
  const std::vector<Bytes> bad = {
      {},
      {0x02},
      {0x02, 0x02, 0x01},                          // content shorter than length
      {0x04, 0x84, 0xFF, 0xFF, 0xFF, 0xFF, 0x00},  // huge length
      {0x04, 0x80, 0x00, 0x00},                    // indefinite length
      {0x02, 0x00},                                // empty integer
      {0x05, 0x01, 0x00},                          // NULL with content
      {0x06, 0x02, 0x2B, 0x86},                    // truncated sub-identifier
      {0x06, 0x07, 0x2B, 0x90, 0x80, 0x80, 0x80, 0x80, 0x00},  // sub-identifier > 32 bit
      {0x30, 0x03, 0x02, 0x05, 0x00},              // child overruns parent
  };
  for (const auto& b : bad) EXPECT_FALSE(ber::decode(b.data(), b.size(), &v, nullptr, &err)) << "case size " << b.size();
  // deeply nested sequences must not recurse without bound
  Bytes deep;
  for (int i = 0; i < 100; ++i) {
    Bytes outer{0x30};
    ber::encodeLength(outer, deep.size());
    outer.insert(outer.end(), deep.begin(), deep.end());
    deep.swap(outer);
  }
  EXPECT_FALSE(ber::decode(deep.data(), deep.size(), &v, nullptr, &err));
  // and arbitrary garbage never crashes
  uint32_t seed = 12345;
  for (int i = 0; i < 2000; ++i) {
    Bytes g(size_t(1 + i % 64));
    for (auto& x : g) {
      seed = seed * 1103515245u + 12345u;
      x = uint8_t(seed >> 16);
    }
    if (i % 3 == 0) g[0] = 0x30;
    SnmpMessage m;
    SnmpMessage::decode(g.data(), g.size(), &m, &err);
    ber::decode(g.data(), g.size(), &v, nullptr, &err);
  }
}

// ---------------------------------------------------------------- SNMP messages
TEST(SnmpMessage, GetRequestMatchesReferenceBytes) {
  // snmpget -v2c -c public <host> 1.3.6.1.2.1.1.3.0 with request-id 1
  const Bytes ref = {0x30, 0x26, 0x02, 0x01, 0x01, 0x04, 0x06, 'p',  'u',  'b',  'l',  'i',  'c',  0xA0,
                     0x19, 0x02, 0x01, 0x01, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00, 0x30, 0x0E, 0x30, 0x0C,
                     0x06, 0x08, 0x2B, 0x06, 0x01, 0x02, 0x01, 0x01, 0x03, 0x00, 0x05, 0x00};
  SnmpMessage m;
  m.version = 1;
  m.community = "public";
  m.pduType = ber::kGetRequest;
  m.requestId = 1;
  m.varbinds.emplace_back(Oid(oids::kSysUpTime), ber::Value::null());
  EXPECT_EQ(m.encode(), ref);
  SnmpMessage d;
  std::string err;
  ASSERT_TRUE(SnmpMessage::decode(ref.data(), ref.size(), &d, &err)) << err;
  EXPECT_EQ(d.version, 1);
  EXPECT_EQ(d.community, "public");
  EXPECT_EQ(d.pduType, ber::kGetRequest);
  EXPECT_EQ(d.requestId, 1);
  ASSERT_EQ(d.varbinds.size(), 1u);
  EXPECT_EQ(d.varbinds[0].oid.toString(), oids::kSysUpTime);
  EXPECT_EQ(d.varbinds[0].value.tag, ber::kNull);
}

TEST(SnmpMessage, V1TrapRoundTrip) {
  SnmpMessage m;
  m.version = 0;
  m.pduType = ber::kTrapV1;
  m.enterprise = Oid("1.3.6.1.4.1.53535.1.2");
  m.agentAddr = ber::Value::ipAddress("10.0.0.1").bytes;
  m.specificTrap = 1;
  m.timeStamp = 1234;
  m.varbinds.emplace_back(Oid("1.3.6.1.4.1.53535.1.1.2.2.0"), ber::Value::octetString("CC_error"));
  const Bytes b = m.encode();
  SnmpMessage d;
  ASSERT_TRUE(SnmpMessage::decode(b.data(), b.size(), &d));
  EXPECT_EQ(d.pduType, ber::kTrapV1);
  EXPECT_EQ(d.enterprise, m.enterprise);
  EXPECT_EQ(d.agentAddr, m.agentAddr);
  EXPECT_EQ(d.genericTrap, 6);
  EXPECT_EQ(d.specificTrap, 1);
  EXPECT_EQ(d.timeStamp, 1234u);
  ASSERT_EQ(d.varbinds.size(), 1u);
  EXPECT_EQ(d.varbinds[0].value.bytes, "CC_error");
}

TEST(SnmpMib, OidsMatchMatsMib) {
  const MatsMib mib;
  EXPECT_EQ(mib.enterprise.toString(), "1.3.6.1.4.1.53535.1");
  EXPECT_EQ(mib.systemStatus().toString(), "1.3.6.1.4.1.53535.1.1.1.1");
  EXPECT_EQ(mib.name().toString(), "1.3.6.1.4.1.53535.1.1.1.7");
  EXPECT_EQ(mib.alarmId().toString(), "1.3.6.1.4.1.53535.1.1.2.1");
  EXPECT_EQ(mib.alarmState().toString(), "1.3.6.1.4.1.53535.1.1.2.10");
  EXPECT_EQ(mib.alarmRaised().toString(), "1.3.6.1.4.1.53535.1.2.0.1");
  EXPECT_EQ(mib.alarmCleared().toString(), "1.3.6.1.4.1.53535.1.2.0.2");
  EXPECT_EQ(mib.heartbeat().toString(), "1.3.6.1.4.1.53535.1.2.0.3");
  EXPECT_EQ(mib.alarmAcknowledged().toString(), "1.3.6.1.4.1.53535.1.2.0.4");
}

TEST(SnmpTrapSender, AlarmVarbinds) {
  SnmpTrapSender s;
  Alarm a = sampleAlarm();
  auto vb = s.alarmVarbinds(a, AlarmChange::Raised);
  ASSERT_EQ(vb.size(), 10u);
  const MatsMib& mib = s.mib();
  EXPECT_EQ(vb[0].oid, mib.alarmId().child(0));
  EXPECT_EQ(vb[0].value.intValue, 42);
  EXPECT_EQ(vb[2].value.intValue, 4);  // critical
  EXPECT_EQ(vb[5].value.bytes, "2023-11-14T22:13:20.000Z");
  EXPECT_EQ(vb[6].value.intValue, 0x100);
  EXPECT_EQ(vb[9].value.intValue, 1);  // active
  a.state = AlarmState::Cleared;
  a.clearedAt = a.raisedAt + 1000000000LL;
  vb = s.alarmVarbinds(a, AlarmChange::Acknowledged);
  EXPECT_EQ(vb[9].value.intValue, 2);  // acknowledged after clear -> cleared state
  vb = s.alarmVarbinds(a, AlarmChange::Cleared);
  EXPECT_EQ(vb[2].value.intValue, 5);  // cleared(5)
  EXPECT_EQ(vb[5].value.bytes, "2023-11-14T22:13:21.000Z");
  a.count = int64_t(1) << 40;  // Integer32 clamp
  vb = s.alarmVarbinds(a, AlarmChange::Raised);
  EXPECT_EQ(vb[8].value.intValue, 2147483647);
  EXPECT_FALSE(s.setEnterpriseOid("bogus"));
  EXPECT_TRUE(s.setEnterpriseOid("1.3.6.1.4.1.99999.7"));
  EXPECT_EQ(s.mib().alarmRaised().toString(), "1.3.6.1.4.1.99999.7.2.0.1");
}

TEST(SnmpTrapSender, V2cTrapLoopback) {
  mats_test::UdpReceiver rx;
  ASSERT_TRUE(rx.ok());
  SnmpTrapSender s;
  SnmpTarget t;
  t.host = "127.0.0.1";
  t.port = rx.port();
  t.community = "mats-test";
  s.addTarget(t);
  ASSERT_TRUE(s.sendAlarm(sampleAlarm(), AlarmChange::Raised).ok());
  const Bytes pkt = rx.receive(3000);
  ASSERT_FALSE(pkt.empty()) << "no trap received";
  SnmpMessage m;
  std::string err;
  ASSERT_TRUE(SnmpMessage::decode(pkt.data(), pkt.size(), &m, &err)) << err;
  EXPECT_EQ(m.version, 1);  // v2c
  EXPECT_EQ(m.community, "mats-test");
  EXPECT_EQ(m.pduType, ber::kTrapV2);
  EXPECT_EQ(m.errorStatus, 0);
  ASSERT_EQ(m.varbinds.size(), 12u);
  EXPECT_EQ(m.varbinds[0].oid.toString(), oids::kSysUpTime);
  EXPECT_EQ(m.varbinds[0].value.tag, ber::kTimeTicks);
  EXPECT_EQ(m.varbinds[1].oid.toString(), oids::kSnmpTrapOid);
  EXPECT_EQ(m.varbinds[1].value.oid.toString(), "1.3.6.1.4.1.53535.1.2.0.1");
  const VarBind* code = m.find(s.mib().alarmCode().child(0));
  ASSERT_NE(code, nullptr);
  EXPECT_EQ(code->value.bytes, "TS_sync_loss");
  const VarBind* src = m.find(Oid("1.3.6.1.4.1.53535.1.1.2.4.0"));
  ASSERT_NE(src, nullptr);
  EXPECT_EQ(src->value.bytes, "in1");
  EXPECT_EQ(s.stats().sent, 1);

  // heartbeat
  ASSERT_TRUE(s.sendHeartbeat(2, 3, "unit").ok());
  const Bytes hb = rx.receive(3000);
  ASSERT_TRUE(SnmpMessage::decode(hb.data(), hb.size(), &m));
  EXPECT_EQ(m.varbinds[1].value.oid, s.mib().heartbeat());
  ASSERT_NE(m.find(s.mib().systemStatus().child(0)), nullptr);
  EXPECT_EQ(m.find(s.mib().systemStatus().child(0))->value.intValue, 3);
  EXPECT_EQ(m.find(s.mib().activeAlarmCount().child(0))->value.tag, ber::kGauge32);
  EXPECT_EQ(m.find(s.mib().name().child(0))->value.bytes, "unit");
}

TEST(SnmpTrapSender, V1TrapLoopback) {
  mats_test::UdpReceiver rx;
  ASSERT_TRUE(rx.ok());
  SnmpTrapSender s;
  SnmpTarget t;
  t.port = rx.port();
  t.version = 1;
  s.addTarget(t);
  s.setAgentAddress("192.0.2.5");
  ASSERT_TRUE(s.sendAlarm(sampleAlarm(), AlarmChange::Cleared).ok());
  const Bytes pkt = rx.receive(3000);
  SnmpMessage m;
  ASSERT_TRUE(SnmpMessage::decode(pkt.data(), pkt.size(), &m));
  EXPECT_EQ(m.version, 0);
  EXPECT_EQ(m.pduType, ber::kTrapV1);
  // RFC 3584: v2 trap OID <enterprise>.0.<specific>  ->  enterprise E.2, specific 2
  EXPECT_EQ(m.enterprise.toString(), "1.3.6.1.4.1.53535.1.2");
  EXPECT_EQ(m.genericTrap, 6);
  EXPECT_EQ(m.specificTrap, 2);
  EXPECT_EQ(ber::Value::ipAddress("192.0.2.5").bytes, m.agentAddr);
  EXPECT_EQ(m.varbinds.size(), 10u);  // no sysUpTime/snmpTrapOID varbinds in v1
}

TEST(SnmpTrapSender, InformAcknowledgedAndTimeout) {
  mats_test::UdpReceiver rx;
  ASSERT_TRUE(rx.ok());
  std::atomic<int> answered{0};
  std::thread responder([&] {
    sockaddr_in from;
    const Bytes pkt = rx.receive(5000, &from);
    SnmpMessage req;
    if (!SnmpMessage::decode(pkt.data(), pkt.size(), &req) || req.pduType != ber::kInformRequest) return;
    SnmpMessage resp = req;
    resp.pduType = ber::kGetResponse;
    if (rx.sendTo(resp.encode(), from)) ++answered;
  });
  SnmpTrapSender s;
  SnmpTarget t;
  t.port = rx.port();
  t.inform = true;
  t.informTimeoutSec = 3.0;
  t.informRetries = 0;
  const Status st = s.sendTo(t, s.mib().alarmRaised(), s.alarmVarbinds(sampleAlarm(), AlarmChange::Raised));
  responder.join();
  EXPECT_TRUE(st.ok()) << st.message();
  EXPECT_EQ(answered.load(), 1);
  EXPECT_EQ(s.stats().informsAcked, 1);

  // nobody answers: one retry, then failure
  mats_test::UdpReceiver silent;
  t.port = silent.port();
  t.informTimeoutSec = 0.15;
  t.informRetries = 1;
  EXPECT_FALSE(s.sendTo(t, s.mib().alarmRaised(), {}).ok());
  EXPECT_EQ(s.stats().informsTimedOut, 1);
  EXPECT_FALSE(silent.receive(100).empty());  // first attempt
  EXPECT_FALSE(silent.receive(100).empty());  // retry
}

TEST(SnmpTrapSender, UnresolvableHostFails) {
  SnmpTrapSender s;
  SnmpTarget t;
  t.host = "no-such-host.invalid";
  s.addTarget(t);
  EXPECT_FALSE(s.sendHeartbeat(0, 1, "x").ok());
  EXPECT_EQ(s.stats().failed, 1);
  s.clearTargets();
  EXPECT_TRUE(s.sendHeartbeat(0, 1, "x").ok());  // no targets: nothing to do
}

// ---------------------------------------------------------------- agent
namespace {
Bytes request(uint8_t type, const std::vector<Oid>& oids, const std::string& community = "public", int version = 1,
              int nonRep = 0, int maxRep = 0) {
  SnmpMessage m;
  m.version = version;
  m.community = community;
  m.pduType = type;
  m.requestId = 77;
  m.errorStatus = nonRep;
  m.errorIndex = maxRep;
  for (const auto& o : oids) m.varbinds.emplace_back(o, ber::Value::null());
  return m.encode();
}

SnmpMessage respond(SnmpAgent& a, const Bytes& req) {
  Bytes out;
  SnmpMessage m;
  EXPECT_TRUE(a.handle(req.data(), req.size(), &out));
  EXPECT_TRUE(SnmpMessage::decode(out.data(), out.size(), &m));
  return m;
}
}  // namespace

TEST(SnmpAgent, GetGetNextGetBulk) {
  SnmpAgent agent;
  const Oid a("1.3.6.1.4.1.53535.1.1.1.1.0"), b("1.3.6.1.4.1.53535.1.1.1.2.0"), c("1.3.6.1.4.1.53535.1.1.1.7.0");
  agent.setValue(a, ber::Value::integer(1));
  agent.setValue(b, ber::Value::gauge32(5));
  agent.setValue(c.toString(), ber::Value::octetString("mon"));
  EXPECT_EQ(agent.valueCount(), 3u);

  SnmpMessage r = respond(agent, request(ber::kGetRequest, {a, Oid("1.3.6.1.9.9.0")}));
  EXPECT_EQ(r.pduType, ber::kGetResponse);
  EXPECT_EQ(r.requestId, 77);
  ASSERT_EQ(r.varbinds.size(), 2u);
  EXPECT_EQ(r.varbinds[0].value.intValue, 1);
  EXPECT_EQ(r.varbinds[1].value.tag, ber::kNoSuchObject);

  r = respond(agent, request(ber::kGetNextRequest, {Oid("1.3.6.1.4.1.53535")}));
  ASSERT_EQ(r.varbinds.size(), 1u);
  EXPECT_EQ(r.varbinds[0].oid, a);
  r = respond(agent, request(ber::kGetNextRequest, {c}));
  EXPECT_EQ(r.varbinds[0].value.tag, ber::kEndOfMibView);

  r = respond(agent, request(ber::kGetBulkRequest, {Oid("1.3.6.1.4.1.53535.1.1.1.1.0"), Oid("1.3.6")}, "public", 1, 1, 10));
  // non-repeater: next of a -> b; repeater: walks a, b, c then endOfMibView
  ASSERT_EQ(r.varbinds.size(), 5u);
  EXPECT_EQ(r.varbinds[0].oid, b);
  EXPECT_EQ(r.varbinds[1].oid, a);
  EXPECT_EQ(r.varbinds[3].oid, c);
  EXPECT_EQ(r.varbinds[4].value.tag, ber::kEndOfMibView);

  // SNMPv1: noSuchName error, varbinds echoed
  r = respond(agent, request(ber::kGetRequest, {a, Oid("1.3.6.1.9.9.0")}, "public", 0));
  EXPECT_EQ(r.errorStatus, 2);
  EXPECT_EQ(r.errorIndex, 2);

  Bytes out;
  const Bytes wrong = request(ber::kGetRequest, {a}, "secret");
  EXPECT_FALSE(agent.handle(wrong.data(), wrong.size(), &out));
  const Bytes bulkV1 = request(ber::kGetBulkRequest, {a}, "public", 0);
  EXPECT_FALSE(agent.handle(bulkV1.data(), bulkV1.size(), &out));
  const Bytes junk = {0x30, 0x03, 0x01, 0x02, 0x03};
  EXPECT_FALSE(agent.handle(junk.data(), junk.size(), &out));
  const SnmpAgent::Stats st = agent.stats();
  EXPECT_EQ(st.badCommunity, 1);
  EXPECT_GE(st.malformed, 2);
  agent.removeValue(a);
  EXPECT_FALSE(agent.value(a, nullptr));
}

TEST(SnmpAgent, UdpLoopback) {
  SnmpAgent agent;
  SnmpAgent::Options opt;
  opt.bindAddress = "127.0.0.1";
  opt.port = 0;
  opt.community = "ro";
  ASSERT_TRUE(agent.start(opt).ok());
  ASSERT_NE(agent.port(), 0);
  const Oid o("1.3.6.1.4.1.53535.1.1.1.4.0");
  agent.setValue(o, ber::Value::octetString("1.2.3"));
  mats_test::UdpReceiver client;
  ASSERT_TRUE(client.sendTo(request(ber::kGetRequest, {o}, "ro"), agent.port()));
  const Bytes resp = client.receive(3000);
  SnmpMessage m;
  ASSERT_TRUE(SnmpMessage::decode(resp.data(), resp.size(), &m));
  EXPECT_EQ(m.pduType, ber::kGetResponse);
  ASSERT_EQ(m.varbinds.size(), 1u);
  EXPECT_EQ(m.varbinds[0].value.bytes, "1.2.3");
  agent.stop();
  EXPECT_FALSE(agent.running());
}
