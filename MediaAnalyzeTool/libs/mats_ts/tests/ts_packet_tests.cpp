#include <gtest/gtest.h>

#include "TsTestUtil.h"
#include "mats/ts/TsPacket.h"

using namespace mats;
using namespace mats::ts;
using namespace tsutil;

namespace {
struct Sink : TsPacketSink {
  std::vector<int64_t> offsets;
  std::vector<bool> ok;
  int acquired = 0, lost = 0;
  int64_t skipped = -1;
  int size = 0;
  void onTsPacket(const uint8_t* pkt, int packetSize, const uint8_t*, int64_t off, bool syncOk) override {
    offsets.push_back(off);
    ok.push_back(syncOk);
    if (syncOk) {
      EXPECT_EQ(pkt[0], 0x47);
    }
    size = packetSize;
  }
  void onSyncAcquired(int64_t, int, int64_t s) override {
    ++acquired;
    if (skipped < 0) skipped = s;
  }
  void onSyncLost(int64_t) override { ++lost; }
};

Bytes stream(int n, int size = 188) {
  Bytes out;
  for (int i = 0; i < n; ++i) {
    PacketSpec s;
    s.pid = 0x100;
    s.cc = uint8_t(i);
    s.data = Bytes(20, uint8_t(i));
    Bytes p = makePacket(s);
    if (size == 192) out.insert(out.end(), 4, 0x00);
    append(out, p);
    if (size == 204) out.insert(out.end(), 16, 0x00);
  }
  return out;
}
}  // namespace

TEST(TsPacket, HeaderAndPcr) {
  PacketSpec s;
  s.pid = 0x1234 & 0x1FFF;
  s.pusi = true;
  s.cc = 7;
  s.scrambling = 2;
  s.pcr = 123456789012LL;
  s.discontinuity = true;
  s.randomAccess = true;
  s.data = {1, 2, 3};
  s.stuffWithAf = true;
  Bytes b = makePacket(s);
  TsPacket p;
  ASSERT_TRUE(parseTsPacket(b.data(), &p));
  EXPECT_EQ(p.pid, 0x1234 & 0x1FFF);
  EXPECT_TRUE(p.pusi);
  EXPECT_FALSE(p.tei);
  EXPECT_EQ(p.cc, 7);
  EXPECT_EQ(p.scrambling, 2);
  EXPECT_EQ(p.afc, 3);
  EXPECT_TRUE(p.hasPcr());
  EXPECT_EQ(p.af.pcr, 123456789012LL);
  EXPECT_TRUE(p.af.discontinuity);
  EXPECT_TRUE(p.af.randomAccess);
  ASSERT_EQ(p.payloadSize, 3);
  EXPECT_EQ(p.payload[0], 1);
  EXPECT_EQ(p.payload[2], 3);
}

TEST(TsPacket, AdaptationOnlyAndBadSync) {
  PacketSpec s;
  s.pid = 0x20;
  s.payload = false;
  s.pcr = 300;
  Bytes b = makePacket(s);
  TsPacket p;
  ASSERT_TRUE(parseTsPacket(b.data(), &p));
  EXPECT_FALSE(p.hasPayload());
  EXPECT_EQ(p.payloadSize, 0);
  EXPECT_EQ(p.af.pcr, 300);
  b[0] = 0x48;
  EXPECT_FALSE(parseTsPacket(b.data(), &p));
  EXPECT_FALSE(p.syncOk);
  EXPECT_EQ(p.pid, 0x20);  // header fields still filled
  b[0] = 0x47;
  b[4] = 190;  // impossible adaptation_field_length
  EXPECT_FALSE(parseTsPacket(b.data(), &p));
}

TEST(TsSync, AcquireAfterGarbageAndChunking) {
  Bytes data(77, 0x11);
  append(data, stream(20));
  TsSync sync;
  Sink sink;
  sync.setSink(&sink);
  for (size_t i = 0; i < data.size(); i += 13) sync.feed(data.data() + i, std::min<size_t>(13, data.size() - i));
  EXPECT_EQ(sink.acquired, 1);
  EXPECT_EQ(sink.skipped, 77);
  ASSERT_EQ(sink.offsets.size(), 20u);
  EXPECT_EQ(sink.offsets[0], 77);
  EXPECT_EQ(sink.offsets[1], 77 + 188);
  EXPECT_EQ(sink.size, 188);
  EXPECT_TRUE(sync.synced());
}

TEST(TsSync, DetectsPacketSizes) {
  for (int size : {188, 192, 204}) {
    Bytes data = stream(12, size);
    TsSync sync;
    Sink sink;
    sync.setSink(&sink);
    sync.feed(data.data(), data.size());
    EXPECT_EQ(sync.packetSize(), size);
    EXPECT_GE(sink.offsets.size(), 11u);
  }
}

TEST(TsSync, LossAndReacquire) {
  Bytes data = stream(30);
  data[188 * 10] = 0x00;  // single bad sync byte: Sync_byte_error, no loss
  data[188 * 20] = 0x00;  // two consecutive: loss
  data[188 * 21] = 0x00;
  TsSync sync;
  Sink sink;
  sync.setSink(&sink);
  sync.feed(data.data(), data.size());
  EXPECT_EQ(sink.lost, 1);
  EXPECT_EQ(sink.acquired, 2);
  EXPECT_EQ(sync.syncLossCount(), 1);
  EXPECT_GE(sync.syncByteErrors(), 2);
  size_t bad = 0;
  for (bool b : sink.ok) bad += b ? 0 : 1;
  EXPECT_EQ(bad, 2u);
  EXPECT_EQ(sink.offsets.back(), 188 * 29);
}

TEST(TsSync, ForcedSize) {
  Bytes data = stream(10);
  TsSync::Options o;
  o.forcedPacketSize = 188;
  TsSync sync(o);
  Sink sink;
  sync.setSink(&sink);
  sync.feed(data.data(), data.size());
  EXPECT_EQ(sink.offsets.size(), 10u);
  sync.reset();
  EXPECT_FALSE(sync.synced());
  EXPECT_EQ(sync.bytesIn(), 0);
}
