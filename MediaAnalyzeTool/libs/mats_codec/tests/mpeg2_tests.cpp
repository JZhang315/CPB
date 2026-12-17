#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/core/BitReader.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

std::vector<Mpeg2Picture> parseAll(const std::vector<uint8_t>& es, size_t chunk, Mpeg2VideoParser* parserOut = nullptr) {
  Mpeg2VideoParser local;
  Mpeg2VideoParser& p = parserOut ? *parserOut : local;
  std::vector<Mpeg2Picture> pics;
  for (size_t pos = 0; pos < es.size(); pos += chunk) {
    size_t n = std::min(chunk, es.size() - pos);
    p.feed(es.data() + pos, n);
    Mpeg2Picture pic;
    while (p.popPicture(&pic)) pics.push_back(pic);
  }
  p.flush();
  Mpeg2Picture pic;
  while (p.popPicture(&pic)) pics.push_back(pic);
  return pics;
}

// Appends a start code unit (00 00 01 <code> + payload bytes of the writer, byte aligned).
void appendUnit(std::vector<uint8_t>& out, uint8_t code, BitWriter& bw) {
  bw.byteAlign();
  out.push_back(0);
  out.push_back(0);
  out.push_back(1);
  out.push_back(code);
  std::vector<uint8_t> d = bw.take();
  out.insert(out.end(), d.begin(), d.end());
}

void appendSequenceHeader(std::vector<uint8_t>& out, int w, int h, int ar, int fr) {
  BitWriter bw;
  bw.u(12, uint64_t(w));
  bw.u(12, uint64_t(h));
  bw.u(4, uint64_t(ar));
  bw.u(4, uint64_t(fr));
  bw.u(18, 0x3FFFF);
  bw.u(1, 1);
  bw.u(10, 20);
  bw.u(1, 0);
  bw.u(1, 0);
  bw.u(1, 0);
  appendUnit(out, 0xB3, bw);
}

void appendSequenceExtension(std::vector<uint8_t>& out, bool progressive) {
  BitWriter bw;
  bw.u(4, 1);
  bw.u(8, 0x48);  // Main@Main
  bw.u(1, progressive ? 1 : 0);
  bw.u(2, 1);     // 4:2:0
  bw.u(2, 0);
  bw.u(2, 0);
  bw.u(12, 0);
  bw.u(1, 1);
  bw.u(8, 0);
  bw.u(1, 0);
  bw.u(2, 0);
  bw.u(5, 0);
  appendUnit(out, 0xB5, bw);
}

void appendGop(std::vector<uint8_t>& out, bool closed) {
  BitWriter bw;
  bw.u(1, 0);
  bw.u(5, 0);
  bw.u(6, 0);
  bw.u(1, 1);
  bw.u(6, 0);
  bw.u(6, 0);
  bw.u(1, closed ? 1 : 0);
  bw.u(1, 0);
  appendUnit(out, 0xB8, bw);
}

void appendPictureHeader(std::vector<uint8_t>& out, int tr, int type) {
  BitWriter bw;
  bw.u(10, uint64_t(tr));
  bw.u(3, uint64_t(type));
  bw.u(16, 0xFFFF);
  if (type == 2 || type == 3) {
    bw.u(1, 0);
    bw.u(3, 1);
  }
  if (type == 3) {
    bw.u(1, 0);
    bw.u(3, 1);
  }
  bw.u(1, 0);  // extra_bit_picture
  appendUnit(out, 0x00, bw);
}

void appendPictureCodingExtension(std::vector<uint8_t>& out, int structure) {
  BitWriter bw;
  bw.u(4, 8);
  bw.u(16, 0xFFFF);  // f_codes
  bw.u(2, 0);        // intra_dc_precision
  bw.u(2, uint64_t(structure));
  bw.u(1, 0);  // top_field_first
  bw.u(1, structure == 3 ? 1 : 0);  // frame_pred_frame_dct
  bw.u(1, 0);  // concealment_motion_vectors
  bw.u(1, 0);  // q_scale_type
  bw.u(1, 0);  // intra_vlc_format
  bw.u(1, 0);  // alternate_scan
  bw.u(1, 0);  // repeat_first_field
  bw.u(1, 1);  // chroma_420_type
  bw.u(1, structure == 3 ? 1 : 0);  // progressive_frame
  bw.u(1, 0);  // composite_display_flag
  appendUnit(out, 0xB5, bw);
}

