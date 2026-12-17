#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/Av1Parser.h"
#include "mats/codec/CodecId.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

std::vector<Av1Picture> parseAll(const std::vector<uint8_t>& data, size_t chunk, Av1Parser* parserOut = nullptr,
                                 StreamFormat fmt = StreamFormat::Unknown) {
  Av1Parser local;
  Av1Parser& p = parserOut ? *parserOut : local;
  p.reset();
  if (fmt != StreamFormat::Unknown) p.setFormat(fmt);
  std::vector<Av1Picture> pics;
  if (chunk == 0) chunk = data.size();
  for (size_t pos = 0; pos < data.size(); pos += chunk) {
    size_t n = std::min(chunk, data.size() - pos);
    p.feed(data.data() + pos, n);
    Av1Picture pic;
    while (p.popPicture(&pic)) pics.push_back(pic);
  }
  p.flush();
  Av1Picture pic;
  while (p.popPicture(&pic)) pics.push_back(pic);
  return pics;
}

void appendLeb128(std::vector<uint8_t>* out, uint64_t v) {
  do {
    uint8_t b = uint8_t(v & 0x7f);
    v >>= 7;
    if (v) b |= 0x80;
    out->push_back(b);
  } while (v);
}

struct ObuRef {
  size_t offset;
  size_t headerBytes;
  Av1ObuHeader header;
};
// Splits a low overhead stream into OBUs (test side helper, independent of the parser's internals).
std::vector<ObuRef> splitObus(const std::vector<uint8_t>& d) {
  std::vector<ObuRef> refs;
  size_t pos = 0;
  while (pos < d.size()) {
    ObuRef r;
    r.offset = pos;
    if (!parseAv1ObuHeader(d.data() + pos, d.size() - pos, &r.header, &r.headerBytes) || !r.header.hasSizeField) break;
    refs.push_back(r);
    pos += r.headerBytes + size_t(r.header.obuSize);
  }
  return refs;
}

}  // namespace

TEST(Av1Helpers, ObuHeaderParsing) {
  // TD with size field: 0x12 0x00
  const uint8_t td[] = {0x12, 0x00};
  Av1ObuHeader h;
  size_t hb = 0;
  ASSERT_TRUE(parseAv1ObuHeader(td, sizeof(td), &h, &hb));
  EXPECT_EQ(h.type, kAv1ObuTemporalDelimiter);
  EXPECT_TRUE(h.hasSizeField);
  EXPECT_FALSE(h.extensionFlag);
  EXPECT_EQ(h.obuSize, 0u);
  EXPECT_EQ(hb, 2u);
  EXPECT_STREQ(av1ObuTypeName(h.type), "OBU_TEMPORAL_DELIMITER");
  // extension header: type 6 (frame), ext, size; temporal_id 2 spatial_id 1 -> ext byte = 2<<5 | 1<<3
  const uint8_t ext[] = {0x36, 0x48, 0xE5, 0x8E, 0x26};  // leb128 0x8E5 0x26 -> 0x65 | (0x0E<<7) | (0x26<<14)
  ASSERT_TRUE(parseAv1ObuHeader(ext, sizeof(ext), &h, &hb));
  EXPECT_EQ(h.type, kAv1ObuFrame);
  EXPECT_TRUE(h.extensionFlag);
  EXPECT_EQ(h.temporalId, 2);
  EXPECT_EQ(h.spatialId, 1);
  EXPECT_EQ(hb, 5u);
  EXPECT_EQ(h.obuSize, uint64_t(0x65) | (uint64_t(0x0E) << 7) | (uint64_t(0x26) << 14));
  // truncated: size field missing
  const uint8_t trunc[] = {0x0A};
  EXPECT_FALSE(parseAv1ObuHeader(trunc, sizeof(trunc), &h, &hb));
  const uint8_t trunc2[] = {0x0A, 0x80, 0x80};
  EXPECT_FALSE(parseAv1ObuHeader(trunc2, sizeof(trunc2), &h, &hb));
  // forbidden bit
  const uint8_t forb[] = {0x92, 0x00};
  EXPECT_FALSE(parseAv1ObuHeader(forb, sizeof(forb), &h, &hb));
  EXPECT_FALSE(parseAv1ObuHeader(nullptr, 0, &h, &hb));
  // leb128 longer than 8 bytes
  const uint8_t longLeb[] = {0x0A, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x01};
  EXPECT_FALSE(parseAv1ObuHeader(longLeb, sizeof(longLeb), &h, &hb));
  size_t pos = 0;
  uint64_t v = 0;
  const uint8_t leb[] = {0xE5, 0x8E, 0x26};
  ASSERT_TRUE(av1ReadLeb128(leb, sizeof(leb), &pos, &v));
  EXPECT_EQ(v, uint64_t(0x65) | (uint64_t(0x0E) << 7) | (uint64_t(0x26) << 14));
  EXPECT_EQ(pos, 3u);
}

