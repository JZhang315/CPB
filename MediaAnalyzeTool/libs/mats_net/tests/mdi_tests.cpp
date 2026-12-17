#include <gtest/gtest.h>

#include <vector>

#include "mats/core/Event.h"
#include "mats/net/MdiMeter.h"

using namespace mats::net;

namespace {
std::vector<uint8_t> tsPacket(int pid, int cc, bool payload = true, bool discontinuity = false) {
  std::vector<uint8_t> p(188, 0xFF);
  p[0] = 0x47;
  p[1] = uint8_t((pid >> 8) & 0x1F);
  p[2] = uint8_t(pid & 0xFF);
  int afc = payload ? 1 : 0;
  if (discontinuity || !payload) afc |= 2;
  p[3] = uint8_t((afc << 4) | (cc & 0x0F));
  if (afc & 2) {
    p[4] = 1;
    p[5] = discontinuity ? 0x80 : 0x00;
  }
  return p;
}
void append(std::vector<uint8_t>& buf, const std::vector<uint8_t>& p) { buf.insert(buf.end(), p.begin(), p.end()); }
}  // namespace

TEST(TsCcTracker, ContinuousStreamHasNoErrors) {
  TsCcTracker t;
  std::vector<uint8_t> buf;
  for (int i = 0; i < 40; ++i) {
    append(buf, tsPacket(0x100, i % 16));
    append(buf, tsPacket(0x101, i % 16));
    append(buf, tsPacket(0x1FFF, 0));  // null packets ignored
  }
  TsCcTracker::Result r = t.feed(buf.data(), buf.size());
  EXPECT_EQ(r.packets, 120);
  EXPECT_EQ(r.ccErrors, 0);
  EXPECT_EQ(r.lostEstimate, 0);
  EXPECT_EQ(t.packetSize(), 188);
}

TEST(TsCcTracker, DetectsGapsDuplicatesAndDiscontinuity) {
  TsCcTracker t;
  std::vector<uint8_t> buf;
  for (int i = 0; i < 5; ++i) append(buf, tsPacket(0x100, i));
  // drop cc 5,6,7 -> next is 8
  append(buf, tsPacket(0x100, 8));
  TsCcTracker::Result r = t.feed(buf.data(), buf.size());
  EXPECT_EQ(r.ccErrors, 1);
  EXPECT_EQ(r.lostEstimate, 3);
  // legal duplicate (same cc twice)
  buf.clear();
  append(buf, tsPacket(0x100, 9));
  append(buf, tsPacket(0x100, 9));
  append(buf, tsPacket(0x100, 10));
  r = t.feed(buf.data(), buf.size());
  EXPECT_EQ(r.ccErrors, 0);
  // discontinuity indicator set: jump allowed
  buf.clear();
  append(buf, tsPacket(0x100, 3, true, true));
  append(buf, tsPacket(0x100, 4));
  r = t.feed(buf.data(), buf.size());
  EXPECT_EQ(r.ccErrors, 0);
  // adaptation-only packet keeps cc
  buf.clear();
  append(buf, tsPacket(0x100, 4, false));
  append(buf, tsPacket(0x100, 5));
  r = t.feed(buf.data(), buf.size());
  EXPECT_EQ(r.ccErrors, 0);
  EXPECT_EQ(t.ccErrors(), 1u);
  EXPECT_EQ(t.lostPackets(), 3u);
  // wrong size -> ignored
  std::vector<uint8_t> odd(100, 0x47);
  r = t.feed(odd.data(), odd.size());
  EXPECT_EQ(r.packets, 0);
}

TEST(MdiMeter, ConstantRateHasSmallDelayFactor) {
  MdiMeter::Config cfg;
  cfg.dfWarningMs = 50;
  MdiMeter m(cfg);
  const size_t bytes = 1316;
  const double rate = 6e6;
  const int64_t stepNs = int64_t(double(bytes) * 8.0 / rate * 1e9);  // ~1.75 ms
  int64_t t = 1000000000;
  int closed = 0;
  for (int i = 0; i < 2000; ++i) {  // ~3.5 s
    if (m.addPacket(t, bytes)) ++closed;
    t += stepNs;
  }
  EXPECT_GE(closed, 3);
  const MdiStats& s = m.stats();
  EXPECT_TRUE(s.active);
  EXPECT_GE(s.intervals, 3u);
  EXPECT_LT(s.dfMs, 5.0);
  EXPECT_LT(s.dfMaxMs, 5.0);
  EXPECT_DOUBLE_EQ(s.mlr, 0.0);
  EXPECT_NEAR(s.mediaRateBps, rate, rate * 0.02);
  EXPECT_EQ(m.dfSeries().size(), s.intervals);
}

