#include <gtest/gtest.h>

#include <vector>

#include "TestUtil.h"
#include "mats/core/Bytes.h"
#include "mats/st2110/Ptp.h"

using namespace mats;
using namespace mats::st2110;

namespace {

const uint64_t kGmA = 0x080011FFFE21E1B0ULL;
const uint64_t kGmB = 0x080011FFFE21E1B2ULL;
const uint64_t kSlave = 0x001122FFFE334455ULL;
const int kDomain = 127;
const int64_t kT1 = 1704067237LL * 1000000000LL + 123456789LL;  // master time (TAI)

std::vector<uint8_t> header(int type, uint16_t len, uint16_t flags, uint64_t clock, uint16_t port, uint16_t seq,
                            int logInterval, int64_t correction = 0) {
  std::vector<uint8_t> p(len, 0);
  p[0] = uint8_t(type & 0x0F);
  p[1] = 0x02;
  wr16(p.data() + 2, len);
  p[4] = uint8_t(kDomain);
  wr16(p.data() + 6, flags);
  wr64(p.data() + 8, uint64_t(correction));
  wr64(p.data() + 20, clock);
  wr16(p.data() + 28, port);
  wr16(p.data() + 30, seq);
  p[32] = 5;
  p[33] = uint8_t(int8_t(logInterval));
  return p;
}

void putTs(std::vector<uint8_t>& p, size_t off, int64_t ns) {
  uint64_t s = uint64_t(ns / 1000000000LL);
  wr16(p.data() + off, uint16_t(s >> 32));
  wr32(p.data() + off + 2, uint32_t(s));
  wr32(p.data() + off + 6, uint32_t(ns % 1000000000LL));
}

std::vector<uint8_t> announce(uint64_t clock, uint16_t seq, int clockClass) {
  std::vector<uint8_t> p = header(0xB, 64, 0x000C, clock, 1, seq, 1);
  putTs(p, 34, 0);
  wr16(p.data() + 44, 37);
  p[47] = 128;
  p[48] = uint8_t(clockClass);
  p[49] = 0x21;
  wr16(p.data() + 50, 0x4E5D);
  p[52] = 128;
  wr64(p.data() + 53, clock);
  wr16(p.data() + 61, 0);
  p[63] = 0x20;
  return p;
}

PacketView view(const std::vector<uint8_t>& p, int64_t t, uint64_t srcClock, uint16_t dstPort) {
  PacketView v;
  v.timestampNs = t;
  v.tsSource = TimestampSource::PcapNano;
  v.src = Endpoint(0x0A000000u | uint32_t(srcClock & 0xFF), dstPort);
  v.dst = Endpoint(0xE0000181u, dstPort);  // 224.0.1.129
  v.payload = p.data();
  v.payloadSize = p.size();
  return v;
}

}  // namespace

TEST(St2110Ptp, ParseMessages) {
  std::vector<uint8_t> a = announce(kGmA, 7, 6);
  PtpMessage m;
  ASSERT_TRUE(parsePtp(a.data(), a.size(), &m));
  EXPECT_EQ(m.header.messageType, 0xB);
  EXPECT_EQ(m.header.version, 2);
  EXPECT_EQ(m.header.domain, kDomain);
  EXPECT_EQ(m.header.sequenceId, 7);
  EXPECT_EQ(m.header.logMessageInterval, 1);
  EXPECT_TRUE(m.header.ptpTimescale());
  EXPECT_TRUE(m.header.utcOffsetValid());
  EXPECT_EQ(m.announce.currentUtcOffset, 37);
  EXPECT_EQ(m.announce.priority1, 128);
  EXPECT_EQ(m.announce.clockClass, 6);
  EXPECT_EQ(m.announce.clockAccuracy, 0x21);
  EXPECT_EQ(m.announce.offsetScaledLogVariance, 0x4E5D);
  EXPECT_EQ(m.announce.grandmasterIdentity, kGmA);
  EXPECT_EQ(m.announce.timeSource, 0x20);
  EXPECT_EQ(m.header.source.toString(), "08-00-11-FF-FE-21-E1-B0/1");

  std::vector<uint8_t> sync = header(0x0, 44, 0x0200, kGmA, 1, 100, -3, int64_t(1500) << 16);
  putTs(sync, 34, kT1);
  ASSERT_TRUE(parsePtp(sync.data(), sync.size(), &m));
  EXPECT_TRUE(m.header.twoStep());
  EXPECT_DOUBLE_EQ(m.header.correctionNs(), 1500.0);
  EXPECT_EQ(m.timestamp.toNs(), kT1);
  EXPECT_EQ(m.header.logMessageInterval, -3);

  std::vector<uint8_t> resp = header(0x9, 54, 0, kGmA, 1, 5, -3);
  putTs(resp, 34, kT1 + 77);
  wr64(resp.data() + 44, kSlave);
  wr16(resp.data() + 52, 1);
  ASSERT_TRUE(parsePtp(resp.data(), resp.size(), &m));
  EXPECT_EQ(m.requestingPort.clockIdentity, kSlave);
  EXPECT_EQ(m.timestamp.toNs(), kT1 + 77);

  std::vector<uint8_t> mgmt = header(0xD, 56, 0, kSlave, 1, 1, 0x7F);
  wr64(mgmt.data() + 34, 0xFFFFFFFFFFFFFFFFULL);
  wr16(mgmt.data() + 42, 0xFFFF);
  mgmt[46] = 0;  // GET
  wr16(mgmt.data() + 48, 1);
  wr16(mgmt.data() + 50, 2);
  wr16(mgmt.data() + 52, 0x2000);
  ASSERT_TRUE(parsePtp(mgmt.data(), mgmt.size(), &m));
  EXPECT_EQ(m.actionField, 0);
  EXPECT_EQ(m.managementId, 0x2000);
  EXPECT_EQ(m.targetPort.portNumber, 0xFFFF);

  std::vector<uint8_t> shortMsg(20, 0);
  EXPECT_FALSE(parsePtp(shortMsg.data(), shortMsg.size(), &m));
  std::vector<uint8_t> v1 = sync;
  v1[1] = 0x01;
  EXPECT_FALSE(parsePtp(v1.data(), v1.size(), &m));
}