TEST(Av1Helpers, Names) {
  EXPECT_EQ(av1LevelString(0), "2.0");
  EXPECT_EQ(av1LevelString(1), "2.1");
  EXPECT_EQ(av1LevelString(8), "4.0");
  EXPECT_EQ(av1LevelString(13), "5.1");
  EXPECT_EQ(av1LevelString(19), "6.3");
  EXPECT_EQ(av1LevelString(23), "7.3");
  EXPECT_EQ(av1LevelString(31), "Maximum parameters");
  EXPECT_EQ(av1ProfileName(0), "Main");
  EXPECT_EQ(av1ProfileName(1), "High");
  EXPECT_EQ(av1ProfileName(2), "Professional");
  EXPECT_STREQ(av1FrameTypeName(kAv1KeyFrame), "KEY_FRAME");
  EXPECT_STREQ(av1FrameTypeName(kAv1SwitchFrame), "SWITCH_FRAME");
  EXPECT_STREQ(av1MetadataTypeName(kAv1MetadataHdrCll), "HDR_CLL");
  EXPECT_STREQ(av1MetadataTypeName(kAv1MetadataItutT35), "ITUT_T35");
  EXPECT_STREQ(av1RefFrameName(kAv1AltrefFrame), "ALTREF_FRAME");
}

TEST(Av1Helpers, SequenceHeaderOneShot) {
  // sequence header payload of the SVT-AV1 test stream (640x360, Main, level 2.1, 64x64 SB)
  const uint8_t seq[] = {0x00, 0x00, 0x00, 0x0c, 0xc4, 0xff, 0x67, 0x12, 0xbe, 0x40, 0x10};
  Av1SequenceHeader s;
  ASSERT_TRUE(parseAv1SequenceHeaderObu(seq, sizeof(seq), &s));
  EXPECT_TRUE(s.valid);
  EXPECT_EQ(s.seqProfile, 0);
  EXPECT_EQ(s.profileName(), "Main");
  EXPECT_FALSE(s.stillPicture);
  EXPECT_FALSE(s.reducedStillPictureHeader);
  EXPECT_FALSE(s.timingInfoPresent);
  ASSERT_EQ(s.operatingPoints.size(), 1u);
  EXPECT_EQ(s.operatingPoints[0].seqLevelIdx, 1);
  EXPECT_EQ(s.levelString(), "2.1");
  EXPECT_EQ(s.frameWidthBits, 10);
  EXPECT_EQ(s.frameHeightBits, 9);
  EXPECT_EQ(s.maxFrameWidth, 640);
  EXPECT_EQ(s.maxFrameHeight, 360);
  EXPECT_FALSE(s.frameIdNumbersPresent);
  EXPECT_FALSE(s.use128x128Superblock);
  EXPECT_EQ(s.superblockSize(), 64);
  EXPECT_FALSE(s.enableFilterIntra);
  EXPECT_TRUE(s.enableIntraEdgeFilter);
  EXPECT_TRUE(s.enableWarpedMotion);
  EXPECT_TRUE(s.enableOrderHint);
  EXPECT_FALSE(s.enableJntComp);
  EXPECT_TRUE(s.enableRefFrameMvs);
  EXPECT_EQ(s.orderHintBits, 7);
  EXPECT_FALSE(s.enableSuperres);
  EXPECT_TRUE(s.enableCdef);
  EXPECT_FALSE(s.enableRestoration);
  EXPECT_EQ(s.colorConfig.bitDepth, 8);
  EXPECT_FALSE(s.colorConfig.monoChrome);
  EXPECT_STREQ(s.colorConfig.chromaFormatName(), "4:2:0");
  EXPECT_EQ(s.colorConfig.colorPrimaries, 2);
  EXPECT_FALSE(s.colorConfig.colorRange);
  EXPECT_FALSE(s.filmGrainParamsPresent);
  Json j = s.toJson();
  EXPECT_EQ(j["superblock_size"].asInt(), 64);
  EXPECT_EQ(j["level"].asString(), "2.1");
  // truncated
  Av1SequenceHeader t;
  EXPECT_FALSE(parseAv1SequenceHeaderObu(seq, 4, &t));
  EXPECT_FALSE(t.valid);
  EXPECT_FALSE(parseAv1SequenceHeaderObu(nullptr, 0, &t));
}

