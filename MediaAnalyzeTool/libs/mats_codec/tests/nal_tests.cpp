#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <random>

#include "mats/codec/CodecId.h"
#include "mats/codec/Nal.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {
std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) {
  return readFile(testFile(name), out).ok() && !out->empty();
}
}  // namespace

TEST(Nal, FindNalUnitsStartCodes) {
  // garbage, 4-byte start code, NAL A (2 bytes), trailing zero, 3-byte start code, NAL B, trailing zeros
  const uint8_t d[] = {0xAA, 0xBB, 0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x00, 0x00, 0x01, 0x68, 0xCE, 0x38, 0x80, 0x00, 0x00};
  std::vector<NalUnitRef> refs;
  EXPECT_EQ(findNalUnits(d, sizeof(d), &refs), 2u);
  ASSERT_EQ(refs.size(), 2u);
  EXPECT_EQ(refs[0].offset, 6u);
  EXPECT_EQ(refs[0].size, 2u);
  EXPECT_EQ(refs[0].startCodeLen, 4);
  EXPECT_EQ(refs[0].startOffset(), 2u);
  EXPECT_EQ(refs[1].offset, 12u);
  EXPECT_EQ(refs[1].size, 4u);
  EXPECT_EQ(refs[1].startCodeLen, 4);  // 00 00 00 01 (one trailing zero of A becomes zero_byte)
  // empty / tiny inputs
  refs.clear();
  EXPECT_EQ(findNalUnits(nullptr, 0, &refs), 0u);
  EXPECT_EQ(findNalUnits(d, 2, &refs), 0u);
  const uint8_t onlySc[] = {0x00, 0x00, 0x01};
  EXPECT_EQ(findNalUnits(onlySc, 3, &refs), 0u);
}

TEST(Nal, FindStartCodeFastPath) {
  const uint8_t d[] = {0x00, 0x00, 0x02, 0x00, 0x00, 0x01, 0x09, 0x00, 0x00, 0x01};
  int len = 0;
  EXPECT_EQ(findStartCode(d, sizeof(d), 0, &len), 3u);
  EXPECT_EQ(len, 3);
  EXPECT_EQ(findStartCode(d, sizeof(d), 4, &len), 7u);
  EXPECT_EQ(findStartCode(d, sizeof(d), 8, &len), sizeof(d));
}

TEST(Nal, LengthPrefixed) {
  const uint8_t d[] = {0x00, 0x00, 0x00, 0x02, 0x67, 0x42, 0x00, 0x00, 0x00, 0x03, 0x68, 0xCE, 0x38, 0x00, 0x00, 0x00, 0x09, 0x65};
  std::vector<NalUnitRef> refs;
  bool truncated = false;
  EXPECT_EQ(splitLengthPrefixedNalUnits(d, sizeof(d), 4, &refs, &truncated), 2u);
  EXPECT_TRUE(truncated);
  ASSERT_EQ(refs.size(), 2u);
  EXPECT_EQ(refs[0].offset, 4u);
  EXPECT_EQ(refs[0].size, 2u);
  EXPECT_EQ(refs[1].offset, 10u);
  EXPECT_EQ(refs[1].size, 3u);
  EXPECT_EQ(refs[1].startCodeLen, 4);
  refs.clear();
  EXPECT_EQ(splitLengthPrefixedNalUnits(d, sizeof(d), 5, &refs, nullptr), 0u);
}

