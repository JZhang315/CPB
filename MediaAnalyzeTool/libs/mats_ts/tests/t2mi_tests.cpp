#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/core/Event.h"
#include "mats/ts/T2mi.h"
#include "mats/ts/TsAnalyzer.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {

Bytes t2miPacket(uint8_t type, uint8_t count, const Bytes& payload, uint8_t superframe = 0) {
  Bytes p = {type, count, uint8_t(superframe << 4), 0x00, 0, 0};
  wr16(&p[4], uint16_t(payload.size() * 8));
  p.insert(p.end(), payload.begin(), payload.end());
  uint32_t crc = crc32Mpeg2(p.data(), p.size());
  p.resize(p.size() + 4);
  wr32(&p[p.size() - 4], crc);
  return p;
}

// BB frame payload (normal mode, TS input, no ISSY/NPD) carrying `df` with SYNCD `syncdBytes`.
Bytes bbFrame(uint8_t frameIdx, uint8_t plp, const Bytes& df, int syncdBytes) {
  Bytes p = {frameIdx, plp, 0x80};
  uint8_t h[10] = {0xF0, 0x00, 0, 0, 0, 0, 0x47, 0, 0, 0};
  wr16(h + 2, 188 * 8);
  wr16(h + 4, uint16_t(df.size() * 8));
  wr16(h + 7, syncdBytes < 0 ? uint16_t(0xFFFF) : uint16_t(syncdBytes * 8));
  h[9] = crc8Dvb(h, 9);
  p.insert(p.end(), h, h + 10);
  p.insert(p.end(), df.begin(), df.end());
  return p;
}

// TS packets whose sync byte is replaced (T2 mode adaptation replaces it by a CRC-8 of the previous UP).
Bytes asUserPackets(const Bytes& ts) {
  Bytes up = ts;
  for (size_t i = 0; i < up.size(); i += 188) up[i] = 0x5A;
  return up;
}

// Packs a sequence of units (T2-MI packets) into TS packets using a pointer_field when a unit starts.
std::vector<Bytes> packetizeUnits(uint16_t pid, const std::vector<Bytes>& units, uint8_t& cc) {
  Bytes stream;
  std::vector<size_t> starts;
  for (auto& u : units) {
    starts.push_back(stream.size());
    stream.insert(stream.end(), u.begin(), u.end());
  }
  std::vector<Bytes> out;
  size_t pos = 0, si = 0;
  while (pos < stream.size()) {
    PacketSpec s;
    s.pid = pid;
    s.cc = cc;
    cc = uint8_t((cc + 1) & 0x0F);
    // does a unit start within the next 183 bytes?
    while (si < starts.size() && starts[si] < pos) ++si;
    size_t room = 184;
    if (si < starts.size() && starts[si] < pos + 183) {
      s.pusi = true;
      s.data.push_back(uint8_t(starts[si] - pos));
      room = 183;
    }
    size_t take = std::min(room, stream.size() - pos);
    s.data.insert(s.data.end(), stream.begin() + std::ptrdiff_t(pos), stream.begin() + std::ptrdiff_t(pos + take));
    pos += take;
    out.push_back(makePacket(s));
  }
  return out;
}

}  // namespace

TEST(T2mi, HeaderAndBbHeader) {
  Bytes pkt = t2miPacket(0x00, 5, Bytes(20, 0x11), 3);
  T2miPacketHeader h;
  ASSERT_TRUE(parseT2miHeader(pkt.data(), pkt.size(), &h));
  EXPECT_EQ(h.packetType, 0);
  EXPECT_EQ(h.packetCount, 5);
  EXPECT_EQ(h.superframeIdx, 3);
  EXPECT_EQ(h.payloadBytes, 20u);
  EXPECT_EQ(h.totalBytes, 30u);
  EXPECT_TRUE(h.crcValid);
  pkt[8] ^= 1;
  ASSERT_TRUE(parseT2miHeader(pkt.data(), pkt.size(), &h));
  EXPECT_FALSE(h.crcValid);
  Bytes bb = bbFrame(1, 0, Bytes(188, 0), 0);
  BbHeader b;
  ASSERT_TRUE(parseBbHeader(bb.data() + 3, 10, &b));
  EXPECT_EQ(b.tsGs, 3);
  EXPECT_TRUE(b.sis);
  EXPECT_TRUE(b.ccm);
  EXPECT_EQ(b.upl, 1504);
  EXPECT_EQ(b.dfl, 1504);
  EXPECT_TRUE(b.crc8Valid);
}

