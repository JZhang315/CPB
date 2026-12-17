#include <gtest/gtest.h>

#include <cmath>

#include "TsTestUtil.h"
#include "mats/ts/TimingSeries.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

TEST(OffsetSeries, BoundedByStride) {
  OffsetSeries s(100);
  for (int i = 0; i < 1000; ++i) s.push(i * 188, i, double(i));
  EXPECT_LE(s.size(), 100u);
  EXPECT_GE(s.size(), 50u);
  EXPECT_GT(s.stride(), 1u);
  EXPECT_EQ(s.samples().front().packetIndex, 0);
  EXPECT_GT(s.samples().back().packetIndex, 900);  // whole range covered
  for (size_t i = 1; i < s.size(); ++i) EXPECT_LT(s.samples()[i - 1].offset, s.samples()[i].offset);
}

TEST(OffsetSeries, DecimateMinMaxKeepsSpikes) {
  std::vector<OffsetSample> v;
  for (int i = 0; i < 10000; ++i) {
    OffsetSample s;
    s.offset = i;
    s.packetIndex = i;
    s.value = (i == 4321) ? 1000.0 : (i == 7777 ? -500.0 : 1.0);
    v.push_back(s);
  }
  auto d = decimateMinMax(v, 100);
  EXPECT_LE(d.size(), 200u);
  double mx = -1e9, mn = 1e9;
  for (auto& s : d) {
    mx = std::max(mx, s.value);
    mn = std::min(mn, s.value);
  }
  EXPECT_EQ(mx, 1000.0);
  EXPECT_EQ(mn, -500.0);
  for (size_t i = 1; i < d.size(); ++i) EXPECT_LE(d[i - 1].offset, d[i].offset);
  auto part = decimateMinMax(v, 10, 2000, 2999);
  for (auto& s : part) {
    EXPECT_GE(s.offset, 2000);
    EXPECT_LE(s.offset, 2999);
  }
  EXPECT_EQ(decimateMinMax(v, 10000).size(), v.size());
}

TEST(OffsetSeries, PresentationOrderDeltas) {
  // decode order I0 P3 B1 B2 P6 B4 B5 (frame = 3600 ticks), PTS wrapping 2^33 in the middle
  const int64_t base = (int64_t(1) << 33) - 3 * 3600;
  int order[] = {0, 3, 1, 2, 6, 4, 5};
  std::vector<OffsetSample> pts;
  for (int k = 0; k < 7; ++k) {
    OffsetSample s;
    s.offset = k * 1000;
    s.packetIndex = k;
    s.value = double((base + order[k] * 3600) % (int64_t(1) << 33));
    pts.push_back(s);
  }
  auto d = presentationOrderDeltas(pts);
  ASSERT_EQ(d.size(), 6u);
  for (auto& s : d) EXPECT_NEAR(s.value, 40.0, 1e-9);
  for (size_t i = 1; i < d.size(); ++i) EXPECT_LE(d[i - 1].offset, d[i].offset);
  auto dd = decodeOrderDeltas(pts);
  ASSERT_EQ(dd.size(), 6u);
  EXPECT_NEAR(dd[0].value, 120.0, 1e-9);
  EXPECT_NEAR(dd[1].value, -80.0, 1e-9);
  EXPECT_EQ(offsetSamplesToJson(d).size(), 6u);
}

TEST(OffsetSeries, AnalyzerSeries) {
  SynthStream ss;
  Bytes data = ss.build(3.0);
  TsAnalyzer a;
  a.feed(data.data(), data.size(), 0);
  a.flush();
  auto pcr = a.offsetSeries(OffsetSeriesType::Pcr, 0x101);
  EXPECT_EQ(pcr.size(), 150u);
  for (auto& s : pcr) EXPECT_EQ(s.offset, s.packetIndex * 188);
  auto pts = a.offsetSeries(OffsetSeriesType::Pts, 0x101);
  EXPECT_EQ(pts.size(), 75u);
  auto lat = a.offsetSeries(OffsetSeriesType::PtsMinusPcr, 0x101);
  ASSERT_FALSE(lat.empty());
  for (auto& s : lat) EXPECT_NEAR(s.value, 500.0, 3.0);
  auto dyn = a.offsetSeries(OffsetSeriesType::PtsDelta, 0x101);
  ASSERT_EQ(dyn.size(), 74u);
  for (auto& s : dyn) EXPECT_NEAR(s.value, 40.0, 2.0);  // PES slots are quantised to packet positions
  auto dts = a.offsetSeries(OffsetSeriesType::DtsDelta, 0x101);  // no DTS: PTS in decode order
  EXPECT_EQ(dts.size(), 74u);
  auto br = a.offsetSeries(OffsetSeriesType::Bitrate, -1);
  ASSERT_GE(br.size(), 2u);
  EXPECT_NEAR(br.front().value, 2e6, 2e4);
  auto acc = a.offsetSeries(OffsetSeriesType::PcrAccuracy, 0x101);
  ASSERT_FALSE(acc.empty());
  for (auto& s : acc) EXPECT_LT(std::fabs(s.value), 50.0);
  auto pids = a.offsetSeriesPids(OffsetSeriesType::Pts);
  ASSERT_EQ(pids.size(), 1u);
  EXPECT_EQ(pids[0], 0x101);
  EXPECT_EQ(a.packetIndexOf(188 * 10 + 5), 10);
  TsAnalyzer::Options off;
  off.collectOffsetSeries = false;
  TsAnalyzer b(off);
  b.feed(data.data(), data.size(), 0);
  EXPECT_TRUE(b.offsetSeries(OffsetSeriesType::Pcr, 0x101).empty());
}

TEST(OffsetSeries, LivePcrClockMeasurements) {
  // arrival clock runs 100 ppm faster than the PCR clock
  SynthStream ss;
  Bytes data = ss.build(12.0);
  TsAnalyzer::Options o;
  o.liveMode = true;
  TsAnalyzer a(o);
  const double pktSec = 188.0 * 8.0 / ss.rateBps;
  const int64_t t0 = 1000 * kNsPerSec;
  for (size_t i = 0; i < data.size(); i += 188 * 7) {
    const size_t n = std::min<size_t>(188 * 7, data.size() - i);
    const double t = double((i + n) / 188) * pktSec * (1.0 + 100e-6);  // stamped when the last byte arrived
    a.feed(data.data() + i, n, t0 + int64_t(t * 1e9));
  }
  TsSnapshot s = a.snapshot();
  const PidInfo* v = s.findPid(0x101);
  ASSERT_NE(v, nullptr);
  ASSERT_TRUE(v->pcr.clockMeasurementsValid);
  EXPECT_NEAR(v->pcr.frequencyOffsetPpm, -100.0, 2.0);
  EXPECT_LT(std::fabs(v->pcr.driftRatePpmPerHour), 1000.0);
  EXPECT_LT(v->pcr.jitterMaxNs, 20000.0);
}