TEST(Nal, HeaderParsingAndEmulationPrevention) {
  // H.264 SPS header 0x67, payload with EP: 00 00 03 01 -> 00 00 01
  const uint8_t avc[] = {0x67, 0x64, 0x00, 0x00, 0x03, 0x01, 0xAC};
  NalUnit n;
  ASSERT_TRUE(parseNalUnit(NalCodec::AVC, avc, sizeof(avc), &n));
  EXPECT_EQ(n.type, kH264NalSps);
  EXPECT_EQ(n.refIdc, 3);
  EXPECT_EQ(n.headerSize, 1);
  EXPECT_EQ(n.typeName(), "SPS");
  ASSERT_EQ(n.rbsp.size(), 5u);
  EXPECT_EQ(n.rbsp[2], 0x00);
  EXPECT_EQ(n.rbsp[3], 0x01);
  EXPECT_TRUE(n.isParameterSet());
  EXPECT_FALSE(n.isVcl());
  // HEVC: type 33 (SPS) layer 0 tid 1 -> 0x42 0x01
  const uint8_t hevc[] = {0x42, 0x01, 0x01};
  ASSERT_TRUE(parseNalUnit(NalCodec::HEVC, hevc, sizeof(hevc), &n));
  EXPECT_EQ(n.type, kHevcNalSps);
  EXPECT_EQ(n.temporalId, 0);
  EXPECT_EQ(n.layerId, 0);
  EXPECT_EQ(n.typeName(), "SPS");
  // HEVC TRAIL_N with tid 2 and layer 1: byte0 = 0<<7 | (0<<1) | (layer>>5)=0 -> 0x00, byte1 = (1<<3)|3
  const uint8_t hevc2[] = {0x00, 0x0B};
  ASSERT_TRUE(parseNalHeader(NalCodec::HEVC, hevc2, sizeof(hevc2), &n));
  EXPECT_EQ(n.type, kHevcNalTrailN);
  EXPECT_EQ(n.layerId, 1);
  EXPECT_EQ(n.temporalId, 2);
  EXPECT_TRUE(n.isVcl());
  // VVC: SPS_NUT (15): byte0 = 0 (forbidden,reserved,layer 0), byte1 = 15<<3 | 1
  const uint8_t vvc[] = {0x00, 0x79};
  ASSERT_TRUE(parseNalHeader(NalCodec::VVC, vvc, sizeof(vvc), &n));
  EXPECT_EQ(n.type, kVvcNalSps);
  EXPECT_EQ(n.typeName(), "SPS_NUT");
  EXPECT_TRUE(n.isParameterSet());
  // too short
  EXPECT_FALSE(parseNalHeader(NalCodec::HEVC, vvc, 1, &n));
  EXPECT_FALSE(parseNalUnit(NalCodec::AVC, nullptr, 0, &n));
  EXPECT_EQ(n.type, -1);
}

TEST(Nal, TypeNames) {
  EXPECT_STREQ(nalTypeName(NalCodec::AVC, 5), "Slice (IDR)");
  EXPECT_STREQ(nalTypeName(NalCodec::AVC, 9), "AUD");
  EXPECT_STREQ(nalTypeName(NalCodec::HEVC, 19), "IDR_W_RADL");
  EXPECT_STREQ(nalTypeName(NalCodec::HEVC, 21), "CRA_NUT");
  EXPECT_STREQ(nalTypeName(NalCodec::VVC, 19), "PH_NUT");
  EXPECT_TRUE(isIrapNalType(NalCodec::HEVC, 16));
  EXPECT_FALSE(isIrapNalType(NalCodec::HEVC, 1));
  EXPECT_TRUE(isIrapNalType(NalCodec::VVC, 10));
  EXPECT_TRUE(isVclNalType(NalCodec::AVC, 1));
  EXPECT_FALSE(isVclNalType(NalCodec::AVC, 7));
}

