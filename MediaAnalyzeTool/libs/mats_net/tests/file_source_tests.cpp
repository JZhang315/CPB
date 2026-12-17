#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <vector>

#include "mats/core/FileUtil.h"
#include "mats/core/Time.h"
#include "mats/net/FileSource.h"

using namespace mats::net;

namespace {
const char* kTs = MATS_TESTDATA_DIR "/ts_multi.ts";
const char* kWav = MATS_TESTDATA_DIR "/audio_clipping.wav";

std::vector<uint8_t> makeTsPacket(int pid, int cc, bool withPcr, int64_t pcr27 = 0) {
  std::vector<uint8_t> p(188, 0xFF);
  p[0] = 0x47;
  p[1] = uint8_t((pid >> 8) & 0x1F);
  p[2] = uint8_t(pid & 0xFF);
  p[3] = uint8_t((withPcr ? 0x30 : 0x10) | (cc & 0x0F));
  if (withPcr) {
    p[4] = 7;     // adaptation field length
    p[5] = 0x10;  // PCR flag
    int64_t base = pcr27 / 300;
    int ext = int(pcr27 % 300);
    p[6] = uint8_t(base >> 25);
    p[7] = uint8_t(base >> 17);
    p[8] = uint8_t(base >> 9);
    p[9] = uint8_t(base >> 1);
    p[10] = uint8_t(((base & 1) << 7) | 0x7E | ((ext >> 8) & 1));
    p[11] = uint8_t(ext & 0xFF);
  }
  return p;
}
}  // namespace