TEST(St2110Ptp, DomainMonitoringAndEstimate) {
  St2110Analyzer an;
  EventRecorder rec;
  an.setEventSink(&rec);
  int64_t cap = kT1;  // capture clock in TAI as well
  const int64_t d = 500, o = 200;  // path delay and capture clock offset

  std::vector<uint8_t> annA = announce(kGmA, 1, 6), annB = announce(kGmB, 1, 248);
  an.onPacket(view(annA, cap, kGmA, kPtpGeneralPort));
  an.onPacket(view(annB, cap + 1000, kGmB, kPtpGeneralPort));

  // two-step sync seq 10, 11, 13 (12 lost)
  uint16_t seqs[3] = {10, 11, 13};
  for (int i = 0; i < 3; ++i) {
    int64_t t1 = kT1 + int64_t(i) * 125000000LL;
    std::vector<uint8_t> s = header(0x0, 44, 0x0200, kGmA, 1, seqs[i], -3);
    putTs(s, 34, 0);
    std::vector<uint8_t> fu = header(0x8, 44, 0, kGmA, 1, seqs[i], -3);
    putTs(fu, 34, t1);
    an.onPacket(view(s, t1 + d + o, kGmA, kPtpEventPort));
    an.onPacket(view(fu, t1 + d + o + 20000, kGmA, kPtpGeneralPort));
  }
  // Delay_Req from a slave, captured at t3; the master receives it at t4 = t3 - o + d
  int64_t t3 = kT1 + 300000000LL;
  std::vector<uint8_t> req = header(0x1, 44, 0, kSlave, 1, 5, 0x7F);
  an.onPacket(view(req, t3, kSlave, kPtpEventPort));
  std::vector<uint8_t> resp = header(0x9, 54, 0, kGmA, 1, 5, -3);
  putTs(resp, 34, t3 - o + d);
  wr64(resp.data() + 44, kSlave);
  wr16(resp.data() + 52, 1);
  an.onPacket(view(resp, t3 + 30000, kGmA, kPtpGeneralPort));
  an.finish();

  PtpStats ps = an.ptp();
  EXPECT_EQ(ps.parseErrors, 0u);
  ASSERT_EQ(ps.domains.size(), 1u);
  const PtpDomainStats& dm = ps.domains[0];
  EXPECT_EQ(dm.domain, kDomain);
  ASSERT_TRUE(dm.hasGrandmaster);
  EXPECT_EQ(dm.grandmaster.announce.grandmasterIdentity, kGmA);
  EXPECT_EQ(dm.grandmaster.announce.clockClass, 6);
  EXPECT_EQ(dm.masters.size(), 2u);
  EXPECT_TRUE(dm.twoStep);
  EXPECT_TRUE(dm.ptpTimescale);
  EXPECT_EQ(dm.currentUtcOffset, 37);
  EXPECT_EQ(dm.types[0x0].count, 3u);
  EXPECT_EQ(dm.types[0x0].sequenceErrors, 1u);
  EXPECT_NEAR(dm.types[0x0].ratePerSec(), 8.0, 1e-6);
  EXPECT_EQ(dm.types[0x8].count, 3u);
  EXPECT_EQ(dm.slaves.size(), 1u);
  ASSERT_TRUE(dm.estimateValid);
  EXPECT_NEAR(dm.meanPathDelayNs, double(d), 1e-6);
  EXPECT_NEAR(dm.offsetNs, double(o), 1e-6);
  EXPECT_GE(rec.countByCode("ptp_seq_gap"), 1u);

  Summary s = an.summary();
  EXPECT_GE(s.protocolCounts[size_t(FlowProtocol::Ptp)], 3);
  Json j = an.toJson();
  EXPECT_EQ(j["ptp"]["domains"][0]["grandmaster"]["clockClass"].asInt(), 6);
}

TEST(St2110Ptp, BmcaComparison) {
  PtpAnnounce a, b;
  a.priority1 = b.priority1 = 128;
  a.clockClass = 6;
  b.clockClass = 7;
  a.grandmasterIdentity = 2;
  b.grandmasterIdentity = 1;
  EXPECT_LT(ptpCompareAnnounce(a, b), 0);
  b.clockClass = 6;
  EXPECT_GT(ptpCompareAnnounce(a, b), 0);  // identity tie-break
  b.priority1 = 127;
  EXPECT_GT(ptpCompareAnnounce(a, b), 0);
}