TEST(T2mi, TsExtractionAcrossBbFrames) {
  // three inner TS packets: two complete in frame 1 plus 100 bytes of the third, rest in frame 2
  Bytes inner;
  for (int i = 0; i < 4; ++i) {
    PacketSpec s;
    s.pid = uint16_t(0x200 + i);
    s.cc = uint8_t(i);
    s.data = Bytes(50, uint8_t(i));
    append(inner, makePacket(s));
  }
  Bytes ups = asUserPackets(inner);
  Bytes df1(ups.begin(), ups.begin() + 188 * 2 + 100);
  Bytes df2(ups.begin() + 188 * 2 + 100, ups.end());
  T2miParser parser;
  Bytes out;
  int errors = 0;
  T2miParser::Callbacks cb;
  cb.onTsOutput = [&](uint8_t plp, const uint8_t* d, size_t n) {
    EXPECT_EQ(plp, 0);
    out.insert(out.end(), d, d + n);
  };
  cb.onError = [&](const std::string&, const std::string&, Json) { ++errors; };
  parser.setCallbacks(cb);
  parser.feedT2miPacket(t2miPacket(0x00, 0, bbFrame(0, 0, df1, 0)).data(), t2miPacket(0x00, 0, bbFrame(0, 0, df1, 0)).size());
  Bytes p2 = t2miPacket(0x00, 1, bbFrame(1, 0, df2, 88));
  parser.feedT2miPacket(p2.data(), p2.size());
  EXPECT_EQ(errors, 0);
  EXPECT_EQ(out, inner);
  const T2miInfo& info = parser.info();
  EXPECT_TRUE(info.detected);
  EXPECT_EQ(info.packets, 2u);
  ASSERT_EQ(info.plps.size(), 1u);
  EXPECT_EQ(info.plps[0].tsPacketsOut, 4u);
  EXPECT_EQ(info.plps[0].bbFrames, 2u);
  EXPECT_EQ(info.extractedPlp, 0);
  // packet_count discontinuity is reported
  Bytes p4 = t2miPacket(0x00, 9, bbFrame(2, 0, Bytes(), -1));
  parser.feedT2miPacket(p4.data(), p4.size());
  EXPECT_EQ(parser.info().packetCountErrors, 1u);
  EXPECT_EQ(errors, 1);
}

TEST(T2mi, Timestamp) {
  Bytes pl(12, 0);
  pl[1] = 0x04;  // bandwidth code 4 (8 MHz)
  const uint64_t secs = 600000000ull;
  for (int i = 0; i < 5; ++i) pl[2 + i] = uint8_t(secs >> (8 * (4 - i)));
  // subseconds = 0, utco = 37 in the last 13 bits
  pl[10] = uint8_t(37 >> 8);
  pl[11] = uint8_t(37 & 0xFF);
  T2miTimestamp t;
  ASSERT_TRUE(parseT2miTimestamp(pl.data(), pl.size(), &t));
  EXPECT_EQ(t.bandwidth, 4);
  EXPECT_EQ(t.secondsSince2000, secs);
  EXPECT_EQ(t.utco, 37);
  EXPECT_EQ(t.unixSeconds, 946684800LL + int64_t(secs) - 37);
  EXPECT_EQ(t.utc.substr(0, 10), "2019-01-05");
}

TEST(T2mi, AnalyzerExtractsInnerTs) {
  SynthStream inner;
  Bytes innerTs = inner.build(0.6);
  Bytes ups = asUserPackets(innerTs);
  std::vector<Bytes> units;
  uint8_t count = 0, frame = 0;
  for (size_t pos = 0; pos < ups.size(); pos += 188 * 20) {
    size_t n = std::min<size_t>(188 * 20, ups.size() - pos);
    Bytes df(ups.begin() + std::ptrdiff_t(pos), ups.begin() + std::ptrdiff_t(pos + n));
    units.push_back(t2miPacket(0x00, count++, bbFrame(frame++, 0, df, 0)));
  }
  Bytes outer;
  uint8_t ccPat = 0, ccPmt = 0, ccT2 = 0;
  Bytes t2d = {0x7F, 0x04, 0x11, 0x00, 0x00, 0x00};
  append(outer, packetizeSection(0, makePat(9, 0, {{1, 0x100}}), ccPat));
  append(outer, packetizeSection(0x100, makePmt(1, 0, 0x1FFF, {{0x06, 0x40, t2d}}), ccPmt));
  append(outer, packetizeUnits(0x40, units, ccT2));
  TsAnalyzer a;
  size_t innerBytes = 0;
  a.setT2miTsCallback([&](const uint8_t*, size_t n) { innerBytes += n; });
  a.feed(outer.data(), outer.size(), 0);
  a.flush();
  TsSnapshot s = a.snapshot();
  EXPECT_EQ(s.t2mi.pid, 0x40);
  EXPECT_TRUE(s.t2mi.detected);
  EXPECT_EQ(s.t2mi.crcErrors, 0u);
  ASSERT_EQ(s.t2mi.plps.size(), 1u);
  // the last T2-MI packet is complete once the next one starts or the stream ends; most packets must be out
  EXPECT_GE(innerBytes, innerTs.size() - 188 * 20);
  ASSERT_TRUE(s.t2miInner != nullptr);
  ASSERT_NE(a.innerT2miAnalyzer(), nullptr);
  EXPECT_EQ(s.t2miInner->services.size(), 1u);
  EXPECT_EQ(s.t2miInner->transportStreamId, 1);
  EXPECT_EQ(s.t2miInner->ccErrors, 0u);
  const PidInfo* pi = s.findPid(0x40);
  ASSERT_NE(pi, nullptr);
  EXPECT_EQ(pi->kind, PidKind::T2MI);
  EXPECT_NE(s.toJson().dump().find("t2mi_inner"), std::string::npos);
}
