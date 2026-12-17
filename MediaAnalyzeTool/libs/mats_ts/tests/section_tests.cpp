#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/ts/Section.h"
#include "mats/ts/Tables.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {
struct Collector {
  std::vector<Section> sections;
  SectionReassembler r;
  explicit Collector(uint16_t pid) {
    r.setPid(pid);
    r.setCallback([this](const Section& s) { sections.push_back(s); });
  }
  void feed(const Bytes& pkt) {
    TsPacket p;
    ASSERT_TRUE(parseTsPacket(pkt.data(), &p));
    r.feed(p, 0, 0, 0);
  }
  void feed(const std::vector<Bytes>& pkts) {
    for (auto& p : pkts) feed(p);
  }
};
}  // namespace

TEST(Section, SinglePacketPat) {
  Collector c(0);
  uint8_t cc = 0;
  c.feed(packetizeSection(0, makePat(0x1234, 5, {{1, 0x100}, {2, 0x200}, {0, 0x10}}), cc));
  ASSERT_EQ(c.sections.size(), 1u);
  const Section& s = c.sections[0];
  EXPECT_EQ(s.tableId, 0);
  EXPECT_TRUE(s.syntaxIndicator);
  EXPECT_TRUE(s.crcValid);
  EXPECT_EQ(s.tableIdExtension, 0x1234);
  EXPECT_EQ(s.version, 5);
  PatTable pat;
  ASSERT_TRUE(parsePat(s, &pat));
  EXPECT_EQ(pat.transportStreamId, 0x1234);
  ASSERT_EQ(pat.programs.size(), 3u);
  EXPECT_EQ(pat.programs[1].pid, 0x200);
  EXPECT_EQ(pat.networkPid(), 0x10);
}

TEST(Section, MultiPacketSection) {
  Bytes body;
  for (int i = 0; i < 100; ++i) {
    body.push_back(uint8_t(0));
    body.push_back(uint8_t(i + 1));
    body.push_back(0xE1);
    body.push_back(uint8_t(i));
  }
  Bytes sec = makeSection(0x00, 1, 0, 0, 0, body);
  ASSERT_GT(sec.size(), 184u * 2);
  Collector c(0);
  uint8_t cc = 0;
  auto pkts = packetizeSection(0, sec, cc);
  EXPECT_EQ(pkts.size(), 3u);
  c.feed(pkts);
  ASSERT_EQ(c.sections.size(), 1u);
  EXPECT_EQ(c.sections[0].raw, sec);
  EXPECT_TRUE(c.sections[0].crcValid);
}

TEST(Section, TwoSectionsInOnePacketAndPointerField) {
  Bytes a = makeSection(0x42, 1, 0, 0, 0, Bytes(10, 0x01));
  Bytes b = makeSection(0x46, 2, 0, 0, 0, Bytes(10, 0x02));
  // packet 1: tail of nothing, pointer 0, section a + b, stuffing
  PacketSpec s;
  s.pid = 0x11;
  s.pusi = true;
  s.data.push_back(0);
  s.data.insert(s.data.end(), a.begin(), a.end());
  s.data.insert(s.data.end(), b.begin(), b.end());
  Collector c(0x11);
  c.feed(makePacket(s));
  ASSERT_EQ(c.sections.size(), 2u);
  EXPECT_EQ(c.sections[0].tableId, 0x42);
  EXPECT_EQ(c.sections[1].tableId, 0x46);
  // pointer_field != 0: a section spanning into the next packet followed by a new one
  Bytes big = makeSection(0x42, 3, 1, 0, 0, Bytes(200, 0x03));
  PacketSpec p1;
  p1.pid = 0x11;
  p1.pusi = true;
  p1.cc = 1;
  p1.data.push_back(0);
  p1.data.insert(p1.data.end(), big.begin(), big.begin() + 183);
  PacketSpec p2;
  p2.pid = 0x11;
  p2.pusi = true;
  p2.cc = 2;
  size_t rest = big.size() - 183;
  p2.data.push_back(uint8_t(rest));
  p2.data.insert(p2.data.end(), big.begin() + 183, big.end());
  p2.data.insert(p2.data.end(), a.begin(), a.end());
  c.feed(makePacket(p1));
  c.feed(makePacket(p2));
  ASSERT_EQ(c.sections.size(), 4u);
  EXPECT_EQ(c.sections[2].raw, big);
  EXPECT_EQ(c.sections[3].raw, a);
}

