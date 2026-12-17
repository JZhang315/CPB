#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/core/Event.h"
#include "mats/ts/Ps.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {
Bytes packHeader(int64_t scrBase, int ext, uint32_t muxRate50) {
  Bytes d(14);
  d[0] = 0;
  d[1] = 0;
  d[2] = 1;
  d[3] = 0xBA;
  d[4] = uint8_t(0x40 | (((scrBase >> 30) & 7) << 3) | 0x04 | ((scrBase >> 28) & 3));
  d[5] = uint8_t(scrBase >> 20);
  d[6] = uint8_t((((scrBase >> 15) & 0x1F) << 3) | 0x04 | ((scrBase >> 13) & 3));
  d[7] = uint8_t(scrBase >> 5);
  d[8] = uint8_t(((scrBase & 0x1F) << 3) | 0x04 | ((ext >> 7) & 3));
  d[9] = uint8_t(((ext & 0x7F) << 1) | 1);
  d[10] = uint8_t(muxRate50 >> 14);
  d[11] = uint8_t(muxRate50 >> 6);
  d[12] = uint8_t(((muxRate50 & 0x3F) << 2) | 3);
  d[13] = 0xF8;
  return d;
}

Bytes systemHeader() {
  Bytes d = {0x00, 0x00, 0x01, 0xBB, 0x00, 0x0C, 0x80, 0x1F, 0xFF, 0x04, 0xE1, 0xFF, 0xE0, 0xE0, 0xE8, 0xC0, 0xC0, 0x20};
  return d;
}

Bytes psStream(int packs) {
  Bytes out;
  for (int i = 0; i < packs; ++i) {
    int64_t scr = 90000 + int64_t(i) * 3600;  // 40 ms
    append(out, packHeader(scr, 0, 25000));
    if (i == 0) append(out, systemHeader());
    Bytes es = {0x00, 0x00, 0x01, 0xB3, 0x16, 0x00, 0xF0, 0x15};
    es.resize(500, 0x00);
    append(out, makePes(0xE0, scr + 18000, -1, es));
    Bytes au = {0xFF, 0xFD, 0x84, 0x00};
    au.resize(200, 0x55);
    append(out, makePes(0xC0, scr + 18000, -1, au));
  }
  out.insert(out.end(), {0x00, 0x00, 0x01, 0xB9});
  return out;
}
}  // namespace

TEST(Ps, PackHeaderParse) {
  Bytes d = packHeader(0x123456789LL & ((1LL << 33) - 1), 123, 25000);
  PsPackHeader h;
  ASSERT_EQ(parsePsPackHeader(d.data(), d.size(), &h), 14);
  EXPECT_FALSE(h.mpeg1);
  EXPECT_EQ(h.scr, (0x123456789LL & ((1LL << 33) - 1)) * 300 + 123);
  EXPECT_EQ(h.muxRateBps, 25000u * 400u);
  EXPECT_EQ(parsePsPackHeader(d.data(), 10, &h), 0);
  d[3] = 0xBB;
  EXPECT_EQ(parsePsPackHeader(d.data(), d.size(), &h), -1);
  // MPEG-1 pack: SCR 90000, mux rate 1000
  Bytes m1 = {0x00, 0x00, 0x01, 0xBA, 0x21, 0x00, 0x05, 0xBF, 0x21, 0x80, 0x07, 0xD1};
  ASSERT_EQ(parsePsPackHeader(m1.data(), m1.size(), &h), 12);
  EXPECT_TRUE(h.mpeg1);
  EXPECT_EQ(h.scr, 90000LL * 300);
  EXPECT_EQ(h.muxRateBps, 1000u * 400u);
}

TEST(Ps, SystemHeaderParse) {
  Bytes d = systemHeader();
  PsSystemHeader h;
  ASSERT_EQ(parsePsSystemHeader(d.data(), d.size(), &h), int(d.size()));
  EXPECT_EQ(h.audioBound, 1);
  EXPECT_EQ(h.videoBound, 1);
  ASSERT_EQ(h.streams.size(), 2u);
  EXPECT_EQ(h.streams[0].streamId, 0xE0);
  EXPECT_TRUE(h.streams[0].bufferBoundScale);
  EXPECT_EQ(h.streams[0].bufferSizeBytes(), 232u * 1024u);
  EXPECT_EQ(h.streams[1].streamId, 0xC0);
  EXPECT_EQ(h.streams[1].bufferSizeBytes(), 32u * 128u);
}

