#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "TestUtil.h"
#include "mats/core/Bytes.h"
#include "mats/st2110/PcapIo.h"
#include "mats/st2110/Rtp.h"

using namespace mats;
using namespace mats::st2110;

namespace {

void put32le(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i)));
}
void put16le(std::vector<uint8_t>& v, uint16_t x) {
  v.push_back(uint8_t(x));
  v.push_back(uint8_t(x >> 8));
}
void pad4(std::vector<uint8_t>& v) {
  while (v.size() % 4) v.push_back(0);
}

// Minimal pcapng block writers (little endian).
void block(std::vector<uint8_t>& file, uint32_t type, const std::vector<uint8_t>& body) {
  std::vector<uint8_t> b = body;
  pad4(b);
  uint32_t len = uint32_t(12 + b.size());
  put32le(file, type);
  put32le(file, len);
  file.insert(file.end(), b.begin(), b.end());
  put32le(file, len);
}

std::vector<uint8_t> shb() {
  std::vector<uint8_t> b;
  put32le(b, 0x1A2B3C4D);
  put16le(b, 1);
  put16le(b, 0);
  for (int i = 0; i < 8; ++i) b.push_back(0xFF);  // section length unknown
  return b;
}

std::vector<uint8_t> idb(uint16_t linkType, int tsresol) {
  std::vector<uint8_t> b;
  put16le(b, linkType);
  put16le(b, 0);
  put32le(b, 65535);
  if (tsresol >= 0) {
    put16le(b, 9);
    put16le(b, 1);
    b.push_back(uint8_t(tsresol));
    pad4(b);
  }
  put16le(b, 0);
  put16le(b, 0);
  return b;
}

std::vector<uint8_t> epb(uint32_t ifId, uint64_t ticks, const std::vector<uint8_t>& frame) {
  std::vector<uint8_t> b;
  put32le(b, ifId);
  put32le(b, uint32_t(ticks >> 32));
  put32le(b, uint32_t(ticks));
  put32le(b, uint32_t(frame.size()));
  put32le(b, uint32_t(frame.size()));
  b.insert(b.end(), frame.begin(), frame.end());
  pad4(b);
  return b;
}

}  // namespace

TEST(St2110Io, PcapWriteReadRoundTrip) {
  std::string path = st2110test::tempPath("rt.pcap");
  PcapWriter w;
  ASSERT_TRUE(w.open(path, true).ok());
  Endpoint src(0x0A000001u, 5000), dst(0xEF010101u, 5004);
  std::vector<uint8_t> payload(100);
  for (size_t i = 0; i < payload.size(); ++i) payload[i] = uint8_t(i);
  int64_t t0 = 1700000000123456789LL;
  ASSERT_TRUE(w.writeUdp(t0, src, dst, payload.data(), payload.size()).ok());
  ASSERT_TRUE(w.writeUdp(t0 + 7, src, dst, payload.data(), 10, 42).ok());  // VLAN 42
  w.close();

  PcapReader r;
  ASSERT_TRUE(r.open(path).ok());
  EXPECT_FALSE(r.isPcapng());
  PacketView v;
  ASSERT_TRUE(r.next(&v));
  EXPECT_EQ(v.timestampNs, t0);
  EXPECT_EQ(v.tsSource, TimestampSource::PcapNano);
  EXPECT_EQ(v.src, src);
  EXPECT_EQ(v.dst, dst);
  ASSERT_EQ(v.payloadSize, payload.size());
  EXPECT_EQ(0, std::memcmp(v.payload, payload.data(), payload.size()));
  EXPECT_EQ(v.wireLength, uint32_t(14 + 20 + 8 + 100));
  EXPECT_EQ(v.vlanId, -1);
  ASSERT_TRUE(r.next(&v));
  EXPECT_EQ(v.timestampNs, t0 + 7);
  EXPECT_EQ(v.vlanId, 42);
  EXPECT_EQ(v.payloadSize, 10u);
  EXPECT_FALSE(r.next(&v));
  EXPECT_TRUE(r.status().ok());
  EXPECT_EQ(r.stats().udpPackets, 2u);
  r.close();

  // microsecond variant
  ASSERT_TRUE(w.open(path, false).ok());
  ASSERT_TRUE(w.writeUdp(t0, src, dst, payload.data(), 20).ok());
  w.close();
  ASSERT_TRUE(r.open(path).ok());
  ASSERT_TRUE(r.next(&v));
  EXPECT_EQ(v.timestampNs, t0 / 1000 * 1000);
  EXPECT_EQ(v.tsSource, TimestampSource::PcapMicro);
  r.close();
  std::remove(path.c_str());
}

