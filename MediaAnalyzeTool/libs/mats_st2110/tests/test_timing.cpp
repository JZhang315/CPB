#include <gtest/gtest.h>

#include <cmath>

#include "TestUtil.h"
#include "mats/st2110/Timing21.h"

using namespace mats;
using namespace mats::st2110;
using st2110test::findFlow;
using st2110test::runPcap;
using st2110test::smallSpec;

TEST(St2110Timing, ParametersFor1080p) {
  VideoFormat f;
  f.width = 1920;
  f.height = 1080;
  f.rateNum = 30000;
  f.rateDen = 1001;
  TimingParams nl = computeTimingParams(SenderType::NL, f, 4320);
  double tframe = 1e9 * 1001.0 / 30000.0;
  EXPECT_NEAR(nl.trsNs, tframe / 4320.0, 1e-6);
  EXPECT_NEAR(nl.troDefaultNs, 43.0 / 1125.0 * tframe, 1e-6);
  EXPECT_EQ(nl.vrxFull, 8);   // max(8, 4320 / (27000 * Tframe)) = max(8, 4)
  EXPECT_EQ(nl.cmax, 4);
  TimingParams n = computeTimingParams(SenderType::N, f, 4320);
  EXPECT_NEAR(n.trsNs, tframe * 1080.0 / 1125.0 / 4320.0, 1e-6);
  TimingParams w = computeTimingParams(SenderType::W, f, 4320);
  EXPECT_EQ(w.vrxFull, 720);
  EXPECT_EQ(w.cmax, 16);
}

TEST(St2110Timing, LogHistogram) {
  LogHistogram h(10.0, 1e6, 1);
  h.add(0.0);
  h.add(5.0);
  h.add(15.0);
  h.add(-150.0);
  h.add(5e7);  // clamped into the outermost bin
  EXPECT_EQ(h.total(), 5u);
  auto bins = h.bins(true);
  ASSERT_EQ(bins.size(), 4u);
  EXPECT_DOUBLE_EQ(bins[0].lowNs, -1000.0);
  EXPECT_DOUBLE_EQ(bins[0].highNs, -100.0);
  EXPECT_EQ(bins[1].count, 2u);  // centre bin
  EXPECT_DOUBLE_EQ(bins[2].lowNs, 10.0);
  EXPECT_DOUBLE_EQ(bins[3].highNs, 1e6);
}

TEST(St2110Timing, Ideal1080pNarrowLinearPasses) {
  StreamGenSpec spec = smallSpec(3);
  spec.video.width = 1920;
  spec.video.height = 1080;
  spec.video.rateNum = 30000;
  spec.video.rateDen = 1001;
  St2110Analyzer a;
  GenerateResult res;
  runPcap(spec, &a, true, "1080p", &res);
  EXPECT_EQ(res.packetsPerFrame, 4320);
  int id = findFlow(a, FlowProtocol::St2110_20);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_EQ(s.video->packetsPerFrameCur, 4320);
  EXPECT_EQ(s.video->integrity.completeFrames, 3u);
  EXPECT_EQ(s.video->srdLengthMax, 1200);
  EXPECT_TRUE(s.timing->compliant);
  EXPECT_EQ(s.timing->detected, SenderType::NL);
  EXPECT_LE(s.timing->vrxPeak, 2);
  EXPECT_NEAR(s.timing->troNs.mean(), s.timing->troDefaultNs, 2.0);
}

TEST(St2110Timing, GappedSenderDetectedAsNarrow) {
  StreamGenSpec spec = smallSpec(6);
  spec.video.senderType = SenderType::N;
  St2110Analyzer a;
  runPcap(spec, &a, false, "gapped");  // no SDP: sender type must be detected
  int id = findFlow(a, FlowProtocol::St2110_20);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  ASSERT_TRUE(s.timing.has_value());
  EXPECT_TRUE(s.timing->gapped);
  EXPECT_EQ(s.timing->detected, SenderType::N);
  EXPECT_TRUE(s.timing->compliant);
}

TEST(St2110Timing, BurstFailsNarrowVrx) {
  StreamGenSpec spec = smallSpec(8);
  spec.impairments.burstFrames = {5};
  St2110Analyzer a;
  runPcap(spec, &a, true, "burst");
  int id = findFlow(a, FlowProtocol::St2110_20);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  const TimingStats& t = *s.timing;
  EXPECT_EQ(t.declared, SenderType::NL);
  EXPECT_FALSE(t.compliant);
  EXPECT_FALSE(t.models[0].pass);  // N
  EXPECT_FALSE(t.models[1].pass);  // NL
  EXPECT_EQ(t.models[1].framesFailed, 1u);
  EXPECT_GT(t.vrxPeak, t.vrxLimit);
  EXPECT_GT(t.cinstPeak, t.cmax);
  // every frame other than the burst one is fine: the integrity is unaffected
  EXPECT_EQ(s.video->integrity.completeFrames, 8u);
  EXPECT_EQ(s.info.worstStatus, FlowStatus::Major);
}

TEST(St2110Timing, JitterWithinNarrowLimits) {
  StreamGenSpec spec = smallSpec(6);
  spec.impairments.jitterNs = 2000;  // +-2 us on a 185 us packet spacing
  St2110Analyzer a;
  runPcap(spec, &a, true, "jitter");
  int id = findFlow(a, FlowProtocol::St2110_20);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_TRUE(s.timing->compliant);
  EXPECT_GT(s.timing->pitNs.max() - s.timing->pitNs.min(), 100.0);
}

TEST(St2110Timing, UtcTimestampsResolvedWithLeapOffset) {
  // the same stream with timestamps shifted to UTC (TAI - 37 s), as a system clock capture would have them
  StreamGenSpec spec = smallSpec(3);
  std::vector<GeneratedPacket> pk;
  ASSERT_TRUE(generatePackets(spec, [&](const GeneratedPacket& p) { pk.push_back(p); }).ok());
  St2110Analyzer a;
  a.addSdp(generateSdp(spec));
  for (const auto& p : pk) {
    PacketView v;
    v.timestampNs = p.timestampNs - kTaiUtcOffsetSec * 1000000000LL;
    v.tsSource = TimestampSource::Kernel;
    v.src = p.src;
    v.dst = p.dst;
    v.payload = p.data.data();
    v.payloadSize = p.data.size();
    a.onPacket(v);
  }
  a.finish();
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(findFlow(a, FlowProtocol::St2110_20), &s));
  EXPECT_EQ(s.timing->clockMode, "UTC+leap");
  EXPECT_TRUE(s.timing->estimated);  // software (kernel) timestamps
  EXPECT_NEAR(s.timing->troNs.mean(), s.timing->troDefaultNs, 2.0);
}