TEST(Av1Stream, LowOverheadObuFile) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.obu", &es)) GTEST_SKIP() << "es_av1.obu missing";
  Av1Parser p;
  std::vector<Av1Picture> pics = parseAll(es, 0, &p);
  EXPECT_EQ(p.format(), StreamFormat::Av1LowOverhead);
  EXPECT_EQ(p.parseErrorCount(), 0) << p.lastError();
  ASSERT_NE(p.sequenceHeader(), nullptr);
  const Av1SequenceHeader& s = *p.sequenceHeader();
  EXPECT_EQ(s.maxFrameWidth, 640);
  EXPECT_EQ(s.maxFrameHeight, 360);
  EXPECT_EQ(s.profileName(), "Main");
  EXPECT_EQ(s.bitDepth(), 8);
  EXPECT_STREQ(s.colorConfig.chromaFormatName(), "4:2:0");
  EXPECT_EQ(s.superblockSize(), 64);
  EXPECT_EQ(s.levelString(), "2.1");
  EXPECT_EQ(p.width(), 640);
  EXPECT_EQ(p.height(), 360);
  EXPECT_EQ(p.frameRate(), 0.0);  // no timing_info in the sequence header

  // 50 temporal units, 50 shown frames, 24 hidden (ALTREF) frames shown later via show_existing_frame
  EXPECT_EQ(p.temporalUnitCount(), 50);
  EXPECT_EQ(p.temporalUnits().size(), 50u);
  int shown = 0, hidden = 0, showExisting = 0, key = 0, inter = 0, bType = 0, pType = 0, coded = 0;
  int64_t sumSize = 0;
  int qMin = 255, qMax = 0;
  std::vector<int64_t> shownDisplayIdx;
  for (const Av1Picture& pic : pics) {
    const PictureInfo& i = pic.info;
    EXPECT_TRUE(pic.complete);
    EXPECT_EQ(i.parseErrors, 0) << i.lastError;
    sumSize += i.sizeBytes;
    if (i.isShown) {
      ++shown;
      shownDisplayIdx.push_back(i.displayIndex);
    } else {
      ++hidden;
      EXPECT_TRUE(i.flags & kPicHidden);
      EXPECT_EQ(i.displayIndex, -1);
    }
    if (i.flags & kPicShowExisting) {
      ++showExisting;
      EXPECT_EQ(i.codecTypeName, "SHOW_EXISTING_FRAME");
      EXPECT_FALSE(i.isReference);  // shown ALTREF: refresh_frame_flags = 0
    } else {
      ++coded;
      EXPECT_GT(pic.tileSizes.size(), 0u);
      EXPECT_EQ(int(pic.tileSizes.size()), i.tileCount);
      EXPECT_EQ(i.width, 640);
      EXPECT_EQ(i.height, 360);
      EXPECT_GE(i.qpMin, 0);
      EXPECT_LE(i.qpMax, 255);
      qMin = std::min(qMin, i.qpMin);
      qMax = std::max(qMax, i.qpMax);
      EXPECT_TRUE(pic.fromFrameObu);
    }
    if (pic.frameHeader.frameType == kAv1KeyFrame) {
      ++key;
      EXPECT_TRUE(i.isKeyFrame);
      EXPECT_EQ(i.type, mats::PictureType::I);
      EXPECT_TRUE(i.flags & kPicKeyFrame);
      EXPECT_TRUE(i.isReference);
    } else if (pic.frameHeader.frameType == kAv1InterFrame) {
      ++inter;
      EXPECT_FALSE(i.isKeyFrame);
    }
    if (i.type == mats::PictureType::B) ++bType;
    if (i.type == mats::PictureType::P) ++pType;
    EXPECT_TRUE(i.pocValid);
  }
  EXPECT_EQ(shown, 50);
  EXPECT_EQ(coded, 50);
  EXPECT_EQ(hidden, 24);
  EXPECT_EQ(showExisting, 24);
  EXPECT_EQ(int(pics.size()), 74);
  EXPECT_EQ(p.frameHeaderCount(), 74);
  EXPECT_EQ(p.shownFrameCount(), 50);
  EXPECT_EQ(key, 2);
  EXPECT_EQ(inter, 72);
  EXPECT_GT(bType, 0);  // frames between hidden ALTREFs use backward references
  EXPECT_GT(pType, 0);
  EXPECT_GT(qMin, 0);
  EXPECT_LE(qMax, 255);
  // key frames are shown frames 0 and 25
  ASSERT_EQ(shownDisplayIdx.size(), 50u);
  int shownIdx = 0;
  for (const Av1Picture& pic : pics) {
    if (!pic.info.isShown) continue;
    EXPECT_EQ(pic.info.displayIndex, shownIdx);
    if (shownIdx == 0 || shownIdx == 25) {
      EXPECT_TRUE(pic.info.isKeyFrame) << "shown index " << shownIdx;
      EXPECT_TRUE(pic.info.flags & kPicClosedGopStart);
    } else {
      EXPECT_FALSE(pic.info.isKeyFrame) << "shown index " << shownIdx;
    }
    ++shownIdx;
  }
  // attributed sizes add up to the whole file
  EXPECT_EQ(sumSize, int64_t(es.size()));
  EXPECT_EQ(pics.front().info.byteOffset, 0);
  // temporal unit summaries
  int64_t tuSum = 0;
  for (const auto& tu : p.temporalUnits()) {
    tuSum += tu.sizeBytes;
    EXPECT_EQ(tu.superblockSize, 64);
    EXPECT_GE(tu.frameCount, 1);
    EXPECT_NE(tu.shownFrameType, -1);
  }
  EXPECT_EQ(tuSum, int64_t(es.size()));
  EXPECT_EQ(p.temporalUnits()[0].shownFrameType, kAv1KeyFrame);
  EXPECT_EQ(p.temporalUnits()[25].shownFrameType, kAv1KeyFrame);
  // order hints: shown frames have increasing order hints within a GOP (7 bit wrap)
  // the first coded frame has order_hint 0
  EXPECT_EQ(pics.front().frameHeader.orderHint, 0u);
  EXPECT_EQ(pics.front().frameHeader.tileInfo.tileCols, 1);
  EXPECT_EQ(pics.front().frameHeader.tileInfo.tileRows, 1);
  EXPECT_EQ(pics.front().frameHeader.refreshFrameFlags, 0xFFu);
  // headers / parameters
  Json h = p.headersJson();
  EXPECT_TRUE(h.contains("sequence_header"));
  EXPECT_TRUE(h.contains("last_frame_header"));
  EXPECT_EQ(h["sequence_header"]["max_frame_width"].asInt(), 640);
  NameValueList params;
  p.encoderParameters(&params);
  bool sawProfile = false, sawSb = false;
  for (const auto& kv : params) {
    if (kv.first == "Profile") { sawProfile = true; EXPECT_EQ(kv.second, "Main"); }
    if (kv.first == "Superblock size") { sawSb = true; EXPECT_EQ(kv.second, "64x64"); }
  }
  EXPECT_TRUE(sawProfile);
  EXPECT_TRUE(sawSb);
  EXPECT_FALSE(p.encoderInfo().present);
}