void appendSlice(std::vector<uint8_t>& out, int row, int qscale) {
  BitWriter bw;
  bw.u(5, uint64_t(qscale));
  bw.u(1, 0);  // extra_bit_slice
  bw.u(8, 0xA5);
  bw.u(8, 0x5A);
  bw.u(8, 0x81);
  appendUnit(out, uint8_t(row), bw);
}

}  // namespace

TEST(Mpeg2, ParseTestStreamBasics) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  Mpeg2VideoParser parser;
  std::vector<Mpeg2Picture> pics = parseAll(es, es.size(), &parser);
  ASSERT_EQ(pics.size(), 100u);
  EXPECT_EQ(parser.pictureCount(), 100);
  EXPECT_EQ(parser.codedPictureCount(), 100);
  EXPECT_FALSE(parser.isMpeg1());
  EXPECT_EQ(parser.sequenceHeaderCount(), 7);
  EXPECT_EQ(parser.gopHeaderCount(), 7);
  EXPECT_EQ(parser.parseErrorCount(), 0);
  EXPECT_EQ(parser.width(), 640);
  EXPECT_EQ(parser.height(), 360);
  EXPECT_DOUBLE_EQ(parser.frameRate(), 25.0);
  ASSERT_NE(parser.sequenceHeader(), nullptr);
  ASSERT_NE(parser.sequenceExtension(), nullptr);
  EXPECT_EQ(parser.sequenceExtension()->profileLevelString(), "Main@Main");
  EXPECT_EQ(parser.sequenceExtension()->profileAndLevelIndication, 0x48);
  EXPECT_TRUE(parser.sequenceExtension()->progressiveSequence);
  EXPECT_EQ(parser.sequenceExtension()->chromaFormat, 1);
  EXPECT_EQ(parser.sequenceHeader()->aspectRatioInformation, 3);
  EXPECT_EQ(parser.sequenceHeader()->frameRateCode, 3);
  EXPECT_EQ(parser.sequenceHeader()->bitRateValue, 0x3FFFFu);
  EXPECT_TRUE(parser.bitRateVariable());
  EXPECT_EQ(parser.bitRateBps(), 0);
  EXPECT_EQ(parser.sequenceHeader()->vbvBufferSizeValue, 35);
  EXPECT_EQ(parser.vbvBufferSizeBits(), 35 * 16 * 1024);
  EXPECT_FALSE(parser.sequenceHeader()->loadIntraQuantiserMatrix);

  int i = 0, p = 0, b = 0;
  int64_t totalBytes = 0;
  int64_t prevEnd = 0;
  for (size_t k = 0; k < pics.size(); ++k) {
    const PictureInfo& info = pics[k].info;
    switch (info.type) {
      case PictureType::I: ++i; break;
      case PictureType::P: ++p; break;
      case PictureType::B: ++b; break;
      default: break;
    }
    EXPECT_EQ(info.decodeIndex, int64_t(k));
    EXPECT_EQ(info.sliceCount, 23) << k;
    EXPECT_EQ(pics[k].sliceCount, 23);
    EXPECT_EQ(info.fieldStructure, FieldStructure::Frame);
    EXPECT_TRUE(pics[k].hasCodingExt);
    EXPECT_EQ(pics[k].codingExt.pictureStructure, 3);
    EXPECT_EQ(info.width, 640);
    EXPECT_EQ(info.height, 360);
    EXPECT_GE(info.qpMin, 1);
    EXPECT_LE(info.qpMax, 31);
    EXPECT_GE(info.qpAvg, double(info.qpMin));
    EXPECT_LE(info.qpAvg, double(info.qpMax));
    EXPECT_EQ(info.byteOffset, prevEnd) << k;
    EXPECT_GT(info.sizeBytes, 0);
    prevEnd = info.byteOffset + info.sizeBytes;
    totalBytes += info.sizeBytes;
    EXPECT_EQ(info.isKeyFrame, info.type == PictureType::I);
    EXPECT_EQ(info.isReference, info.type != PictureType::B);
    EXPECT_TRUE(info.pocValid);
    EXPECT_EQ(info.parseErrors, 0);
    EXPECT_FALSE(info.hasCcData);
    EXPECT_FALSE(info.hasSei);
    EXPECT_TRUE(pics[k].codingExt.progressiveFrame);
    EXPECT_TRUE(pics[k].codingExt.framePredFrameDct);
  }
  EXPECT_EQ(i, 7);
  EXPECT_EQ(p, 27);
  EXPECT_EQ(b, 66);
  EXPECT_EQ(totalBytes, int64_t(es.size()));
  // first AU: sequence header + extension + GOP + picture header + coding extension + 23 slices
  EXPECT_EQ(pics[0].info.byteOffset, 0);
  EXPECT_EQ(pics[0].info.nalCount, 5 + 23);
  EXPECT_TRUE(pics[0].sequenceHeaderBefore);
  EXPECT_TRUE(pics[0].gopHeaderBefore);
  EXPECT_TRUE(pics[0].gop.closedGop);
  EXPECT_TRUE(pics[0].info.flags & kPicClosedGopStart);
  EXPECT_FALSE(pics[0].info.flags & kPicOpenGopStart);
  EXPECT_EQ(pics[0].gop.timeCodeString(), "00:00:00:00");
  EXPECT_EQ(pics[0].info.codecTypeName, "I (closed GOP)");
  EXPECT_EQ(pics[0].header.vbvDelay, 0xFFFF);
  EXPECT_LE(pics[0].info.qpMin, 4);  // first slice quantiser_scale_code of the first picture is 4
  EXPECT_GE(pics[0].info.qpMax, 4);
  // second GOP starts at decode index 13 (first GOP has 13 frames: 15 minus the two leading B frames)
  EXPECT_TRUE(pics[13].gopHeaderBefore);
  EXPECT_EQ(pics[13].info.type, PictureType::I);
  EXPECT_FALSE(pics[13].gop.closedGop);
  EXPECT_TRUE(pics[13].info.flags & kPicOpenGopStart);
  EXPECT_EQ(pics[13].gop.timeCodeString(), "00:00:00:13");
  // first GOP has no leading B frames: decode order I P B B P B B ...
  EXPECT_EQ(pics[1].info.type, PictureType::P);
  EXPECT_EQ(pics[2].info.type, PictureType::B);
  EXPECT_EQ(pics[3].info.type, PictureType::B);
  EXPECT_EQ(pics[4].info.type, PictureType::P);
  EXPECT_FALSE(pics[1].gopHeaderBefore);
  EXPECT_FALSE(pics[1].sequenceHeaderBefore);
  EXPECT_EQ(pics[1].info.nalCount, 2 + 23);
}