TEST(St2110Io, PcapngParsing) {
  Endpoint src(0xC0A80001u, 1234), dst(0xEF000001u, 5004);
  std::vector<uint8_t> payload = {1, 2, 3, 4, 5, 6, 7, 8};
  std::vector<uint8_t> f1 = buildUdpFrame(src, dst, payload.data(), payload.size());
  std::vector<uint8_t> fVlan = buildUdpFrame(src, dst, payload.data(), payload.size(), 100);
  // IPv6 frame (ethertype 0x86DD)
  std::vector<uint8_t> f6(14 + 48, 0);
  f6[12] = 0x86;
  f6[13] = 0xDD;
  f6[14] = 0x60;
  // IPv4 fragment (MF set)
  std::vector<uint8_t> frag = f1;
  frag[14 + 6] = 0x20;
  // TCP (protocol 6)
  std::vector<uint8_t> tcp = f1;
  tcp[14 + 9] = 6;

  std::vector<uint8_t> file;
  block(file, 0x0A0D0D0A, shb());
  block(file, 1, idb(1, 9));   // interface 0: Ethernet, ns resolution
  block(file, 1, idb(1, -1));  // interface 1: Ethernet, default microseconds
  uint64_t tns = 1700000000ULL * 1000000000ULL + 987654321ULL;
  block(file, 6, epb(0, tns, f1));
  block(file, 6, epb(0, tns + 1, f6));
  block(file, 6, epb(0, tns + 2, frag));
  block(file, 6, epb(0, tns + 3, tcp));
  block(file, 6, epb(1, 1700000001ULL * 1000000ULL + 5ULL, fVlan));
  std::vector<uint8_t> nrb;  // name resolution block (ignored)
  put16le(nrb, 0);
  put16le(nrb, 0);
  block(file, 4, nrb);

  std::string path = st2110test::tempPath("t.pcapng");
  FILE* fp = std::fopen(path.c_str(), "wb");
  ASSERT_NE(fp, nullptr);
  std::fwrite(file.data(), 1, file.size(), fp);
  std::fclose(fp);

  PcapReader r;
  ASSERT_TRUE(r.open(path).ok());
  EXPECT_TRUE(r.isPcapng());
  PacketView v;
  ASSERT_TRUE(r.next(&v));
  EXPECT_EQ(v.timestampNs, int64_t(tns));
  EXPECT_EQ(v.tsSource, TimestampSource::PcapNano);
  EXPECT_EQ(v.dst, dst);
  EXPECT_EQ(v.payloadSize, payload.size());
  ASSERT_TRUE(r.next(&v));
  EXPECT_EQ(v.timestampNs, 1700000001LL * 1000000000LL + 5000);
  EXPECT_EQ(v.tsSource, TimestampSource::PcapMicro);
  EXPECT_EQ(v.vlanId, 100);
  EXPECT_EQ(v.inputId, 1);
  EXPECT_FALSE(r.next(&v));
  EXPECT_TRUE(r.status().ok()) << r.status().message();
  EXPECT_EQ(r.stats().ipv6Skipped, 1u);
  EXPECT_EQ(r.stats().fragmentsSkipped, 1u);
  EXPECT_EQ(r.stats().nonUdp, 1u);
  EXPECT_EQ(r.stats().udpPackets, 2u);
  r.close();
  std::remove(path.c_str());
}

TEST(St2110Io, RtpHeaderAndSequenceTracker) {
  uint8_t p[20] = {0};
  writeRtpHeader(p, true, 96, 0xFFFF, 0x12345678, 0xCAFEBABE);
  RtpHeader h;
  ASSERT_TRUE(parseRtp(p, sizeof(p), &h));
  EXPECT_TRUE(h.marker);
  EXPECT_EQ(h.payloadType, 96);
  EXPECT_EQ(h.sequence, 0xFFFF);
  EXPECT_EQ(h.timestamp, 0x12345678u);
  EXPECT_EQ(h.ssrc, 0xCAFEBABEu);
  EXPECT_EQ(h.headerSize, 12u);
  EXPECT_EQ(h.payloadSize, 8u);

  SequenceTracker t(16);
  // 65530..65535, 0..9 with: 2 dropped (65534, 3), duplicate of 1, 6 and 7 swapped
  std::vector<uint32_t> seq = {65530, 65531, 65532, 65533, 65535, 0, 1, 1, 2, 4, 5, 7, 6, 8, 9};
  for (uint32_t s : seq) t.add(s);
  EXPECT_EQ(t.counters().lost, 2u);
  EXPECT_EQ(t.counters().duplicates, 1u);
  EXPECT_EQ(t.counters().reordered, 1u);
  EXPECT_EQ(t.counters().received, seq.size());
  EXPECT_EQ(t.counters().highestExtended, 65536 + 9);
}

TEST(St2110Io, RtcpParse) {
  uint8_t sr[28] = {0x80, 200, 0, 6};
  wr32(sr + 4, 0x11223344);
  wr64(sr + 8, 0x0102030405060708ULL);
  wr32(sr + 16, 777);
  EXPECT_TRUE(looksLikeRtcp(sr, sizeof(sr)));
  RtcpInfo info;
  ASSERT_TRUE(parseRtcp(sr, sizeof(sr), &info));
  EXPECT_EQ(info.senderReports, 1u);
  EXPECT_EQ(info.lastSsrc, 0x11223344u);
  EXPECT_EQ(info.lastRtpTimestamp, 777u);
}