TEST(Av1Stream, IvfMatchesObu) {
  std::vector<uint8_t> obu, ivf;
  if (!loadFile("es_av1.obu", &obu) || !loadFile("es_av1.ivf", &ivf)) GTEST_SKIP() << "AV1 test media missing";
  Av1Parser po, pi;
  std::vector<Av1Picture> a = parseAll(obu, 0, &po);
  std::vector<Av1Picture> b = parseAll(ivf, 0, &pi);
  EXPECT_EQ(pi.format(), StreamFormat::Ivf);
  EXPECT_EQ(pi.parseErrorCount(), 0) << pi.lastError();
  ASSERT_TRUE(pi.ivfHeader().valid);
  EXPECT_EQ(pi.ivfHeader().fourcc, "DKIF");
  EXPECT_EQ(pi.ivfHeader().codecFourcc, "AV01");
  EXPECT_EQ(pi.ivfHeader().width, 640);
  EXPECT_EQ(pi.ivfHeader().height, 360);
  EXPECT_EQ(pi.ivfHeader().frameCount, 50u);
  EXPECT_NEAR(pi.ivfHeader().frameRate(), 25.0, 1e-9);
  EXPECT_NEAR(pi.frameRate(), 25.0, 1e-9);  // from IVF timebase
  ASSERT_NE(po.sequenceHeader(), nullptr);
  ASSERT_NE(pi.sequenceHeader(), nullptr);
  EXPECT_EQ(po.sequenceHeader()->toJson(), pi.sequenceHeader()->toJson());
  ASSERT_EQ(a.size(), b.size());
  EXPECT_EQ(pi.temporalUnitCount(), 50);
  int64_t sum = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    EXPECT_EQ(a[i].info.type, b[i].info.type) << i;
    EXPECT_EQ(a[i].frameHeader.frameType, b[i].frameHeader.frameType) << i;
    EXPECT_EQ(a[i].frameHeader.orderHint, b[i].frameHeader.orderHint) << i;
    EXPECT_EQ(a[i].frameHeader.showExistingFrame, b[i].frameHeader.showExistingFrame) << i;
    EXPECT_EQ(a[i].info.isShown, b[i].info.isShown) << i;
    EXPECT_EQ(a[i].info.qpMin, b[i].info.qpMin) << i;
    EXPECT_EQ(a[i].info.displayIndex, b[i].info.displayIndex) << i;
    EXPECT_EQ(a[i].frameDataBytes, b[i].frameDataBytes) << i;
    EXPECT_EQ(a[i].tileSizes, b[i].tileSizes) << i;
    EXPECT_EQ(a[i].frameHeader.toJson(), b[i].frameHeader.toJson()) << i;
    if (b[i].info.isShown) {
      EXPECT_NE(b[i].info.pts, INT64_MIN) << i;  // IVF timestamps
    }
    sum += b[i].info.sizeBytes;
  }
  EXPECT_EQ(sum, int64_t(ivf.size()));
  EXPECT_EQ(b.front().info.byteOffset, 0);  // includes the IVF file header
  Json h = pi.headersJson();
  EXPECT_TRUE(h.contains("ivf_header"));
}