TEST(Mpeg2, DisplayOrderConsistent) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  std::vector<Mpeg2Picture> pics = parseAll(es, es.size());
  ASSERT_EQ(pics.size(), 100u);
  // temporal references inside each GOP form a permutation of 0..n-1
  size_t gopStart = 0;
  int gops = 0;
  for (size_t k = 1; k <= pics.size(); ++k) {
    if (k == pics.size() || pics[k].gopHeaderBefore) {
      std::vector<int> trs;
      for (size_t m = gopStart; m < k; ++m) trs.push_back(pics[m].header.temporalReference);
      std::sort(trs.begin(), trs.end());
      for (size_t m = 0; m < trs.size(); ++m) EXPECT_EQ(trs[m], int(m)) << "gop " << gops;
      gopStart = k;
      ++gops;
    }
  }
  EXPECT_EQ(gops, 7);
  // display indices over the whole stream are a permutation of 0..99
  std::vector<int64_t> disp;
  for (const auto& p : pics) disp.push_back(p.info.displayIndex);
  std::sort(disp.begin(), disp.end());
  for (size_t m = 0; m < disp.size(); ++m) EXPECT_EQ(disp[m], int64_t(m));
  // I/P pictures are displayed after the B pictures coded after them
  EXPECT_EQ(pics[0].info.displayIndex, 0);
  EXPECT_EQ(pics[1].info.displayIndex, 3);  // P with temporal_reference 3
  EXPECT_EQ(pics[2].info.displayIndex, 1);
  EXPECT_EQ(pics[13].info.displayIndex, 15);  // I of the second GOP (tr 2 + base 13)
}