TEST(MdiMeter, BurstyArrivalRaisesDelayFactorAndEmitsEvent) {
  mats::EventRecorder rec;
  mats::EventEmitter emitter(&rec, "udp://test", "QoS");
  MdiMeter::Config cfg;
  cfg.dfWarningMs = 5;
  MdiMeter m(cfg);
  m.setEventEmitter(&emitter);
  const size_t bytes = 1316;
  const int64_t stepNs = 1754666;  // nominal spacing at 6 Mbit/s
  int64_t t = 0;
  // bursts of 10 packets at the same instant, then silence for 10 steps
  for (int i = 0; i < 1500; ++i) {
    m.addPacket(t, bytes);
    if (i % 10 == 9) t += stepNs * 10;
  }
  const MdiStats& s = m.stats();
  EXPECT_GE(s.intervals, 2u);
  EXPECT_GT(s.dfMs, 10.0);  // ~10 packets worth (17.5 ms)
  EXPECT_GE(rec.countByCode("mdi_df_high"), 1u);
  EXPECT_EQ(rec.countByCode("mdi_mlr"), 0u);
}

TEST(MdiMeter, LossProducesMlr) {
  mats::EventRecorder rec;
  mats::EventEmitter emitter(&rec, "udp://test", "QoS");
  MdiMeter m;
  m.setEventEmitter(&emitter);
  const int64_t stepNs = 1754666;
  int64_t t = 0;
  for (int i = 0; i < 1200; ++i) {
    int lost = (i == 300) ? 7 : 0;
    m.addPacket(t, 1316, lost);
    t += stepNs;
  }
  const MdiStats& s = m.stats();
  EXPECT_EQ(s.lostPacketsTotal, 7u);
  EXPECT_GT(s.mlrMax, 0.0);
  EXPECT_EQ(rec.countByCode("mdi_mlr"), 1u);
  bool sawLossInSeries = false;
  for (const auto& smp : m.mlrSeries().samples())
    if (smp.v > 0) sawLossInSeries = true;
  EXPECT_TRUE(sawLossInSeries);
  // flush closes the partial interval
  EXPECT_TRUE(m.flush(t + 1000));
  m.reset();
  EXPECT_EQ(m.stats().intervals, 0u);
}

TEST(MdiMeter, DelayFactorMatchesRfc4445ForNominalRate) {
  // 1316 byte packets, nominal rate = one packet per millisecond (10.528 Mbit/s)
  const double rate = 1316.0 * 8.0 * 1000.0;
  MdiMeter::Config cfg;
  cfg.nominalBitrate = rate;
  cfg.dfWarningMs = 0;
  {
    // perfectly paced: VB(pre) = 0, VB(post) = 1 packet -> DF = 1 packet / rate = 1 ms
    MdiMeter m(cfg);
    for (int i = 0; i < 2500; ++i) m.addPacket(int64_t(i) * 1000000, 1316);
    ASSERT_GE(m.stats().intervals, 2u);
    EXPECT_NEAR(m.stats().dfMs, 1.0, 1e-6);
    EXPECT_NEAR(m.stats().dfMaxMs, 1.0, 1e-6);
    EXPECT_DOUBLE_EQ(m.stats().mediaRateBps, rate);
  }
  {
    // bursts of 10 packets at the same instant every 10 ms: DF = 10 packets / rate = 10 ms
    MdiMeter m(cfg);
    for (int i = 0; i < 2500; ++i) m.addPacket(int64_t(i / 10) * 10000000, 1316);
    ASSERT_GE(m.stats().intervals, 2u);
    EXPECT_NEAR(m.stats().dfMs, 10.0, 1e-6);
  }
  {
    // stream at half the nominal rate: the virtual buffer drains continuously (RFC 4445: no clamping),
    // so DF over a 1 s interval is about the 0.5 s deficit plus one packet
    MdiMeter m(cfg);
    for (int i = 0; i < 1500; ++i) m.addPacket(int64_t(i) * 2000000, 1316);
    ASSERT_GE(m.stats().intervals, 2u);
    EXPECT_NEAR(m.stats().dfMs, 500.0, 3.0);
  }
}

TEST(MdiMeter, MediaLossRateCountsLostPacketsPerInterval) {
  MdiMeter::Config cfg;
  cfg.intervalSec = 1.0;
  MdiMeter m(cfg);
  // interval 1: 3 + 4 lost, interval 2: none, interval 3: 2 lost via addLoss()
  for (int i = 0; i < 3000; ++i) {
    int lost = (i == 10) ? 3 : (i == 500) ? 4 : 0;
    if (i == 2100) m.addLoss(2);
    m.addPacket(int64_t(i) * 1000000, 1316, lost);
  }
  m.flush(int64_t(3000) * 1000000);
  ASSERT_EQ(m.stats().intervals, 3u);
  ASSERT_EQ(m.mlrSeries().size(), 3u);
  EXPECT_DOUBLE_EQ(m.mlrSeries().samples()[0].v, 7.0);
  EXPECT_DOUBLE_EQ(m.mlrSeries().samples()[1].v, 0.0);
  EXPECT_DOUBLE_EQ(m.mlrSeries().samples()[2].v, 2.0);
  EXPECT_EQ(m.stats().lostPacketsTotal, 9u);
  EXPECT_DOUBLE_EQ(m.stats().mlrMax, 7.0);
  EXPECT_DOUBLE_EQ(m.stats().mlrAvg, 3.0);
  // losses before the first packet are attributed to the first interval
  MdiMeter m2;
  m2.addLoss(5);
  for (int i = 0; i < 1100; ++i) m2.addPacket(int64_t(i) * 1000000, 188);
  EXPECT_EQ(m2.stats().lostPacketsTotal, 5u);
}
