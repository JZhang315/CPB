#include <gtest/gtest.h>

#include "TestUtil.h"
#include "mats/st2110/Rfc4175.h"

using namespace mats;
using namespace mats::st2110;
using st2110test::findFlow;
using st2110test::runPcap;
using st2110test::smallSpec;

TEST(St2110Video, PgroupPackUnpackRoundTrip) {
  for (int depth : {8, 10, 12}) {
    for (Sampling s : {Sampling::YCbCr422, Sampling::YCbCr444}) {
      VideoGenConfig c;
      c.width = 64;
      c.height = 8;
      c.sampling = s;
      c.depth = depth;
      c.startTaiNs = st2110test::kStartTai;
      VideoGenerator g(c);
      VideoFrame src = g.renderFrame(3);
      PgroupInfo pg = pgroupFor(s, depth);
      VideoFrame dst;
      dst.allocate(src.width, src.height, src.format);
      std::vector<uint8_t> buf(size_t(src.width / pg.pixels * pg.bytes));
      for (int y = 0; y < src.height; ++y) {
        packPixels(src, s, depth, 0, y, src.width, buf.data());
        unpackPixels(buf.data(), s, depth, src.width, &dst, 0, y);
      }
      EXPECT_TRUE(dst.planes == src.planes) << samplingName(s) << " " << depth;
    }
  }
}

TEST(St2110Video, GeneratorToPcapIdealStream) {
  StreamGenSpec spec = smallSpec(10);
  St2110Analyzer a;
  GenerateResult res;
  runPcap(spec, &a, true, "ideal", &res);
  EXPECT_EQ(res.packetsPerFrame, 180);
  EXPECT_EQ(res.videoPackets, 1800u);

  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  ASSERT_TRUE(s.video.has_value());
  ASSERT_TRUE(s.timing.has_value());
  const VideoStats& v = *s.video;
  EXPECT_EQ(s.info.packets, 1800u);
  EXPECT_EQ(v.packets, 1800u);
  EXPECT_EQ(v.integrity.totalFrames, 10u);
  EXPECT_EQ(v.integrity.completeFrames, 10u);
  EXPECT_EQ(v.integrity.incompleteFrames, 0u);
  EXPECT_EQ(v.integrity.missingLines, 0u);
  EXPECT_EQ(v.packetsPerFrameCur, 180);
  EXPECT_EQ(v.packetsPerFrameMin, 180);
  EXPECT_EQ(v.packetsPerFrameMax, 180);
  EXPECT_EQ(v.srdCountHist[1], 1800u);
  EXPECT_EQ(v.srdCountHist[2], 0u);
  EXPECT_EQ(v.srdLengthMin, 800);
  EXPECT_EQ(v.srdLengthMax, 800);
  EXPECT_EQ(v.pgroup.bytes, 5);
  EXPECT_EQ(v.pgroup.pixels, 2);
  EXPECT_EQ(v.packingDetected, Packing::GPM);
  EXPECT_TRUE(v.formatFromSdp);
  EXPECT_EQ(s.info.rtpSeq.lost, 0u);
  EXPECT_EQ(s.info.rtpSeq.gapEvents, 0u);
  EXPECT_EQ(s.info.rtpSeq.duplicates, 0u);
  EXPECT_EQ(v.extSeq.lost, 0u);
  EXPECT_EQ(v.lastExtSeq, 1799u);
  EXPECT_NEAR(v.measuredFrameRate, 30.0, 1e-6);
  EXPECT_EQ(s.info.status, FlowStatus::Ok);
  EXPECT_EQ(s.info.recent.size(), 100u);

  const TimingStats& t = *s.timing;
  EXPECT_TRUE(t.valid);
  EXPECT_FALSE(t.estimated);
  EXPECT_EQ(t.clockMode, "TAI");
  EXPECT_EQ(t.framesAnalyzed, 10u);
  EXPECT_EQ(t.detected, SenderType::NL);
  EXPECT_EQ(t.evaluated, SenderType::NL);
  EXPECT_TRUE(t.compliant);
  EXPECT_TRUE(t.models[1].pass);
  EXPECT_LE(t.vrxPeak, 2);
  EXPECT_EQ(t.vrxLimit, 8);
  EXPECT_LE(t.cinstPeak, 2);
  EXPECT_NEAR(t.troNs.mean(), t.troDefaultNs, 2.0);
  double trs = 1e9 / 30.0 / 180.0;
  EXPECT_NEAR(t.pitNs.mean(), trs, 1.0);
  EXPECT_NEAR(t.pitNs.min(), trs, 2.0);
  // ideal pacing: every packet within +-10 ns of its scheduled time (centre bin of the log histogram)
  auto dev = t.deviationHist.bins(true);
  ASSERT_EQ(dev.size(), 1u);
  EXPECT_DOUBLE_EQ(dev[0].lowNs, -10.0);
  EXPECT_EQ(dev[0].count, 1800u);

  Summary sum = a.summary();
  EXPECT_EQ(sum.totalFlows, 1);
  EXPECT_EQ(sum.activeFlows, 1);
  EXPECT_EQ(sum.protocolCounts[size_t(FlowProtocol::St2110_20)], 1);
  EXPECT_EQ(sum.statusCounts[size_t(FlowStatus::Ok)], 1);
  EXPECT_EQ(sum.alerts, 0);
  EXPECT_EQ(sum.networks, 1);
  EXPECT_GT(sum.totalBitrate, 1e6);
  Json j = a.toJson(true);
  EXPECT_EQ(j["summary"]["totalFlows"].asInt(), 1);
  EXPECT_EQ(j["flows"][0]["timing"]["status"].asString(), "PASS");
}