TEST(Mpeg2, ChunkedFeedingMatchesOneShot) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  std::vector<Mpeg2Picture> ref = parseAll(es, es.size());
  ASSERT_EQ(ref.size(), 100u);
  const size_t chunks[] = {1, 7, 188, 4096};
  for (size_t cs : chunks) {
    std::vector<Mpeg2Picture> pics = parseAll(es, cs);
    ASSERT_EQ(pics.size(), ref.size()) << "chunk " << cs;
    for (size_t k = 0; k < pics.size(); ++k) {
      const PictureInfo& a = pics[k].info;
      const PictureInfo& b = ref[k].info;
      ASSERT_EQ(a.type, b.type) << cs << " " << k;
      ASSERT_EQ(a.byteOffset, b.byteOffset) << cs << " " << k;
      ASSERT_EQ(a.sizeBytes, b.sizeBytes) << cs << " " << k;
      ASSERT_EQ(a.sliceCount, b.sliceCount) << cs << " " << k;
      ASSERT_EQ(a.nalCount, b.nalCount) << cs << " " << k;
      ASSERT_EQ(a.qpMin, b.qpMin);
      ASSERT_EQ(a.qpMax, b.qpMax);
      ASSERT_DOUBLE_EQ(a.qpAvg, b.qpAvg);
      ASSERT_EQ(a.displayIndex, b.displayIndex);
      ASSERT_EQ(a.poc, b.poc);
      ASSERT_EQ(a.flags, b.flags);
    }
  }
}

TEST(Mpeg2, HeadersJsonAndEncoderParameters) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  Mpeg2VideoParser parser;
  parseAll(es, 65536, &parser);
  Json j = parser.headersJson();
  EXPECT_TRUE(j.contains("sequence_header"));
  EXPECT_TRUE(j.contains("sequence_extension"));
  EXPECT_TRUE(j.contains("gop_header"));
  EXPECT_TRUE(j.contains("last_picture_header"));
  EXPECT_TRUE(j.contains("last_picture_coding_extension"));
  EXPECT_FALSE(j.contains("sequence_display_extension"));
  EXPECT_EQ(j["sequence_header"]["horizontal_size_value"].asInt(), 640);
  EXPECT_EQ(j["standard"].asString(), "MPEG-2 Video");
  NameValueList params;
  parser.encoderParameters(&params);
  bool foundProfile = false, foundRes = false, foundFps = false;
  for (const auto& kv : params) {
    if (kv.first == "Profile / Level") { foundProfile = true; EXPECT_EQ(kv.second, "Main@Main"); }
    if (kv.first == "Resolution") { foundRes = true; EXPECT_EQ(kv.second, "640x360"); }
    if (kv.first == "Frame rate") { foundFps = true; EXPECT_EQ(kv.second, "25 fps"); }
    if (kv.first == "Aspect ratio") { EXPECT_EQ(kv.second, "16:9"); }
  }
  EXPECT_TRUE(foundProfile);
  EXPECT_TRUE(foundRes);
  EXPECT_TRUE(foundFps);
  std::string dump = j.dump();
  EXPECT_FALSE(dump.empty());
}