TEST(Ps, ProgramStreamMap) {
  Bytes d = {0x00, 0x00, 0x01, 0xBC, 0x00, 0x00, 0x80, 0x01, 0x00, 0x00, 0x00, 0x08, 0x02, 0xE0, 0x00, 0x00, 0x0F, 0xC0, 0x00, 0x00};
  wr16(&d[4], uint16_t(d.size() - 6 + 4));
  uint32_t crc = crc32Mpeg2(d.data(), d.size());
  d.resize(d.size() + 4);
  wr32(&d[d.size() - 4], crc);
  PsProgramStreamMap m;
  ASSERT_TRUE(parsePsProgramStreamMap(d.data(), d.size(), &m));
  EXPECT_TRUE(m.crcValid);
  EXPECT_TRUE(m.currentNext);
  ASSERT_EQ(m.streams.size(), 2u);
  EXPECT_EQ(m.streams[0].classification.codec, "mpeg2video");
  EXPECT_EQ(m.streams[1].classification.codec, "aac");
}

TEST(Ps, AnalyzerSynthetic) {
  Bytes data(50, 0x77);  // leading garbage
  append(data, psStream(26));
  PsAnalyzer::Options o;
  PsAnalyzer a(o);
  EventRecorder rec;
  a.setEventSink(&rec);
  int pes = 0;
  a.setPesCallback([&](const PesPacket& p) {
    ++pes;
    EXPECT_FALSE(p.payload.empty());
  });
  for (size_t i = 0; i < data.size(); i += 333) a.feed(data.data() + i, std::min<size_t>(333, data.size() - i));
  a.flush();
  PsSnapshot s = a.snapshot();
  EXPECT_EQ(s.packs, 26u);
  EXPECT_EQ(s.pesPackets, 52u);
  EXPECT_EQ(pes, 52);
  EXPECT_TRUE(s.hasSystemHeader);
  EXPECT_TRUE(s.endCodeSeen);
  EXPECT_EQ(s.skippedBytes, 50u);
  EXPECT_EQ(s.scrDiscontinuities, 0u);
  EXPECT_EQ(s.durationNs, 25 * 40 * 1000000LL);
  ASSERT_EQ(s.streams.size(), 2u);
  const PsStreamInfo* v = s.findStream(0xE0);
  const PsStreamInfo* au = s.findStream(0xC0);
  ASSERT_TRUE(v && au);
  EXPECT_EQ(v->kind, PidKind::Video);
  EXPECT_EQ(v->codec, "mpeg2video");
  EXPECT_EQ(au->kind, PidKind::Audio);
  EXPECT_EQ(v->packets, 26u);
  EXPECT_EQ(v->ptsCount, 26u);
  EXPECT_GT(s.measuredBitrateBps, 0.0);
  EXPECT_EQ(rec.countByCode("ps_sync_lost"), 1u);
  EXPECT_NE(s.toJson().dump().find("system_header"), std::string::npos);
}

TEST(Ps, ScrDiscontinuity) {
  Bytes data = psStream(3);
  append(data, packHeader(10, 0, 25000));  // SCR jumps back
  PsAnalyzer a;
  EventRecorder rec;
  a.setEventSink(&rec);
  a.feed(data.data(), data.size());
  a.flush();
  EXPECT_EQ(a.snapshot().scrDiscontinuities, 1u);
  EXPECT_EQ(rec.countByCode("scr_discontinuity"), 1u);
}

TEST(Ps, TestDataFile) {
  const std::string path = testdata("ps_mpeg2.mpg");
  if (!fileExists(path)) GTEST_SKIP() << "missing " << path;
  PsSnapshot s;
  uint64_t lastDone = 0;
  ASSERT_TRUE(analyzePsFile(path, PsAnalyzer::Options(), &s, nullptr, [&](uint64_t done, uint64_t total) {
                EXPECT_LE(done, total);
                lastDone = done;
                return true;
              }).ok());
  EXPECT_EQ(lastDone, fileSize(path));
  EXPECT_GT(s.packs, 10u);
  EXPECT_GT(s.pesPackets, 10u);
  EXPECT_EQ(s.scrDiscontinuities, 0u);
  EXPECT_GT(s.durationNs, 500000000LL);
  bool video = false, audio = false;
  for (auto& st : s.streams) {
    if (st.kind == PidKind::Video) {
      video = true;
      EXPECT_EQ(st.codec, "mpeg2video");
    }
    if (st.kind == PidKind::Audio) audio = true;
  }
  EXPECT_TRUE(video);
  EXPECT_TRUE(audio);
  EXPECT_GT(s.measuredBitrateBps, 10000.0);
}
