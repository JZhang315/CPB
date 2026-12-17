#include <gtest/gtest.h>

#include "TestUtil.h"
#include "mats/st2110/Anc40.h"
#include "mats/st2110/Audio30.h"
#include "mats/st2110/Hbrmt.h"
#include "mats/st2110/Jxs22.h"

using namespace mats;
using namespace mats::st2110;
using st2110test::findFlow;
using st2110test::runPcap;
using st2110test::smallSpec;

TEST(St2110Audio, ToneLevelsWithSdp) {
  StreamGenSpec spec = smallSpec(30);  // 1 s
  spec.includeVideo = false;
  spec.includeAudio = true;
  spec.audio.levelDbfs = -20.0;
  St2110Analyzer a;
  GenerateResult res;
  runPcap(spec, &a, true, "tone", &res);
  EXPECT_EQ(res.audioPackets, 1000u);
  int id = findFlow(a, FlowProtocol::St2110_30);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  ASSERT_TRUE(s.audio.has_value());
  const AudioStats& au = *s.audio;
  EXPECT_TRUE(au.formatFromSdp);
  EXPECT_EQ(au.format.channels, 2);
  EXPECT_EQ(au.format.encoding, "L24");
  EXPECT_EQ(au.samplesPerPacket, 48);
  EXPECT_EQ(au.packets, 1000u);
  EXPECT_EQ(au.samplesPerChannel, 48000u);
  EXPECT_EQ(au.tsDiscontinuities, 0u);
  EXPECT_EQ(au.sizeErrors, 0u);
  EXPECT_NEAR(au.measuredPtimeMs, 1.0, 1e-6);
  ASSERT_EQ(au.levels.size(), 2u);
  for (const auto& l : au.levels) {
    EXPECT_NEAR(l.peakDbfs, -20.0, 0.01);
    EXPECT_NEAR(l.rmsDbfs, -23.0103, 0.01);
    EXPECT_NEAR(l.peakHoldDbfs, -20.0, 0.01);
  }
  EXPECT_EQ(s.info.status, FlowStatus::Ok);
}

TEST(St2110Audio, HeuristicClassificationAndLevels) {
  StreamGenSpec spec = smallSpec(15);
  spec.includeVideo = false;
  spec.includeAudio = true;
  spec.audio.channels = 4;
  spec.audio.bitDepth = 16;
  spec.audio.ptimeUs = 125;
  spec.audio.levelDbfs = -6.0;
  St2110Analyzer a;
  runPcap(spec, &a, false, "tone_heur");
  int id = findFlow(a, FlowProtocol::St2110_30);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  EXPECT_EQ(s.audio->format.source, "heuristic");
  EXPECT_EQ(s.audio->format.encoding, "L16");
  EXPECT_EQ(s.audio->format.channels, 4);
  EXPECT_EQ(s.audio->format.sampleRate, 48000);
  EXPECT_NEAR(s.audio->format.ptimeMs, 0.125, 1e-9);
  EXPECT_EQ(s.audio->packets, 4000u);
  ASSERT_EQ(s.audio->levels.size(), 4u);
  EXPECT_NEAR(s.audio->levels[3].peakDbfs, -6.0, 0.01);
  EXPECT_NEAR(s.audio->levels[3].rmsDbfs, -9.0103, 0.01);
}

TEST(St2110Anc, TimecodeEncodeDecode) {
  Timecode tc;
  tc.hours = 13;
  tc.minutes = 59;
  tc.seconds = 58;
  tc.frames = 29;
  tc.dropFrame = true;
  tc.userBits = 0xDEADBEEF;
  AncPacket p = makeAncPacket(0x60, 0x60, encodeAtc(tc), 9);
  std::vector<uint8_t> payload = buildRfc8331Payload(0x1234, 0, {p});
  Rfc8331Header h;
  std::vector<AncPacket> out;
  ASSERT_TRUE(parseRfc8331(payload.data(), payload.size(), &h, &out).ok());
  EXPECT_EQ(h.extSeqHigh, 0x1234);
  EXPECT_EQ(h.ancCount, 1);
  EXPECT_EQ(size_t(h.length) + 8, payload.size());
  ASSERT_EQ(out.size(), 1u);
  EXPECT_TRUE(out[0].parityOk);
  EXPECT_TRUE(out[0].checksumOk);
  EXPECT_EQ(out[0].lineNumber, 9);
  EXPECT_EQ(out[0].dataCount8(), 16);
  Timecode d;
  ASSERT_TRUE(decodeAtc(out[0], &d));
  EXPECT_TRUE(d == tc);
  EXPECT_EQ(d.toString(), "13:59:58;29");
  EXPECT_STREQ(ancTypeName(0x60, 0x60), "Timecode (ST 12-2 ATC)");
  EXPECT_STREQ(ancTypeName(0x61, 0x01), "CEA-708 captions (ST 334-1)");
  EXPECT_STREQ(ancTypeName(0x41, 0x07), "SCTE-104 (ST 2010)");

  // corrupt one user data word -> checksum error
  payload[20] ^= 0x01;
  out.clear();
  ASSERT_TRUE(parseRfc8331(payload.data(), payload.size(), &h, &out).ok());
  EXPECT_FALSE(out[0].checksumOk);
}