TEST(Mpeg2, OneShotParsersOnStreamBytes) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  ASSERT_GE(es.size(), 64u);
  ASSERT_EQ(es[3], 0xB3);
  Mpeg2SequenceHeader sh;
  EXPECT_TRUE(parseMpeg2SequenceHeader(es.data() + 4, 12, &sh));
  EXPECT_EQ(sh.horizontalSizeValue, 640);
  EXPECT_EQ(sh.verticalSizeValue, 360);
  EXPECT_TRUE(sh.markerBit);
  EXPECT_FALSE(parseMpeg2SequenceHeader(es.data() + 4, 5, &sh));  // truncated
  EXPECT_FALSE(sh.valid);
  // extension follows at offset 12
  ASSERT_EQ(es[15], 0xB5);
  Mpeg2SequenceExtension ext;
  EXPECT_TRUE(parseMpeg2SequenceExtension(es.data() + 16, 6, &ext));
  EXPECT_EQ(ext.profile, 4);
  EXPECT_EQ(ext.level, 8);
  EXPECT_EQ(mpeg2ExtensionIdentifier(es.data() + 16, 6), 1);
  EXPECT_FALSE(parseMpeg2SequenceExtension(es.data() + 16, 3, &ext));
  // GOP at offset 22
  ASSERT_EQ(es[25], 0xB8);
  Mpeg2GopHeader gop;
  EXPECT_TRUE(parseMpeg2GopHeader(es.data() + 26, 4, &gop));
  EXPECT_TRUE(gop.closedGop);
  EXPECT_FALSE(gop.brokenLink);
  EXPECT_FALSE(parseMpeg2GopHeader(es.data() + 26, 3, &gop));
  // picture header at offset 30
  ASSERT_EQ(es[33], 0x00);
  Mpeg2PictureHeader ph;
  EXPECT_TRUE(parseMpeg2PictureHeader(es.data() + 34, 8, &ph));
  EXPECT_EQ(ph.pictureCodingType, 1);
  EXPECT_EQ(ph.temporalReference, 0);
  EXPECT_EQ(ph.vbvDelay, 0xFFFF);
  EXPECT_FALSE(parseMpeg2PictureHeader(es.data() + 34, 2, &ph));
  // table helpers
  EXPECT_EQ(mpeg2ProfileLevelString(0x48), "Main@Main");
  EXPECT_EQ(mpeg2ProfileLevelString(0x44), "Main@High");
  EXPECT_EQ(mpeg2ProfileLevelString(0x82), "4:2:2@High");
  EXPECT_EQ(mpeg2ProfileLevelString(0x8D), "Multi-view@Main");
  EXPECT_NEAR(mpeg2FrameRate(4), 29.97, 0.001);
  EXPECT_DOUBLE_EQ(mpeg2FrameRate(3, 1, 0), 50.0);
  EXPECT_DOUBLE_EQ(mpeg2FrameRate(0), 0.0);
  EXPECT_STREQ(mpeg2AspectRatioName(2), "4:3");
  EXPECT_EQ(mpeg2QuantiserScale(4, false), 8);
  EXPECT_EQ(mpeg2QuantiserScale(31, true), 112);
  EXPECT_DOUBLE_EQ(mpeg1PelAspectRatio(1), 1.0);
  EXPECT_DOUBLE_EQ(mpeg1PelAspectRatio(0), 0.0);
  Mpeg2UserData ud;
  const uint8_t ga94[] = {'G', 'A', '9', '4', 0x03, 0x42, 0xFF, 0xFC, 0x80, 0x80, 0xFD, 0x80, 0x80};
  EXPECT_TRUE(parseMpeg2UserData(ga94, sizeof(ga94), &ud));
  EXPECT_TRUE(ud.atscA53);
  EXPECT_TRUE(ud.hasCcData());
  EXPECT_EQ(ud.cc.ccCount, 2);
  EXPECT_EQ(ud.cc.cc608Count, 2);
  const uint8_t txt[] = "MATS test encoder v1.0";
  EXPECT_TRUE(parseMpeg2UserData(txt, sizeof(txt) - 1, &ud));
  EXPECT_EQ(ud.text, "MATS test encoder v1.0");
  EXPECT_FALSE(ud.hasCcData());
  const uint8_t dvd[] = {0x43, 0x43, 0x01, 0xF8, 0x8F, 0xFF, 0x80, 0x80, 0xFE, 0x80, 0x80};
  EXPECT_TRUE(parseMpeg2UserData(dvd, sizeof(dvd), &ud));
  EXPECT_TRUE(ud.dvdCaptions);
  EXPECT_TRUE(ud.hasCcData());
  const uint8_t scte20[] = {0x03, 0x01, 0x10, 0x00, 0x00};
  EXPECT_TRUE(parseMpeg2UserData(scte20, sizeof(scte20), &ud));
  EXPECT_TRUE(ud.scte20);
  EXPECT_EQ(ud.cc.ccCount, 2);
}