TEST(Av1Stream, ChunkedFeedingMatchesOneShot) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.obu", &es)) GTEST_SKIP() << "es_av1.obu missing";
  std::vector<Av1Picture> ref = parseAll(es, 0);
  const size_t chunks[] = {1, 7, 188};
  for (size_t cs : chunks) {
    Av1Parser p;
    std::vector<Av1Picture> pics = parseAll(es, cs, &p);
    EXPECT_EQ(p.parseErrorCount(), 0) << "chunk " << cs;
    ASSERT_EQ(pics.size(), ref.size()) << "chunk " << cs;
    for (size_t i = 0; i < pics.size(); ++i) {
      EXPECT_EQ(pics[i].info.toJson(), ref[i].info.toJson()) << "chunk " << cs << " pic " << i;
      EXPECT_EQ(pics[i].frameHeader.toJson(), ref[i].frameHeader.toJson()) << "chunk " << cs << " pic " << i;
      EXPECT_EQ(pics[i].tileSizes, ref[i].tileSizes);
    }
    EXPECT_EQ(p.temporalUnitCount(), 50);
  }
  // IVF chunked as well
  std::vector<uint8_t> ivf;
  if (loadFile("es_av1.ivf", &ivf)) {
    std::vector<Av1Picture> refIvf = parseAll(ivf, 0);
    std::vector<Av1Picture> pics = parseAll(ivf, 13);
    ASSERT_EQ(pics.size(), refIvf.size());
    for (size_t i = 0; i < pics.size(); ++i) EXPECT_EQ(pics[i].info.toJson(), refIvf[i].info.toJson()) << i;
  }
}

