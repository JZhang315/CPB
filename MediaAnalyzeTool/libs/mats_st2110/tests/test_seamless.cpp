#include <gtest/gtest.h>

#include "TestUtil.h"
#include "mats/st2110/Seamless7.h"

using namespace mats;
using namespace mats::st2110;
using st2110test::findFlow;
using st2110test::runPcap;
using st2110test::smallSpec;

TEST(St2110Seamless, MergeAlternatingLosses) {
  SeamlessMerger m(1024, 16);
  // 70000 packets (wraps the 16-bit sequence); leg A loses seq%20==0, leg B loses seq%20==10, both lose 555.
  const int n = 70000;
  for (int i = 0; i < n; ++i) {
    uint32_t seq = uint32_t((65000 + i) & 0xFFFF);
    int64_t t = int64_t(i) * 10000;
    if (i % 20 != 0 && i != 555) m.add(0, seq, t);
    if (i % 20 != 10 && i != 555) m.add(1, seq, t + 1000000);  // leg B 1 ms later
  }
  m.flush();
  const SeamlessStats& s = m.stats();
  EXPECT_EQ(s.expected, uint64_t(n));
  EXPECT_EQ(s.mergedLost, 1u);
  EXPECT_EQ(s.mergedReceived, uint64_t(n - 1));
  EXPECT_EQ(s.legs[0].lost, uint64_t(n / 20 + 1));
  EXPECT_EQ(s.legs[1].lost, uint64_t(n / 20 + 1));
  EXPECT_EQ(s.legs[0].onlyThisLeg, uint64_t(n / 20));
  EXPECT_EQ(s.legs[1].onlyThisLeg, uint64_t(n / 20));
  EXPECT_NEAR(s.skewNs.mean(), 1e6, 1e-6);
  EXPECT_EQ(s.outOfWindow, 0u);
  EXPECT_EQ(s.skewClass.substr(0, 1), "A");
}

TEST(St2110Seamless, LegBStartsEarlier) {
  SeamlessMerger m(256, 16);
  for (int i = 0; i < 100; ++i) {
    if (i >= 5) m.add(0, uint32_t(i), i * 1000);
    m.add(1, uint32_t(i), i * 1000 + 10);
  }
  m.flush();
  EXPECT_EQ(m.stats().expected, 100u);
  EXPECT_EQ(m.stats().mergedLost, 0u);
  EXPECT_EQ(m.stats().legs[0].lost, 5u);
  EXPECT_EQ(m.stats().legs[1].lost, 0u);
}

TEST(St2110Seamless, AnalyzerWithSdpDupGroup) {
  StreamGenSpec spec = smallSpec(6);
  spec.seamlessLegB = true;
  spec.legBDelayNs = 3000;
  spec.impairments.dropPackets = {100, 102, 400};
  spec.impairments.dropPacketsLegB = {101, 103, 400, 900};
  St2110Analyzer a;
  runPcap(spec, &a, true, "dup7");
  std::vector<SeamlessStats> g = a.seamless();
  ASSERT_EQ(g.size(), 1u);
  EXPECT_EQ(g[0].legs[0].lost, 3u);
  EXPECT_EQ(g[0].legs[1].lost, 4u);
  EXPECT_EQ(g[0].mergedLost, 1u);   // packet 400 lost on both legs
  EXPECT_EQ(g[0].expected, 6u * 180u);
  EXPECT_NEAR(g[0].skewNs.mean(), 3000.0, 1e-6);
  int fa = findFlow(a, FlowProtocol::St2110_20, 0), fb = findFlow(a, FlowProtocol::St2110_20, 1);
  ASSERT_GE(fa, 0);
  ASSERT_GE(fb, 0);
  FlowSnapshot sa, sb;
  ASSERT_TRUE(a.flow(fa, &sa));
  ASSERT_TRUE(a.flow(fb, &sb));
  EXPECT_EQ(sa.info.seamlessGroup, 0);
  EXPECT_EQ(sb.info.seamlessGroup, 0);
  EXPECT_NE(sa.info.seamlessLeg, sb.info.seamlessLeg);
}

TEST(St2110Seamless, AutoPairingWithoutSdp) {
  StreamGenSpec spec = smallSpec(4);
  spec.seamlessLegB = true;
  spec.impairments.dropPacketsLegB = {50};
  St2110Analyzer a;
  runPcap(spec, &a, false, "dup7auto");
  std::vector<SeamlessStats> g = a.seamless();
  ASSERT_EQ(g.size(), 1u);
  EXPECT_EQ(g[0].mergedLost, 0u);
  EXPECT_EQ(g[0].legs[0].lost + g[0].legs[1].lost, 1u);
}