TEST(Mpeg2, HandBuiltMpeg1Stream) {
  std::vector<uint8_t> es;
  appendSequenceHeader(es, 352, 288, 1, 3);
  appendGop(es, true);
  appendPictureHeader(es, 0, 1);
  appendSlice(es, 1, 10);
  appendSlice(es, 2, 12);
  // user data with an encoder signature
  {
    BitWriter bw;
    const char* text = "MATS encoder 1.2";
    for (const char* c = text; *c; ++c) bw.u(8, uint64_t(uint8_t(*c)));
    appendUnit(es, 0xB2, bw);
  }
  appendPictureHeader(es, 1, 2);
  appendSlice(es, 1, 20);
  es.insert(es.end(), {0x00, 0x00, 0x01, 0xB7});  // sequence_end_code
  Mpeg2VideoParser parser;
  std::vector<Mpeg2Picture> pics = parseAll(es, 5, &parser);
  ASSERT_EQ(pics.size(), 2u);
  EXPECT_TRUE(parser.isMpeg1());
  EXPECT_EQ(parser.width(), 352);
  EXPECT_EQ(parser.height(), 288);
  EXPECT_DOUBLE_EQ(parser.frameRate(), 25.0);
  EXPECT_EQ(parser.sequenceExtension(), nullptr);
  EXPECT_EQ(pics[0].info.type, PictureType::I);
  EXPECT_EQ(pics[0].info.sliceCount, 2);
  EXPECT_EQ(pics[0].info.qpMin, 10);
  EXPECT_EQ(pics[0].info.qpMax, 12);
  EXPECT_DOUBLE_EQ(pics[0].info.qpAvg, 11.0);
  EXPECT_DOUBLE_EQ(pics[0].quantiserScaleAvg, 11.0);  // MPEG-1: quantiser_scale = code
  EXPECT_FALSE(pics[0].hasCodingExt);
  EXPECT_EQ(pics[0].info.fieldStructure, FieldStructure::Frame);
  EXPECT_TRUE(pics[0].info.flags & kPicClosedGopStart);
  EXPECT_TRUE(pics[0].info.hasSei);  // user data
  EXPECT_EQ(pics[0].userDataCount, 1);
  EXPECT_EQ(pics[0].userData.text, "MATS encoder 1.2");
  EXPECT_EQ(pics[0].info.byteOffset, 0);
  EXPECT_EQ(pics[1].info.type, PictureType::P);
  EXPECT_EQ(pics[1].info.displayIndex, 1);
  EXPECT_EQ(pics[1].info.sizeBytes + pics[0].info.sizeBytes, int64_t(es.size()));  // seq end attached to last picture
  EXPECT_TRUE(parser.encoderInfo().present);
  EXPECT_EQ(parser.encoderInfo().text, "MATS encoder 1.2");
  EXPECT_EQ(parser.parseErrorCount(), 0);
  Json j = parser.headersJson();
  EXPECT_EQ(j["standard"].asString(), "MPEG-1 Video");
  NameValueList params;
  parser.encoderParameters(&params);
  ASSERT_FALSE(params.empty());
  EXPECT_EQ(params[0].first, "Video standard");
  EXPECT_NE(params[0].second.find("MPEG-1"), std::string::npos);
}

TEST(Mpeg2, FieldPairingAndErrors) {
  std::vector<uint8_t> es;
  appendSequenceHeader(es, 720, 576, 2, 3);
  appendSequenceExtension(es, false);
  appendGop(es, true);
  // frame 0: top field (I) + bottom field (I)
  appendPictureHeader(es, 0, 1);
  appendPictureCodingExtension(es, 1);
  appendSlice(es, 1, 8);
  appendPictureHeader(es, 0, 1);
  appendPictureCodingExtension(es, 2);
  appendSlice(es, 1, 9);
  // frame 1: lone top field (P) followed by a frame picture (P) -> not paired
  appendPictureHeader(es, 1, 2);
  appendPictureCodingExtension(es, 1);
  appendSlice(es, 1, 10);
  appendPictureHeader(es, 2, 2);
  appendPictureCodingExtension(es, 3);
  appendSlice(es, 1, 11);
  // a slice outside any picture (after a sequence end) -> parse error
  es.insert(es.end(), {0x00, 0x00, 0x01, 0xB7});
  appendSlice(es, 1, 5);
  Mpeg2VideoParser parser;
  std::vector<Mpeg2Picture> pics = parseAll(es, es.size(), &parser);
  ASSERT_EQ(pics.size(), 3u);
  EXPECT_FALSE(parser.isMpeg1());
  EXPECT_EQ(pics[0].info.fieldStructure, FieldStructure::FieldPair);
  EXPECT_TRUE(pics[0].isFieldPair);
  EXPECT_EQ(pics[0].info.type, PictureType::I);
  EXPECT_EQ(pics[0].info.sliceCount, 2);
  EXPECT_EQ(pics[0].info.qpMin, 8);
  EXPECT_EQ(pics[0].info.qpMax, 9);
  EXPECT_TRUE(pics[0].info.flags & kPicTopFieldFirst);
  EXPECT_EQ(pics[0].codingExt.pictureStructure, 1);
  EXPECT_EQ(pics[0].secondFieldCodingExt.pictureStructure, 2);
  EXPECT_NE(pics[0].info.codecTypeName.find("field pair"), std::string::npos);
  EXPECT_EQ(pics[1].info.fieldStructure, FieldStructure::TopField);
  EXPECT_EQ(pics[1].info.type, PictureType::P);
  EXPECT_EQ(pics[1].info.sliceCount, 1);
  EXPECT_EQ(pics[2].info.fieldStructure, FieldStructure::Frame);
  EXPECT_EQ(pics[2].info.displayIndex, 2);
  EXPECT_GE(parser.parseErrorCount(), 1);
  int64_t total = 0;
  for (const auto& p : pics) total += p.info.sizeBytes;
  EXPECT_LE(total, int64_t(es.size()));
  EXPECT_EQ(parser.sequenceExtension()->progressiveSequence, false);
  NameValueList params;
  parser.encoderParameters(&params);
  bool scan = false;
  for (const auto& kv : params)
    if (kv.first == "Scan type") { scan = true; EXPECT_EQ(kv.second, "interlaced"); }
  EXPECT_TRUE(scan);
}