TEST(Nal, SplitterMatchesOneShotWithAwkwardChunks) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  std::vector<NalUnitRef> oneShot;
  findNalUnits(es.data(), es.size(), &oneShot);
  ASSERT_GT(oneShot.size(), 100u);

  const size_t chunkSizes[] = {1, 2, 3, 4, 5, 7, 188, 1000, 65536, es.size()};
  for (size_t cs : chunkSizes) {
    AnnexBSplitter splitter;
    std::vector<AnnexBSplitter::Output> outs;
    for (size_t pos = 0; pos < es.size(); pos += cs) {
      size_t n = std::min(cs, es.size() - pos);
      splitter.feed(es.data() + pos, n, &outs);
    }
    splitter.flush(&outs);
    ASSERT_EQ(outs.size(), oneShot.size()) << "chunk size " << cs;
    for (size_t i = 0; i < outs.size(); ++i) {
      ASSERT_EQ(size_t(outs[i].offset), oneShot[i].offset) << "chunk " << cs << " nal " << i;
      ASSERT_EQ(outs[i].startCodeLen, oneShot[i].startCodeLen) << "chunk " << cs << " nal " << i;
      ASSERT_EQ(outs[i].data.size(), oneShot[i].size) << "chunk " << cs << " nal " << i;
      ASSERT_EQ(std::memcmp(outs[i].data.data(), es.data() + oneShot[i].offset, oneShot[i].size), 0);
    }
    EXPECT_EQ(splitter.bytesFed(), int64_t(es.size()));
  }
}

TEST(Nal, SplitterLeadingGarbageAndReset) {
  const uint8_t d[] = {0x11, 0x22, 0x33, 0x00, 0x00, 0x01, 0x09, 0xF0, 0x00, 0x00, 0x01, 0x67, 0x01};
  AnnexBSplitter s;
  std::vector<AnnexBSplitter::Output> outs;
  s.feed(d, 2, &outs);
  s.feed(d + 2, sizeof(d) - 2, &outs);
  EXPECT_EQ(outs.size(), 1u);
  s.flush(&outs);
  ASSERT_EQ(outs.size(), 2u);
  EXPECT_EQ(outs[0].offset, 6);
  EXPECT_EQ(outs[0].data.size(), 2u);
  EXPECT_EQ(outs[1].offset, 11);
  EXPECT_EQ(outs[1].data.size(), 2u);
  EXPECT_EQ(s.discardedBytes(), 3);
  s.reset();
  EXPECT_EQ(s.bytesFed(), 0);
  EXPECT_EQ(s.pendingBytes(), 0u);
}

TEST(Nal, SplitterRandomFuzzDoesNotCrash) {
  std::mt19937 rng(12345);
  for (int iter = 0; iter < 200; ++iter) {
    size_t len = rng() % 3000;
    std::vector<uint8_t> buf(len);
    for (auto& b : buf) {
      int r = int(rng() % 10);
      b = r < 6 ? uint8_t(rng() % 3) : uint8_t(rng());  // lots of zeros and ones to create start codes
    }
    AnnexBSplitter s(4096);
    std::vector<AnnexBSplitter::Output> outs;
    size_t pos = 0;
    while (pos < buf.size()) {
      size_t n = 1 + rng() % 64;
      if (pos + n > buf.size()) n = buf.size() - pos;
      s.feed(buf.data() + pos, n, &outs);
      pos += n;
    }
    s.flush(&outs);
    std::vector<NalUnitRef> refs;
    findNalUnits(buf.data(), buf.size(), &refs);
    EXPECT_EQ(outs.size(), refs.size());
    for (const auto& o : outs) {
      NalUnit nal;
      parseNalUnit(NalCodec::AVC, o.data.data(), o.data.size(), &nal);
      parseNalUnit(NalCodec::HEVC, o.data.data(), o.data.size(), &nal);
      parseNalUnit(NalCodec::VVC, o.data.data(), o.data.size(), &nal);
    }
  }
}