TEST(FileSource, ChunkingCoversWholeFileAndAlignsToTs) {
  if (!mats::fileExists(kTs)) GTEST_SKIP() << "missing " << kTs;
  SourceOptions o;
  o.chunkSize = 65536;
  FileSource src(kTs, o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_EQ(src.packetSize(), 188);
  uint64_t total = 0;
  size_t chunks = 0;
  DataChunk c;
  while (!src.eof()) {
    ASSERT_TRUE(src.read(&c, 100).ok());
    if (c.data.empty()) break;
    EXPECT_EQ(c.data.size() % 188, 0u);
    EXPECT_LE(c.data.size(), 65536u);
    EXPECT_EQ(c.hint, ContentHint::TS);
    EXPECT_EQ(c.sequence, int64_t(chunks));
    EXPECT_EQ(c.byteOffset, int64_t(total));
    EXPECT_GT(c.arrivalMonoNs, 0);
    total += c.data.size();
    ++chunks;
  }
  EXPECT_EQ(total, mats::fileSize(kTs));
  EXPECT_TRUE(src.eof());
  // read after EOF stays Ok + empty
  ASSERT_TRUE(src.read(&c, 100).ok());
  EXPECT_TRUE(c.data.empty());
  mats::net::InputStats st = src.stats();
  EXPECT_EQ(st.bytes, total);
  EXPECT_EQ(st.chunks, chunks);
  src.close();
  EXPECT_FALSE(src.isOpen());
}

TEST(FileSource, NonTsFileIsDeliveredUnaligned) {
  if (!mats::fileExists(kWav)) GTEST_SKIP() << "missing " << kWav;
  SourceOptions o;
  o.chunkSize = 10000;
  FileSource src(std::string("file://") + kWav, o);
  ASSERT_TRUE(src.open().ok()) << src.stats().lastError;
  EXPECT_EQ(src.packetSize(), 0);
  uint64_t total = 0;
  DataChunk c;
  while (src.read(&c, 10).ok() && !c.data.empty()) {
    EXPECT_EQ(c.hint, ContentHint::Unknown);
    total += c.data.size();
  }
  EXPECT_EQ(total, mats::fileSize(kWav));
}

TEST(FileSource, MissingFileFails) {
  FileSource src("/nonexistent/dir/none.ts");
  mats::Status s = src.open();
  EXPECT_FALSE(s.ok());
  EXPECT_FALSE(src.stats().lastError.empty());
  EXPECT_FALSE(src.isOpen());
}

TEST(FileSource, BitratePacingSleeps) {
  if (!mats::fileExists(kTs)) GTEST_SKIP() << "missing " << kTs;
  SourceOptions o;
  o.chunkSize = 18800;  // 100 packets
  o.paceBitrate = 6000000;
  FileSource src(kTs, o);
  ASSERT_TRUE(src.open().ok());
  mats::Stopwatch sw;
  uint64_t total = 0;
  DataChunk c;
  // ~1 Mbit = 125000 bytes -> 7 chunks; the 8th read waits until 7 chunks worth (0.175 s) elapsed
  for (int i = 0; i < 8; ++i) {
    ASSERT_TRUE(src.read(&c, 100).ok());
    total += c.data.size();
  }
  double elapsed = sw.elapsedSec();
  EXPECT_GE(total, 125000u);
  EXPECT_GE(elapsed, 0.15);
  EXPECT_LT(elapsed, 2.0);
}

TEST(FileSource, PcrPacingSleeps) {
  if (!mats::fileExists(kTs)) GTEST_SKIP() << "missing " << kTs;
  SourceOptions o;
  o.chunkSize = 18800;  // 25 ms at 6 Mbit/s
  o.paceFromPcr = true;
  FileSource src(kTs, o);
  ASSERT_TRUE(src.open().ok());
  mats::Stopwatch sw;
  DataChunk c;
  for (int i = 0; i < 12; ++i) {  // ~0.3 s of stream
    ASSERT_TRUE(src.read(&c, 100).ok());
    ASSERT_FALSE(c.data.empty());
  }
  double elapsed = sw.elapsedSec();
  EXPECT_GE(elapsed, 0.15);
  EXPECT_LT(elapsed, 2.0);
  EXPECT_GT(src.pcrTimeSec(), 0.1);
  EXPECT_GT(c.mediaTimeSec, 0.1);
}

TEST(FileSource, LoopSeekAndOffset) {
  if (!mats::fileExists(kTs)) GTEST_SKIP() << "missing " << kTs;
  uint64_t size = mats::fileSize(kTs);
  SourceOptions o;
  o.chunkSize = 1880;
  o.loop = true;
  o.startOffset = size - 188 * 10;
  FileSource src(kTs, o);
  ASSERT_TRUE(src.open().ok());
  DataChunk c;
  ASSERT_TRUE(src.read(&c, 10).ok());
  EXPECT_EQ(c.data.size(), 1880u);
  EXPECT_EQ(c.byteOffset, int64_t(size - 1880));
  ASSERT_TRUE(src.read(&c, 10).ok());  // wraps
  EXPECT_EQ(c.data.size(), 1880u);
  EXPECT_EQ(c.byteOffset, 0);
  EXPECT_EQ(src.loops(), 1);
  EXPECT_FALSE(src.eof());
  // seek near the end without loop
  SourceOptions o2;
  o2.chunkSize = 1880;
  FileSource s2(kTs, o2);
  ASSERT_TRUE(s2.open().ok());
  ASSERT_TRUE(s2.seek(size - 376).ok());
  ASSERT_TRUE(s2.read(&c, 10).ok());
  EXPECT_EQ(c.data.size(), 376u);
  EXPECT_TRUE(s2.eof());
}

TEST(FileSource, DetectPacketSizeAndPcr) {
  std::vector<uint8_t> buf;
  for (int i = 0; i < 10; ++i) {
    std::vector<uint8_t> p = makeTsPacket(0x100, i, false);
    p.resize(204, 0);  // RS parity
    buf.insert(buf.end(), p.begin(), p.end());
  }
  size_t off = 99;
  EXPECT_EQ(FileSource::detectTsPacketSize(buf.data(), buf.size(), &off), 204);
  EXPECT_EQ(off, 0u);
  // 192 with leading 4-byte timestamp
  buf.clear();
  for (int i = 0; i < 10; ++i) {
    buf.insert(buf.end(), {0, 0, 0, uint8_t(i)});
    std::vector<uint8_t> p = makeTsPacket(0x100, i, false);
    buf.insert(buf.end(), p.begin(), p.end());
  }
  EXPECT_EQ(FileSource::detectTsPacketSize(buf.data(), buf.size(), &off), 192);
  EXPECT_EQ(off, 4u);
  std::vector<uint8_t> junk(500, 0x12);
  EXPECT_EQ(FileSource::detectTsPacketSize(junk.data(), junk.size(), nullptr), 0);

  int64_t pcrIn = int64_t(123456789) * 300 + 123;
  std::vector<uint8_t> p = makeTsPacket(0x101, 3, true, pcrIn);
  int pid = -1;
  int64_t pcr = -1;
  ASSERT_TRUE(FileSource::extractPcr(p.data(), 188, &pid, &pcr));
  EXPECT_EQ(pid, 0x101);
  EXPECT_EQ(pcr, pcrIn);
  std::vector<uint8_t> noPcr = makeTsPacket(0x101, 3, false);
  EXPECT_FALSE(FileSource::extractPcr(noPcr.data(), 188, &pid, &pcr));
}