TEST(Av1Stream, HandBuiltAnnexBTemporalUnit) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.obu", &es)) GTEST_SKIP() << "es_av1.obu missing";
  std::vector<ObuRef> obus = splitObus(es);
  ASSERT_GT(obus.size(), 3u);
  // first temporal unit: TD, SEQ, FRAME (up to the next TD)
  std::vector<std::vector<uint8_t>> tuObus;
  for (size_t i = 0; i < obus.size(); ++i) {
    if (i > 0 && obus[i].header.type == kAv1ObuTemporalDelimiter) break;
    // rebuild the OBU without size field: header byte with has_size_field cleared, then payload
    std::vector<uint8_t> o;
    uint8_t hdr = es[obus[i].offset] & uint8_t(~0x02);
    o.push_back(hdr);
    if (obus[i].header.extensionFlag) o.push_back(es[obus[i].offset + 1]);
    size_t payloadStart = obus[i].offset + obus[i].headerBytes;
    o.insert(o.end(), es.begin() + long(payloadStart), es.begin() + long(payloadStart + size_t(obus[i].header.obuSize)));
    tuObus.push_back(o);
  }
  ASSERT_EQ(tuObus.size(), 3u);
  // Annex B: temporal_unit( frame_unit( obu_length obu ... ) ): put TD+SEQ+FRAME in one frame unit
  std::vector<uint8_t> frameUnit;
  for (const auto& o : tuObus) {
    appendLeb128(&frameUnit, o.size());
    frameUnit.insert(frameUnit.end(), o.begin(), o.end());
  }
  std::vector<uint8_t> tu;
  appendLeb128(&tu, frameUnit.size());
  tu.insert(tu.end(), frameUnit.begin(), frameUnit.end());
  std::vector<uint8_t> stream;
  appendLeb128(&stream, tu.size());
  stream.insert(stream.end(), tu.begin(), tu.end());

  StreamFormat fmt = StreamFormat::Unknown;
  EXPECT_EQ(detectVideoCodec(stream.data(), stream.size(), &fmt), CodecId::AV1);
  EXPECT_EQ(fmt, StreamFormat::Av1AnnexB);

  Av1Parser pa;
  std::vector<Av1Picture> annexB = parseAll(stream, 0, &pa);
  EXPECT_EQ(pa.format(), StreamFormat::Av1AnnexB);
  EXPECT_EQ(pa.parseErrorCount(), 0) << pa.lastError();
  std::vector<Av1Picture> ref = parseAll(es, 0);
  ASSERT_EQ(annexB.size(), 1u);
  ASSERT_GE(ref.size(), 1u);
  EXPECT_EQ(annexB[0].frameHeader.toJson(), ref[0].frameHeader.toJson());
  EXPECT_EQ(annexB[0].info.type, ref[0].info.type);
  EXPECT_EQ(annexB[0].tileSizes, ref[0].tileSizes);
  EXPECT_EQ(annexB[0].info.sizeBytes, int64_t(stream.size()));
  EXPECT_EQ(pa.temporalUnitCount(), 1);
  // chunked Annex B feeding (1 byte) gives the same result
  std::vector<Av1Picture> chunked = parseAll(stream, 1, nullptr, StreamFormat::Av1AnnexB);
  ASSERT_EQ(chunked.size(), 1u);
  EXPECT_EQ(chunked[0].frameHeader.toJson(), ref[0].frameHeader.toJson());
}