TEST(St2110Anc, GeneratedFlowCounters) {
  StreamGenSpec spec = smallSpec(45);
  spec.includeVideo = false;
  spec.includeAnc = true;
  St2110Analyzer a;
  runPcap(spec, &a, false, "anc");  // heuristic classification
  int id = findFlow(a, FlowProtocol::St2110_40);
  ASSERT_GE(id, 0);
  FlowSnapshot s;
  ASSERT_TRUE(a.flow(id, &s));
  ASSERT_TRUE(s.anc.has_value());
  EXPECT_EQ(s.anc->rtpPackets, 45u);
  EXPECT_EQ(s.anc->ancPackets, 90u);
  EXPECT_EQ(s.anc->checksumErrors, 0u);
  EXPECT_EQ(s.anc->parityErrors, 0u);
  ASSERT_EQ(s.anc->types.size(), 2u);
  EXPECT_EQ(s.anc->types[0].did, 0x60);
  EXPECT_EQ(s.anc->types[0].count, 45u);
  EXPECT_EQ(s.anc->types[1].name, "AFD / bar data (ST 2016-3)");
  EXPECT_TRUE(s.anc->hasTimecode);
  EXPECT_EQ(s.anc->lastTimecode.toString(), "00:00:01:14");  // frame 44 at 30 fps
  EXPECT_EQ(s.anc->lastAfdCode, 8);
}

TEST(St2110Summary, MixedStreams) {
  StreamGenSpec spec = smallSpec(6);
  spec.includeAudio = true;
  spec.includeAnc = true;
  St2110Analyzer a;
  EventRecorder rec;
  a.setEventSink(&rec);
  runPcap(spec, &a, true, "mixed");
  Summary s = a.summary();
  EXPECT_EQ(s.totalFlows, 3);
  EXPECT_EQ(s.activeFlows, 3);
  EXPECT_EQ(s.protocolCounts[size_t(FlowProtocol::St2110_20)], 1);
  EXPECT_EQ(s.protocolCounts[size_t(FlowProtocol::St2110_30)], 1);
  EXPECT_EQ(s.protocolCounts[size_t(FlowProtocol::St2110_40)], 1);
  EXPECT_EQ(s.statusCounts[size_t(FlowStatus::Ok)], 3);
  EXPECT_EQ(s.alerts, 0);
  EXPECT_GT(rec.countByCode("flow_new"), 2u);
  // labels from the SDP
  bool found = false;
  for (const auto& f : a.flows())
    if (f.label == "MATS test pattern") found = true;
  EXPECT_TRUE(found);
  // after the end of the capture all flows become inactive
  a.tick(a.nowNs() + 5000000000LL);
  s = a.summary();
  EXPECT_EQ(s.activeFlows, 0);
  EXPECT_EQ(s.statusCounts[size_t(FlowStatus::NotActive)], 3);
  EXPECT_GE(rec.countByCode("no_signal_start"), 1u);
}

TEST(St2110Misc, JpegXsAndHbrmtHeaders) {
  uint8_t b[8] = {0};
  JxsHeader j;
  j.t = true;
  j.k = true;
  j.last = true;
  j.interlace = 2;
  j.frameCounter = 17;
  j.sepCounter = 1000;
  j.packetCounter = 2047;
  writeJxsHeader(b, j);
  JxsHeader r;
  ASSERT_TRUE(parseJxsHeader(b, 4, &r));
  EXPECT_TRUE(r.t && r.k && r.last);
  EXPECT_EQ(r.interlace, 2);
  EXPECT_EQ(r.frameCounter, 17);
  EXPECT_EQ(r.sepCounter, 1000);
  EXPECT_EQ(r.packetCounter, 2047);

  std::vector<uint8_t> hb(8 + kHbrmtMediaBytes, 0);
  hb[0] = 0x08;          // F = 1
  hb[1] = 0x42;          // FRCount
  hb[4] = 0x02;          // MAP 0, FRAME high nibble 2
  hb[5] = 0x11;          // FRAME 0x21, FRATE high nibble 1
  hb[6] = 0x71;          // FRATE 0x17, SAMPLE 1
  HbrmtHeader h;
  ASSERT_TRUE(parseHbrmtHeader(hb.data(), hb.size(), &h));
  EXPECT_TRUE(h.videoFormatPresent);
  EXPECT_EQ(h.frameCount, 0x42);
  EXPECT_EQ(h.frame, 0x21);
  EXPECT_EQ(h.frate, 0x17);
  EXPECT_EQ(h.sample, 1);
  EXPECT_EQ(h.headerSize, 8u);
  EXPECT_NEAR(hbrmtFrateHz(h.frate), 29.97, 0.01);
}
