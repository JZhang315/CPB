#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/core/Event.h"
#include "mats/ts/Scte35.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {
// SCTE 35 (2019) section 14 sample messages.
const char* kTimeSignalB64 = "/DA0AAAAAAAA///wBQb+cr0AUAAeAhxDVUVJSAAAjn/PAAGlmbAICAAAAAAsoKGKNAIAmsnRfg==";
const char* kTimeSignalHex =
    "FC3034000000000000FFFFF00506FE72BD0050001E021C435545494800008E7FCF0001A599B00808000000002CA0A18A3402009AC9D17E";
const char* kSpliceInsertHex =
    "FC302F000000000000FFFFF014054800008F7FEFFE7369C02EFE0052CCF500000000000A0008435545490000013562DBA30A";
}  // namespace

TEST(Scte35, Base64MatchesHex) {
  EXPECT_EQ(base64Decode(kTimeSignalB64), fromHex(kTimeSignalHex));
  Bytes b = fromHex(kTimeSignalHex);
  EXPECT_TRUE(verifySectionCrc(b.data(), b.size()));
}

TEST(Scte35, TimeSignalPlacementOpportunityStart) {
  Bytes b = fromHex(kTimeSignalHex);
  SpliceInfoSection s;
  ASSERT_TRUE(parseSpliceInfoSection(b.data(), b.size(), &s));
  EXPECT_TRUE(s.crcValid);
  EXPECT_EQ(s.tableId, 0xFC);
  EXPECT_EQ(s.sectionLength, 0x34);
  EXPECT_FALSE(s.encrypted);
  EXPECT_EQ(s.ptsAdjustment, 0);
  EXPECT_EQ(s.tier, 0xFFF);
  EXPECT_EQ(s.spliceCommandType, 0x06);
  ASSERT_TRUE(s.timeSignal.timeSpecified);
  EXPECT_EQ(s.timeSignal.pts, 0x072BD0050LL);
  EXPECT_EQ(s.effectiveSplicePts(), 0x072BD0050LL);
  ASSERT_EQ(s.segmentations.size(), 1u);
  const Scte35Segmentation& g = s.segmentations[0];
  EXPECT_EQ(g.eventId, 0x4800008Eu);
  EXPECT_FALSE(g.cancel);
  EXPECT_TRUE(g.programSegmentation);
  EXPECT_TRUE(g.durationFlag);
  EXPECT_EQ(g.duration, 0x0001A599B0LL);  // 307 s
  EXPECT_EQ(g.upidType, 0x08);
  EXPECT_EQ(g.upid, fromHex("000000002CA0A18A"));
  EXPECT_EQ(g.typeId, 0x34);
  EXPECT_EQ(g.segmentNum, 2);
  EXPECT_EQ(g.segmentsExpected, 0);
  EXPECT_FALSE(g.typeName.empty());
  Json j = s.toJson();
  EXPECT_EQ(j["splice_command_type"].asString(), "0x06");
}

TEST(Scte35, SpliceInsertOutOfNetwork) {
  Bytes b = fromHex(kSpliceInsertHex);
  SpliceInfoSection s;
  ASSERT_TRUE(parseSpliceInfoSection(b.data(), b.size(), &s));
  EXPECT_TRUE(s.crcValid);
  EXPECT_EQ(s.spliceCommandType, 0x05);
  const Scte35SpliceInsert& si = s.spliceInsert;
  EXPECT_EQ(si.spliceEventId, 0x4800008Fu);
  EXPECT_FALSE(si.cancel);
  EXPECT_TRUE(si.outOfNetwork);
  EXPECT_TRUE(si.programSplice);
  EXPECT_TRUE(si.durationFlag);
  EXPECT_FALSE(si.spliceImmediate);
  ASSERT_TRUE(si.spliceTime.timeSpecified);
  EXPECT_EQ(si.spliceTime.pts, 0x07369C02ELL);
  ASSERT_TRUE(si.breakDuration.present);
  EXPECT_TRUE(si.breakDuration.autoReturn);
  EXPECT_EQ(si.breakDuration.duration, 0x00052CCF5LL);  // 60.293567 s
  EXPECT_EQ(si.uniqueProgramId, 0);
  EXPECT_EQ(si.availNum, 0);
  EXPECT_EQ(si.availsExpected, 0);
  ASSERT_EQ(s.descriptors.size(), 1u);
  EXPECT_EQ(s.descriptors[0].tag, 0x00);  // avail_descriptor
  EXPECT_EQ(s.descriptors[0].identifier, 0x43554549u);
}

TEST(Scte35, CorruptCrcDetected) {
  Bytes b = fromHex(kSpliceInsertHex);
  b[20] ^= 0x01;
  SpliceInfoSection s;
  parseSpliceInfoSection(b.data(), b.size(), &s);
  EXPECT_FALSE(s.crcValid);
}