TEST(Av1Stream, MetadataObus) {
  // hand-built: TD, sequence header, HDR_CLL, HDR_MDCV, ITUT_T35 with A/53 cc_data, timecode
  const uint8_t seqPayload[] = {0x00, 0x00, 0x00, 0x0c, 0xc4, 0xff, 0x67, 0x12, 0xbe, 0x40, 0x10};
  std::vector<uint8_t> stream = {0x12, 0x00, 0x0A, 0x0B};
  stream.insert(stream.end(), seqPayload, seqPayload + sizeof(seqPayload));
  auto addMeta = [&stream](const std::vector<uint8_t>& payload) {
    stream.push_back(0x2A);  // OBU_METADATA with size field
    appendLeb128(&stream, payload.size());
    stream.insert(stream.end(), payload.begin(), payload.end());
  };
  addMeta({0x01, 0x03, 0xE8, 0x00, 0x64});  // HDR_CLL: max_cll 1000, max_fall 100
  {
    // HDR_MDCV: R(0.680,0.320) G(0.265,0.690) B(0.150,0.060) WP(0.3127,0.3290) max 1000 cd/m2, min 0.005 cd/m2
    std::vector<uint8_t> m = {0x02};
    auto add16 = [&m](double v) { uint32_t q = uint32_t(v * 65536.0 + 0.5); m.push_back(uint8_t(q >> 8)); m.push_back(uint8_t(q)); };
    auto add32 = [&m](uint32_t q) { m.push_back(uint8_t(q >> 24)); m.push_back(uint8_t(q >> 16)); m.push_back(uint8_t(q >> 8)); m.push_back(uint8_t(q)); };
    add16(0.680); add16(0.320); add16(0.265); add16(0.690); add16(0.150); add16(0.060); add16(0.3127); add16(0.3290);
    add32(1000u << 8);                 // 24.8
    add32(uint32_t(0.005 * 16384.0 + 0.5));  // 18.14
    addMeta(m);
  }
  {
    // ITUT_T35: country 0xB5, provider 0x0031, provider_oriented "GA94", type 0x03, cc_count 2
    std::vector<uint8_t> m = {0x04, 0xB5, 0x00, 0x31, 'G', 'A', '9', '4', 0x03, 0x40 | 0x02, 0xFF, 0xFC, 0x94, 0x2C, 0xFD, 0x80, 0x80, 0xFF};
    addMeta(m);
  }
  {
    // TIMECODE: counting_type 0, full_timestamp 1, disc 0, dropped 0, n_frames 12, 34s 56m 7h, time_offset_length 0
    // bits: 00000 1 0 0 000001100 100010 111000 00111 00000 -> pack
    std::vector<uint8_t> m = {0x05};
    uint64_t bits = 0;
    int n = 0;
    auto put = [&](uint32_t v, int w) { for (int i = w - 1; i >= 0; --i) { bits = (bits << 1) | ((v >> i) & 1); ++n; } };
    put(0, 5); put(1, 1); put(0, 1); put(0, 1); put(12, 9); put(34, 6); put(56, 6); put(7, 5); put(0, 5);
    while (n % 8) { bits <<= 1; ++n; }
    for (int i = n - 8; i >= 0; i -= 8) m.push_back(uint8_t(bits >> i));
    addMeta(m);
  }
  Av1Parser p;
  p.setFormat(StreamFormat::Av1LowOverhead);
  p.feed(stream.data(), stream.size());
  p.flush();
  EXPECT_EQ(p.parseErrorCount(), 0) << p.lastError();
  const Av1Metadata* cll = p.metadata(kAv1MetadataHdrCll);
  ASSERT_NE(cll, nullptr);
  EXPECT_TRUE(cll->cll.present);
  EXPECT_EQ(cll->cll.maxContentLightLevel, 1000);
  EXPECT_EQ(cll->cll.maxPicAverageLightLevel, 100);
  const Av1Metadata* mdcv = p.metadata(kAv1MetadataHdrMdcv);
  ASSERT_NE(mdcv, nullptr);
  EXPECT_TRUE(mdcv->mdcv.present);
  EXPECT_NEAR(mdcv->mdcv.primariesX[0] / 50000.0, 0.680, 0.0002);
  EXPECT_NEAR(mdcv->mdcv.primariesY[1] / 50000.0, 0.690, 0.0002);
  EXPECT_NEAR(mdcv->mdcv.whitePointX / 50000.0, 0.3127, 0.0002);
  EXPECT_NEAR(mdcv->mdcv.maxLuminanceCdm2(), 1000.0, 0.01);
  EXPECT_NEAR(mdcv->mdcv.minLuminanceCdm2(), 0.005, 0.0002);
  const Av1Metadata* t35 = p.metadata(kAv1MetadataItutT35);
  ASSERT_NE(t35, nullptr);
  EXPECT_TRUE(t35->t35.present);
  EXPECT_EQ(t35->t35.countryCode, 0xB5);
  EXPECT_EQ(t35->t35.providerCode, 0x31);
  EXPECT_TRUE(t35->t35.hasCcData);
  EXPECT_EQ(t35->t35.ccCount, 2);
  const Av1Metadata* tc = p.metadata(kAv1MetadataTimecode);
  ASSERT_NE(tc, nullptr);
  EXPECT_TRUE(tc->timecode.present);
  EXPECT_TRUE(tc->timecode.fullTimestampFlag);
  EXPECT_EQ(tc->timecode.nFrames, 12);
  EXPECT_EQ(tc->timecode.seconds, 34);
  EXPECT_EQ(tc->timecode.minutes, 56);
  EXPECT_EQ(tc->timecode.hours, 7);
  EXPECT_EQ(tc->timecode.toString(), "07:56:34:12");
  Json h = p.headersJson();
  EXPECT_TRUE(h["metadata"].contains("HDR_CLL"));
  EXPECT_TRUE(h["metadata"].contains("ITUT_T35"));
  NameValueList params;
  p.encoderParameters(&params);
  bool sawCll = false;
  for (const auto& kv : params)
    if (kv.first == "HDR content light level") sawCll = true;
  EXPECT_TRUE(sawCll);
  // the metadata is attributed to the next frame: append the first frame of the test stream
  std::vector<uint8_t> es;
  if (loadFile("es_av1.obu", &es)) {
    std::vector<ObuRef> obus = splitObus(es);
    ASSERT_GE(obus.size(), 3u);
    const ObuRef& fr = obus[2];
    ASSERT_EQ(fr.header.type, kAv1ObuFrame);
    Av1Parser p2;
    p2.feed(stream.data(), stream.size());
    p2.feed(es.data() + fr.offset, fr.headerBytes + size_t(fr.header.obuSize));
    p2.flush();
    Av1Picture pic;
    ASSERT_TRUE(p2.popPicture(&pic));
    EXPECT_TRUE(pic.info.hasSei);
    EXPECT_TRUE(pic.info.hasHdrMetadata);
    EXPECT_TRUE(pic.info.hasCcData);
    EXPECT_EQ(pic.info.ccPairCount, 2);
    EXPECT_EQ(pic.info.sizeBytes, int64_t(stream.size() + fr.headerBytes + size_t(fr.header.obuSize)));
    EXPECT_EQ(pic.info.byteOffset, 0);
    EXPECT_EQ(pic.info.nalCount, 7);  // TD, SEQ, 4 metadata, FRAME
  }
}