TEST(Section, CrcErrorAndCcBreak) {
  Bytes sec = makeSection(0x02, 1, 0, 0, 0, Bytes(20, 0x05));
  sec[10] ^= 0xFF;
  Collector c(0x100);
  uint8_t cc = 0;
  c.feed(packetizeSection(0x100, sec, cc));
  ASSERT_EQ(c.sections.size(), 1u);
  EXPECT_FALSE(c.sections[0].crcValid);
  EXPECT_EQ(c.r.crcErrorCount(), 1u);
  // CC break inside a multi packet section discards it
  Bytes big = makeSection(0x02, 1, 0, 0, 0, Bytes(400, 0x05));
  auto pkts = packetizeSection(0x100, big, cc);
  ASSERT_EQ(pkts.size(), 3u);
  c.feed(pkts[0]);
  c.feed(pkts[2]);  // packet 1 lost
  EXPECT_EQ(c.sections.size(), 1u);
  EXPECT_GE(c.r.discardedCount(), 1u);
}

TEST(Section, ShortSectionAndJson) {
  // TDT: short section, 5 byte UTC
  Bytes tdt = {0x70, 0x70, 0x05, 0xC0, 0x79, 0x12, 0x45, 0x00};  // 1993-10-13 12:45:00 (EN 300 468 example)
  PacketSpec s;
  s.pid = 0x14;
  s.pusi = true;
  s.data.push_back(0);
  s.data.insert(s.data.end(), tdt.begin(), tdt.end());
  Collector c(0x14);
  c.feed(makePacket(s));
  ASSERT_EQ(c.sections.size(), 1u);
  EXPECT_FALSE(c.sections[0].syntaxIndicator);
  EXPECT_TRUE(c.sections[0].crcValid);
  TdtTable t;
  ASSERT_TRUE(parseTdt(c.sections[0], &t));
  EXPECT_EQ(t.utc, "1993-10-13 12:45:00");
  Json j = sectionToJson(c.sections[0]);
  EXPECT_NE(j.dump().find("1993-10-13"), std::string::npos);
}

TEST(Section, PmtParse) {
  Bytes lang = {0x0A, 0x04, 'e', 'n', 'g', 0x00};
  Bytes ac3 = {0x6A, 0x01, 0x00};
  Bytes pmt = makePmt(7, 2, 0x101, {{0x1B, 0x101, {}}, {0x06, 0x102, [&] {
                                                          Bytes d = ac3;
                                                          d.insert(d.end(), lang.begin(), lang.end());
                                                          return d;
                                                        }()}});
  Collector c(0x100);
  uint8_t cc = 0;
  c.feed(packetizeSection(0x100, pmt, cc));
  ASSERT_EQ(c.sections.size(), 1u);
  PmtTable t;
  ASSERT_TRUE(parsePmt(c.sections[0], &t));
  EXPECT_EQ(t.programNumber, 7);
  EXPECT_EQ(t.version, 2);
  EXPECT_EQ(t.pcrPid, 0x101);
  ASSERT_EQ(t.streams.size(), 2u);
  EXPECT_EQ(t.streams[0].classification.codec, "h264");
  EXPECT_EQ(t.streams[1].classification.codec, "ac3");
  EXPECT_EQ(t.streams[1].classification.kind, PidKind::Audio);
  EXPECT_EQ(t.streams[1].classification.language, "eng");
  Json j = sectionToJson(c.sections[0]);
  EXPECT_NE(j.dump().find("AC-3"), std::string::npos);
}
