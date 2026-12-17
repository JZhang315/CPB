#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/ts/Pes.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

TEST(PesHeader, PtsDts) {
  Bytes pes = makePes(0xE0, 0x1FFFFFFFFLL, 123456789, {0xAA, 0xBB});
  PesHeader h;
  int n = parsePesHeader(pes.data(), pes.size(), &h);
  ASSERT_EQ(n, 19);
  EXPECT_EQ(h.streamId, 0xE0);
  EXPECT_TRUE(h.isVideo());
  EXPECT_TRUE(h.hasPts);
  EXPECT_TRUE(h.hasDts);
  EXPECT_EQ(h.pts, 0x1FFFFFFFFLL);
  EXPECT_EQ(h.dts, 123456789);
  EXPECT_TRUE(h.dataAlignment);
  EXPECT_EQ(h.packetLength, pes.size() - 6);
  EXPECT_EQ(h.streamIdName(), "video stream 0");
  Json j = h.toJson();
  EXPECT_EQ(j["PTS"].asInt64(), 0x1FFFFFFFFLL);
}

TEST(PesHeader, NeedMoreAndInvalid) {
  Bytes pes = makePes(0xC0, 90000, -1, {1, 2, 3});
  PesHeader h;
  EXPECT_EQ(parsePesHeader(pes.data(), 8, &h), 0);
  EXPECT_EQ(parsePesHeader(pes.data(), 12, &h), 0);
  Bytes bad = pes;
  bad[2] = 0x02;
  EXPECT_EQ(parsePesHeader(bad.data(), bad.size(), &h), -1);
  // padding stream: no optional header
  Bytes pad = {0x00, 0x00, 0x01, 0xBE, 0x00, 0x02, 0xFF, 0xFF};
  EXPECT_EQ(parsePesHeader(pad.data(), pad.size(), &h), 6);
  EXPECT_FALSE(h.hasOptionalHeader);
}

TEST(PesHeader, Mpeg1Header) {
  // stuffing, STD buffer, PTS only
  Bytes d = {0x00, 0x00, 0x01, 0xE0, 0x00, 0x0A, 0xFF, 0x60, 0x2E, 0, 0, 0, 0, 0};
  writePts(&d[9], 2, 900000);
  PesHeader h;
  int n = parseMpeg1PesHeader(d.data(), d.size(), &h);
  ASSERT_EQ(n, 14);
  EXPECT_TRUE(h.hasPStdBuffer);
  EXPECT_TRUE(h.hasPts);
  EXPECT_EQ(h.pts, 900000);
  // the MPEG-2 parser falls back to MPEG-1 syntax
  EXPECT_EQ(parsePesHeader(d.data(), d.size(), &h), 14);
}

TEST(PesReassembler, BoundedAndUnbounded) {
  Bytes payload(1000);
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = uint8_t(i);
  std::vector<PesPacket> out;
  PesReassembler r;
  r.setPid(0x100);
  r.setCallback([&](const PesPacket& p) { out.push_back(p); });
  int headers = 0;
  r.setHeaderCallback([&](const PesHeader&, int64_t, int64_t, int64_t) { ++headers; });
  uint8_t cc = 0;
  auto feedAll = [&](const std::vector<Bytes>& pkts) {
    for (auto& b : pkts) {
      TsPacket p;
      ASSERT_TRUE(parseTsPacket(b.data(), &p));
      r.feed(p, 0, 0, 0, kInvalidTimestamp);
    }
  };
  feedAll(packetizePes(0x100, makePes(0xE0, 1000, -1, payload), cc));
  ASSERT_EQ(out.size(), 1u);  // bounded: emitted as soon as complete
  EXPECT_TRUE(out[0].complete);
  EXPECT_EQ(out[0].payload, payload);
  EXPECT_EQ(out[0].pts, 1000);
  // unbounded video PES: completed by the next PUSI
  feedAll(packetizePes(0x100, makePes(0xE0, 4000, -1, payload, false), cc));
  EXPECT_EQ(out.size(), 1u);
  feedAll(packetizePes(0x100, makePes(0xE0, 7000, -1, payload, false), cc));
  ASSERT_EQ(out.size(), 2u);
  EXPECT_TRUE(out[1].complete);
  EXPECT_EQ(out[1].payload, payload);
  r.flush();
  ASSERT_EQ(out.size(), 3u);
  EXPECT_FALSE(out[2].complete);
  EXPECT_EQ(headers, 3);
}

TEST(PesReassembler, CcBreakMarksIncomplete) {
  std::vector<PesPacket> out;
  PesReassembler r;
  r.setCallback([&](const PesPacket& p) { out.push_back(p); });
  uint8_t cc = 0;
  auto pkts = packetizePes(0x100, makePes(0xC0, 1000, -1, Bytes(600, 0x55)), cc);
  ASSERT_GE(pkts.size(), 4u);
  for (size_t i = 0; i < pkts.size(); ++i) {
    if (i == 1) continue;
    TsPacket p;
    parseTsPacket(pkts[i].data(), &p);
    r.feed(p, 0, 0, 0, kInvalidTimestamp);
  }
  ASSERT_EQ(out.size(), 1u);
  EXPECT_FALSE(out[0].complete);
  // header only mode: payload not collected
  PesReassembler h;
  h.setCollectPayload(false);
  std::vector<PesPacket> o2;
  h.setCallback([&](const PesPacket& p) { o2.push_back(p); });
  for (auto& b : packetizePes(0x100, makePes(0xC0, 1000, -1, Bytes(600, 0x55)), cc)) {
    TsPacket p;
    parseTsPacket(b.data(), &p);
    h.feed(p, 0, 0, 0, kInvalidTimestamp);
  }
  ASSERT_EQ(o2.size(), 1u);
  EXPECT_TRUE(o2[0].payload.empty());
  EXPECT_TRUE(o2[0].complete);
  EXPECT_EQ(o2[0].pts, 1000);
}