TEST(Av1Robustness, TruncatedAndCorruptInputsDoNotCrash) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.obu", &es)) GTEST_SKIP() << "es_av1.obu missing";
  std::mt19937 rng(2024);
  // truncations at various points
  for (int iter = 0; iter < 40; ++iter) {
    size_t len = rng() % es.size();
    std::vector<uint8_t> cut(es.begin(), es.begin() + long(len));
    Av1Parser p;
    std::vector<Av1Picture> pics = parseAll(cut, 1 + rng() % 500, &p);
    EXPECT_LE(pics.size(), 74u);
  }
  // random byte corruption
  for (int iter = 0; iter < 60; ++iter) {
    std::vector<uint8_t> bad = es;
    size_t nMut = 1 + rng() % 40;
    for (size_t k = 0; k < nMut; ++k) bad[rng() % bad.size()] = uint8_t(rng());
    Av1Parser p;
    size_t chunk = 1 + rng() % 4096;
    std::vector<Av1Picture> pics = parseAll(bad, chunk, &p);
    for (const auto& pic : pics) {
      EXPECT_LE(pic.info.qpMin, 255);
      EXPECT_GE(pic.info.sizeBytes, 0);
    }
  }
  // pure random bytes in all three formats
  for (int iter = 0; iter < 30; ++iter) {
    std::vector<uint8_t> rnd(rng() % 5000);
    for (auto& b : rnd) b = uint8_t(rng());
    for (StreamFormat f : {StreamFormat::Av1LowOverhead, StreamFormat::Av1AnnexB, StreamFormat::Ivf, StreamFormat::Unknown}) {
      Av1Parser p;
      if (f != StreamFormat::Unknown) p.setFormat(f);
      parseAll(rnd, 1 + rng() % 300, &p);
    }
  }
  // IVF with a bogus frame size and a truncated header
  {
    std::vector<uint8_t> ivf;
    if (loadFile("es_av1.ivf", &ivf)) {
      std::vector<uint8_t> bad = ivf;
      bad[32] = 0xFF; bad[33] = 0xFF; bad[34] = 0xFF; bad[35] = 0x7F;  // huge frame size
      Av1Parser p;
      parseAll(bad, 0, &p);
      EXPECT_GT(p.parseErrorCount(), 0);
      std::vector<uint8_t> shortHdr(ivf.begin(), ivf.begin() + 20);
      Av1Parser p2;
      parseAll(shortHdr, 0, &p2);
      EXPECT_GT(p2.parseErrorCount(), 0);
    }
  }
  // frame header without sequence header, orphan tile group, redundant frame header
  {
    const uint8_t noSeq[] = {0x12, 0x00, 0x32, 0x02, 0x10, 0x00, 0x22, 0x01, 0x00, 0x3A, 0x01, 0x00};
    Av1Parser p;
    p.setFormat(StreamFormat::Av1LowOverhead);
    p.feed(noSeq, sizeof(noSeq));
    p.flush();
    EXPECT_GT(p.parseErrorCount(), 0);
    EXPECT_EQ(p.pendingPictureCount(), 0u);
  }
}

TEST(Av1Robustness, ResetAndReuse) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.obu", &es)) GTEST_SKIP() << "es_av1.obu missing";
  Av1Parser p;
  std::vector<Av1Picture> a = parseAll(es, 0, &p);
  p.reset();
  EXPECT_EQ(p.temporalUnitCount(), 0);
  EXPECT_EQ(p.sequenceHeader(), nullptr);
  std::vector<Av1Picture> b = parseAll(es, 1000, &p);
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i) EXPECT_EQ(a[i].info.toJson(), b[i].info.toJson()) << i;
}