TEST(Mpeg2, TruncatedAndFuzzedInputNeverCrashes) {
  std::vector<uint8_t> es;
  bool haveFile = loadFile("es_mpeg2.m2v", &es);
  std::mt19937 rng(777);
  for (int iter = 0; iter < 150; ++iter) {
    std::vector<uint8_t> buf;
    if (haveFile && (iter % 2) == 0) {
      size_t len = 1 + rng() % std::min<size_t>(es.size(), 70000);
      buf.assign(es.begin(), es.begin() + long(len));
      int flips = int(rng() % 40);
      for (int f = 0; f < flips; ++f) buf[rng() % buf.size()] = uint8_t(rng());
    } else {
      size_t len = rng() % 5000;
      buf.resize(len);
      for (auto& b : buf) {
        int r = int(rng() % 10);
        b = r < 5 ? uint8_t(rng() % 3) : (r < 7 ? uint8_t(0xB0 + rng() % 9) : uint8_t(rng()));
      }
    }
    Mpeg2VideoParser parser;
    size_t pos = 0;
    while (pos < buf.size()) {
      size_t n = 1 + rng() % 500;
      if (pos + n > buf.size()) n = buf.size() - pos;
      parser.feed(buf.data() + pos, n);
      pos += n;
      Mpeg2Picture pic;
      while (parser.popPicture(&pic)) {
        (void)pic.toJson();
      }
    }
    parser.flush();
    Mpeg2Picture pic;
    while (parser.popPicture(&pic)) {
    }
    (void)parser.headersJson();
    NameValueList params;
    parser.encoderParameters(&params);
  }
  // one-shot parsers with truncated inputs
  const uint8_t junk[16] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
  for (size_t n = 0; n <= sizeof(junk); ++n) {
    Mpeg2SequenceHeader sh; parseMpeg2SequenceHeader(junk, n, &sh);
    Mpeg2SequenceExtension se; parseMpeg2SequenceExtension(junk, n, &se);
    Mpeg2SequenceDisplayExtension sd; parseMpeg2SequenceDisplayExtension(junk, n, &sd);
    Mpeg2SequenceScalableExtension ss; parseMpeg2SequenceScalableExtension(junk, n, &ss);
    Mpeg2GopHeader g; parseMpeg2GopHeader(junk, n, &g);
    Mpeg2PictureHeader ph; parseMpeg2PictureHeader(junk, n, &ph);
    Mpeg2PictureCodingExtension pce; parseMpeg2PictureCodingExtension(junk, n, &pce);
    Mpeg2QuantMatrixExtension qm; parseMpeg2QuantMatrixExtension(junk, n, &qm);
    Mpeg2PictureDisplayExtension pd; parseMpeg2PictureDisplayExtension(junk, n, true, pce, &pd);
    Mpeg2CopyrightExtension ce; parseMpeg2CopyrightExtension(junk, n, &ce);
    Mpeg2UserData ud; parseMpeg2UserData(junk, n, &ud);
  }
  EXPECT_FALSE(parseMpeg2SequenceHeader(nullptr, 0, nullptr));
}