TEST(CodecId, NamesRoundTrip) {
  EXPECT_STREQ(codecIdName(CodecId::H264), "h264");
  EXPECT_STREQ(codecIdName(CodecId::HEVC), "hevc");
  EXPECT_STREQ(codecIdName(CodecId::VVC), "vvc");
  EXPECT_STREQ(codecIdName(CodecId::MPEG2Video), "mpeg2video");
  EXPECT_STREQ(codecIdName(CodecId::MPEG1Video), "mpeg1video");
  EXPECT_STREQ(codecIdName(CodecId::AV1), "av1");
  EXPECT_STREQ(codecIdName(CodecId::AAC), "aac");
  EXPECT_STREQ(codecIdName(CodecId::AAC_LATM), "aac_latm");
  EXPECT_STREQ(codecIdName(CodecId::AC3), "ac3");
  EXPECT_STREQ(codecIdName(CodecId::EAC3), "eac3");
  EXPECT_STREQ(codecIdName(CodecId::MP2), "mp2");
  EXPECT_STREQ(codecIdName(CodecId::MP3), "mp3");
  for (int i = 1; i <= int(CodecId::MP3); ++i) {
    CodecId id = static_cast<CodecId>(i);
    EXPECT_EQ(codecIdFromName(codecIdName(id)), id);
  }
  EXPECT_EQ(codecIdFromName("H.264"), CodecId::H264);
  EXPECT_EQ(codecIdFromName("nothing"), CodecId::Unknown);
  EXPECT_TRUE(isVideoCodec(CodecId::AV1));
  EXPECT_TRUE(isAudioCodec(CodecId::EAC3));
}

TEST(CodecId, DetectVideoFromTestFiles) {
  struct Case { const char* file; CodecId id; StreamFormat fmt; };
  const Case cases[] = {{"es_h264.264", CodecId::H264, StreamFormat::AnnexB},
                        {"es_hevc.265", CodecId::HEVC, StreamFormat::AnnexB},
                        {"es_mpeg2.m2v", CodecId::MPEG2Video, StreamFormat::MpegVideoEs},
                        {"es_av1.obu", CodecId::AV1, StreamFormat::Av1LowOverhead},
                        {"es_av1.ivf", CodecId::AV1, StreamFormat::Ivf}};
  int tested = 0;
  for (const auto& c : cases) {
    std::vector<uint8_t> es;
    if (!loadFile(c.file, &es)) continue;
    ++tested;
    StreamFormat fmt = StreamFormat::Unknown;
    size_t n = std::min<size_t>(es.size(), 65536);
    EXPECT_EQ(detectVideoCodec(es.data(), n, &fmt), c.id) << c.file;
    EXPECT_EQ(fmt, c.fmt) << c.file;
  }
  if (!tested) GTEST_SKIP() << "no test media";
  EXPECT_EQ(detectVideoCodec(nullptr, 0, nullptr), CodecId::Unknown);
  const uint8_t junk[] = {1, 2, 3, 4, 5, 6, 7, 8};
  EXPECT_EQ(detectVideoCodec(junk, sizeof(junk), nullptr), CodecId::Unknown);
}

TEST(CodecId, DetectAudioFromTestFiles) {
  struct Case { const char* file; CodecId id; StreamFormat fmt; };
  const Case cases[] = {{"es_aac.aac", CodecId::AAC, StreamFormat::Adts},
                        {"es_ac3.ac3", CodecId::AC3, StreamFormat::Ac3Sync},
                        {"es_mp2.mp2", CodecId::MP2, StreamFormat::MpegAudioSync}};
  int tested = 0;
  for (const auto& c : cases) {
    std::vector<uint8_t> es;
    if (!loadFile(c.file, &es)) continue;
    ++tested;
    StreamFormat fmt = StreamFormat::Unknown;
    EXPECT_EQ(detectAudioCodec(es.data(), std::min<size_t>(es.size(), 8192), &fmt), c.id) << c.file;
    EXPECT_EQ(fmt, c.fmt) << c.file;
  }
  if (!tested) GTEST_SKIP() << "no test media";
  // video stream should not be detected as audio
  std::vector<uint8_t> es;
  if (loadFile("es_h264.264", &es)) {
    EXPECT_EQ(detectAudioCodec(es.data(), 8192, nullptr), CodecId::Unknown);
  }
}