TEST(St2110Video, ReconstructedFrameIsPixelExact) {
  StreamGenSpec spec = smallSpec(4);
  St2110Analyzer a;
  runPcap(spec, &a, true, "exact");
  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  VideoFrame got;
  ASSERT_TRUE(a.previewFrame(id, &got));
  VideoGenerator g(spec.video);
  VideoFrame want = g.renderFrame(3);
  ASSERT_EQ(got.format, PixelFormat::YUV422P10);
  ASSERT_EQ(got.width, 320);
  ASSERT_EQ(got.height, 180);
  EXPECT_TRUE(got.planes == want.planes);
  VideoFrame thumb;
  ASSERT_TRUE(a.previewFrame(id, &thumb, 160));
  EXPECT_EQ(thumb.width, 160);
  EXPECT_EQ(thumb.height, 90);
  EXPECT_EQ(thumb.sample(0, 10, 10), want.sample(0, 20, 20));
}

TEST(St2110Video, MultiSrdAndEightBit) {
  StreamGenSpec spec = smallSpec(3);
  spec.video.depth = 8;
  spec.video.allowMultiSrd = true;
  St2110Analyzer a;
  GenerateResult res;
  runPcap(spec, &a, true, "multisrd", &res);
  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  // 640 bytes per line, 1200-byte packets -> lines span packets
  EXPECT_GT(s.video->srdCountHist[2], 0u);
  EXPECT_TRUE(s.video->multiLinePackets);
  EXPECT_EQ(s.video->integrity.completeFrames, 3u);
  VideoFrame got;
  ASSERT_TRUE(a.previewFrame(id, &got));
  VideoGenerator g(spec.video);
  EXPECT_TRUE(got.planes == g.renderFrame(2).planes);
}

TEST(St2110Video, ImpairmentsDetectedExactly) {
  StreamGenSpec spec = smallSpec(10);
  // 180 packets per frame. Drops in frames 1, 2, 4; duplicates in frames 1 and 3; reorders in frames 2 and 5.
  spec.impairments.dropPackets = {205, 410, 777};
  spec.impairments.duplicatePackets = {300, 600};
  spec.impairments.reorderPackets = {450, 1000};
  St2110Analyzer a;
  runPcap(spec, &a, true, "impair");
  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_EQ(s.info.rtpSeq.lost, 3u);
  EXPECT_EQ(s.info.rtpSeq.duplicates, 2u);
  EXPECT_EQ(s.info.rtpSeq.reordered, 2u);
  EXPECT_EQ(s.video->extSeq.lost, 3u);
  EXPECT_EQ(s.video->extSeq.duplicates, 2u);
  EXPECT_EQ(s.video->extSeq.reordered, 2u);
  EXPECT_EQ(s.video->integrity.totalFrames, 10u);
  EXPECT_EQ(s.video->integrity.incompleteFrames, 3u);
  EXPECT_EQ(s.video->integrity.completeFrames, 7u);
  EXPECT_EQ(s.video->integrity.missingLines, 3u);
  EXPECT_EQ(s.video->integrity.missingPackets, 3u);
  EXPECT_EQ(s.video->integrity.framesWithMissingLines, 3u);
  EXPECT_EQ(s.video->integrity.outOfOrderFrames, 2u);
  EXPECT_EQ(s.info.worstStatus, FlowStatus::Major);  // 3 of ~1800 packets lost (< 1 %) -> Major
}

TEST(St2110Video, FrozenFramesDetected) {
  StreamGenSpec spec = smallSpec(10);
  spec.impairments.freezes = {{4, 3}};
  St2110Analyzer a;
  runPcap(spec, &a, true, "freeze");
  int id = findFlow(a, FlowProtocol::St2110_20);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_EQ(s.video->picture.framesChecked, 10u);
  EXPECT_EQ(s.video->picture.frozenFrames, 3u);
  EXPECT_EQ(s.video->picture.frozenEpisodes, 1u);
  EXPECT_EQ(s.video->picture.blackFrames, 0u);
  ASSERT_FALSE(s.video->picture.episodes.empty());
  EXPECT_EQ(s.video->picture.episodes[0].kind, EpisodeKind::Frozen);
  EXPECT_EQ(s.video->picture.episodes[0].frames, 3u);
  EXPECT_FALSE(s.video->picture.episodes[0].ongoing());
}

TEST(St2110Video, HeuristicFormatWithoutSdp) {
  StreamGenSpec spec = smallSpec(4);
  spec.video.width = 640;
  spec.video.height = 360;
  spec.video.maxPayloadBytes = 400;  // 1600 bytes per line -> 4 packets per line
  St2110Analyzer a;
  runPcap(spec, &a, false, "heur");
  int id = findFlow(a, FlowProtocol::St2110_20);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_EQ(s.info.packets, 4u * 360u * 4u);
  EXPECT_EQ(s.video->format.source, "heuristic");
  EXPECT_EQ(s.video->format.width, 640);
  EXPECT_EQ(s.video->format.height, 360);
  EXPECT_EQ(s.video->format.sampling, Sampling::YCbCr422);
  EXPECT_EQ(s.video->format.depth, 10);
  EXPECT_EQ(s.video->format.rateNum, 30);
  EXPECT_EQ(s.video->integrity.totalFrames, 4u);
  VideoFrame got;
  ASSERT_TRUE(a.previewFrame(id, &got));
}