TEST(Scte35, PtsAdjustmentWraps) {
  Bytes b = fromHex(kTimeSignalHex);
  // pts_adjustment = 2^33 - 1  -> (pts + adj) mod 2^33 = pts - 1
  b[4] = 0x01;
  for (int i = 5; i < 9; ++i) b[i] = 0xFF;
  uint32_t crc = crc32Mpeg2(b.data(), b.size() - 4);
  wr32(&b[b.size() - 4], crc);
  SpliceInfoSection s;
  ASSERT_TRUE(parseSpliceInfoSection(b.data(), b.size(), &s));
  EXPECT_TRUE(s.crcValid);
  EXPECT_EQ(s.effectiveSplicePts(), 0x072BD0050LL - 1);
}

TEST(Scte35, AnalyzerProducesCueEvents) {
  // PAT + PMT with a SCTE-35 PID (stream_type 0x86, CUEI registration) + PCR + cues
  Bytes data;
  uint8_t ccPat = 0, ccPmt = 0, ccScte = 0;
  Bytes reg = {0x05, 0x04, 'C', 'U', 'E', 'I'};
  Bytes pat = makePat(1, 0, {{1, 0x100}});
  Bytes pmt = makePmt(1, 0, 0x101, {{0x1B, 0x101, {}}, {0x86, 0x1F0, {}}}, reg);
  append(data, packetizeSection(0, pat, ccPat));
  append(data, packetizeSection(0x100, pmt, ccPmt));
  // PCR at 0x072BD0050*300 - 4 s so the pre-roll is 4000 ms
  const int64_t pcr = (0x072BD0050LL - 4 * 90000) * 300;
  PacketSpec p;
  p.pid = 0x101;
  p.payload = false;
  p.pcr = pcr;
  append(data, makePacket(p));
  Bytes ts = fromHex(kTimeSignalHex);
  Bytes ins = fromHex(kSpliceInsertHex);
  append(data, packetizeSection(0x1F0, ts, ccScte));
  append(data, packetizeSection(0x1F0, ts, ccScte));  // repetition: ignored
  append(data, packetizeSection(0x1F0, ins, ccScte));
  TsAnalyzer a;
  EventRecorder rec;
  a.setEventSink(&rec);
  std::vector<Scte35Event> cues;
  a.setScte35Callback([&](const Scte35Event& e) { cues.push_back(e); });
  a.feed(data.data(), data.size(), 0);
  ASSERT_EQ(cues.size(), 2u);
  EXPECT_EQ(cues[0].commandType, 0x06);
  EXPECT_EQ(cues[0].pid, 0x1F0);
  EXPECT_EQ(cues[0].serviceId, 1);
  EXPECT_EQ(cues[0].splicePts, 0x072BD0050LL);
  ASSERT_TRUE(cues[0].preRollValid);
  EXPECT_NEAR(cues[0].preRollMs, 4000.0, 1.0);
  EXPECT_EQ(cues[0].eventId, 0x4800008Eu);
  ASSERT_EQ(cues[0].segmentationTypes.size(), 1u);
  EXPECT_EQ(cues[1].commandType, 0x05);
  EXPECT_TRUE(cues[1].outOfNetwork);
  EXPECT_EQ(cues[1].duration90k, 0x00052CCF5LL);
  EXPECT_TRUE(cues[1].autoReturn);
  TsSnapshot s = a.snapshot();
  EXPECT_EQ(s.scte35.size(), 2u);
  const PidInfo* pi = s.findPid(0x1F0);
  ASSERT_NE(pi, nullptr);
  EXPECT_EQ(pi->kind, PidKind::SCTE35);
  size_t scteEvents = 0;
  for (auto& e : rec.events())
    if (e.category == "SCTE35") ++scteEvents;
  EXPECT_EQ(scteEvents, 2u);
  // CRC error path
  Bytes bad = ins;
  bad[25] ^= 0x40;
  Bytes more;
  append(more, packetizeSection(0x1F0, bad, ccScte));
  a.feed(more.data(), more.size(), 0);
  EXPECT_EQ(rec.countByCode("scte35_crc_error"), 1u);
  EXPECT_EQ(a.snapshot().scte35.size(), 2u);
}

TEST(Scte35, Names) {
  EXPECT_EQ(scte35CommandName(0x05), "splice_insert");
  EXPECT_EQ(scte35CommandName(0x06), "time_signal");
  EXPECT_FALSE(scte35SegmentationTypeName(0x34).empty());
  EXPECT_FALSE(scte35UpidTypeName(0x08).empty());
}
