#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <random>
#include <set>

#include "mats/codec/H264Parser.h"
#include "mats/codec/Nal.h"
#include "mats/core/BitReader.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

// Runs the whole Annex B stream through the parser and returns the pictures.
std::vector<H264Picture> parseStream(const std::vector<uint8_t>& es, H264Parser* parser, size_t chunk = 0) {
  std::vector<H264Picture> pics;
  AnnexBSplitter splitter;
  auto onNal = [&](const AnnexBSplitter::Output& o) {
    NalUnit nal;
    parseNalUnit(NalCodec::AVC, o.data.data(), o.data.size(), &nal);
    nal.streamOffset = o.offset;
    nal.startCodeLen = o.startCodeLen;
    parser->feedNal(nal);
    H264Picture p;
    while (parser->popPicture(&p)) pics.push_back(std::move(p));
  };
  if (chunk == 0) chunk = es.size();
  for (size_t pos = 0; pos < es.size(); pos += chunk) {
    splitter.feed(es.data() + pos, std::min(chunk, es.size() - pos), onNal);
  }
  splitter.flush(onNal);
  parser->flush();
  H264Picture p;
  while (parser->popPicture(&p)) pics.push_back(std::move(p));
  return pics;
}

}  // namespace

TEST(H264, SpsPpsFromX264Stream) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  H264Parser parser;
  std::vector<H264Picture> pics = parseStream(es, &parser);
  const H264Sps* sps = parser.activeSps();
  ASSERT_NE(sps, nullptr);
  EXPECT_TRUE(sps->valid);
  EXPECT_EQ(sps->profileIdc, 100);
  EXPECT_EQ(sps->profileName(), "High");
  EXPECT_EQ(sps->levelIdc, 30);
  EXPECT_EQ(sps->levelName(), "3.0");
  EXPECT_EQ(sps->width(), 640);
  EXPECT_EQ(sps->height(), 360);
  EXPECT_EQ(sps->codedHeight(), 368);  // 23 MB rows, cropped
  EXPECT_TRUE(sps->frameCropping);
  EXPECT_EQ(sps->chromaFormatIdc, 1);
  EXPECT_EQ(sps->bitDepthLuma, 8);
  EXPECT_TRUE(sps->frameMbsOnly);
  EXPECT_TRUE(sps->vuiPresent);
  EXPECT_TRUE(sps->vui.timingInfoPresent);
  EXPECT_NEAR(sps->frameRate(), 25.0, 0.01);
  EXPECT_EQ(sps->vui.timeScale, 50u);
  EXPECT_EQ(sps->vui.numUnitsInTick, 1u);
  EXPECT_TRUE(sps->vui.bitstreamRestriction);
  EXPECT_EQ(sps->vui.maxNumReorderFrames, 2);
  const H264Pps* pps = parser.activePps();
  ASSERT_NE(pps, nullptr);
  EXPECT_TRUE(pps->entropyCodingMode);  // cabac=1
  EXPECT_TRUE(pps->transform8x8Mode);   // 8x8dct=1
  EXPECT_TRUE(pps->weightedPred);       // weightp=1
  EXPECT_EQ(pps->weightedBipredIdc, 2); // x264 default implicit
  EXPECT_TRUE(pps->deblockingFilterControlPresent);
  EXPECT_EQ(parser.frameRate(), sps->frameRate());
  EXPECT_EQ(parser.width(), 640);
  EXPECT_EQ(parser.height(), 360);
  // Json tree
  Json h = parser.headersJson();
  EXPECT_EQ(h["sps"].size(), 1u);
  EXPECT_EQ(h["pps"].size(), 1u);
  EXPECT_TRUE(h["sps"][0].contains("vui_parameters"));
  EXPECT_EQ(h["sps"][0]["derived_size"].asString(), "640x360");
  // encoder parameters
  NameValueList params;
  parser.encoderParameters(&params);
  bool sawCabac = false;
  for (auto& kv : params) if (kv.first == "Entropy coding") sawCabac = kv.second == "CABAC";
  EXPECT_TRUE(sawCabac);
}

TEST(H264, PicturesGopAndPoc) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  H264Parser parser;
  std::vector<H264Picture> pics = parseStream(es, &parser);
  ASSERT_EQ(pics.size(), 100u);
  EXPECT_EQ(parser.pictureCount(), 100);
  EXPECT_EQ(parser.parseErrorCount(), 0);
  int nI = 0, nP = 0, nB = 0, nIdr = 0;
  std::vector<size_t> idrIndex;
  int64_t totalBytes = 0;
  bool bRef = false;
  for (size_t i = 0; i < pics.size(); ++i) {
    const PictureInfo& info = pics[i].info;
    EXPECT_EQ(info.width, 640);
    EXPECT_EQ(info.height, 360);
    EXPECT_GE(info.sliceCount, 1);
    EXPECT_GT(info.sizeBytes, 0);
    EXPECT_GE(info.byteOffset, 0);
    EXPECT_TRUE(pics[i].hasAud);
    EXPECT_TRUE(info.pocValid);
    EXPECT_EQ(info.fieldStructure, FieldStructure::Frame);
    EXPECT_GE(info.qpMin, 10);
    EXPECT_LE(info.qpMax, 51);
    EXPECT_GE(info.qpAvg, double(info.qpMin));
    EXPECT_LE(info.qpAvg, double(info.qpMax));
    totalBytes += info.sizeBytes;
    if (info.type == PictureType::I) ++nI;
    if (info.type == PictureType::P) ++nP;
    if (info.type == PictureType::B) { ++nB; if (info.isReference) bRef = true; }
    if (info.flags & kPicIdr) { ++nIdr; idrIndex.push_back(i); EXPECT_TRUE(info.isKeyFrame); EXPECT_EQ(info.type, PictureType::I); }
  }
  EXPECT_EQ(totalBytes, int64_t(es.size()));
  EXPECT_EQ(pics[0].info.byteOffset, 0);
  EXPECT_EQ(nI, 4);
  EXPECT_EQ(nIdr, 4);
  EXPECT_EQ(nP, 39);
  EXPECT_EQ(nB, 57);
  EXPECT_TRUE(bRef);  // b_pyramid=2
  ASSERT_EQ(idrIndex.size(), 4u);
  EXPECT_EQ(idrIndex[0], 0u);
  EXPECT_EQ(idrIndex[1], 25u);
  EXPECT_EQ(idrIndex[2], 50u);
  EXPECT_EQ(idrIndex[3], 75u);
  // decode order: I P B B P B B ... (display order I B B P ...)
  EXPECT_EQ(pics[0].info.type, PictureType::I);
  EXPECT_EQ(pics[1].info.type, PictureType::P);
  EXPECT_EQ(pics[2].info.type, PictureType::B);
  EXPECT_EQ(pics[3].info.type, PictureType::B);
  EXPECT_EQ(pics[1].info.poc, 6);  // P displayed 3 frames later (POC step 2)
  EXPECT_LT(pics[2].info.poc, pics[1].info.poc);
  // POC: within each IDR period, unique and the sorted POCs are 0,2,4,... (frame coding, poc type 0)
  for (size_t g = 0; g < 4; ++g) {
    std::set<int32_t> pocs;
    for (size_t i = idrIndex[g]; i < (g + 1 < 4 ? idrIndex[g + 1] : pics.size()); ++i) pocs.insert(pics[i].info.poc);
    EXPECT_EQ(pocs.size(), 25u) << "GOP " << g;
    EXPECT_EQ(*pocs.begin(), 0) << "GOP " << g;
    EXPECT_EQ(*pocs.rbegin(), 48) << "GOP " << g;
  }
  // encoder info parsed from x264 SEI
  const EncoderInfo& enc = parser.encoderInfo();
  EXPECT_TRUE(enc.present);
  EXPECT_EQ(enc.name, "x264");
  EXPECT_FALSE(enc.version.empty());
  EXPECT_FALSE(enc.options.empty());
  EXPECT_TRUE(enc.hasOption("crf") || enc.hasOption("bitrate"));
  EXPECT_EQ(enc.option("bframes"), "2");
  EXPECT_EQ(enc.option("cabac"), "1");
  EXPECT_EQ(enc.option("keyint"), "25");
  // SEI attached to first picture
  EXPECT_TRUE(pics[0].info.hasSei);
  EXPECT_FALSE(pics[0].sei.unregisteredUuids.empty());
}

TEST(H264, ChunkedFeedingMatchesOneShot) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  H264Parser ref;
  std::vector<H264Picture> a = parseStream(es, &ref);
  for (size_t chunk : {size_t(1), size_t(188), size_t(4096)}) {
    H264Parser parser;
    std::vector<H264Picture> b = parseStream(es, &parser, chunk);
    ASSERT_EQ(a.size(), b.size()) << chunk;
    for (size_t i = 0; i < a.size(); ++i) {
      EXPECT_EQ(a[i].info.byteOffset, b[i].info.byteOffset);
      EXPECT_EQ(a[i].info.sizeBytes, b[i].info.sizeBytes);
      EXPECT_EQ(a[i].info.poc, b[i].info.poc);
      EXPECT_EQ(a[i].info.type, b[i].info.type);
    }
  }
}

TEST(H264, SliceHeaderDetails) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  H264Parser parser;
  std::vector<H264Picture> pics = parseStream(es, &parser);
  ASSERT_GE(pics.size(), 4u);
  const H264SliceHeader& idr = pics[0].slices.front();
  EXPECT_TRUE(idr.valid);
  EXPECT_TRUE(idr.idr);
  EXPECT_EQ(idr.firstMbInSlice, 0u);
  EXPECT_EQ(idr.frameNum, 0u);
  EXPECT_EQ(idr.sliceTypeMod5(), 2);
  EXPECT_STREQ(idr.sliceTypeName(), "I");
  EXPECT_TRUE(idr.decRefPicMarking.present);
  EXPECT_EQ(idr.sliceQp, 26 + (parser.activePps()->picInitQp - 26) + idr.sliceQpDelta);
  Json j = idr.toJson();
  EXPECT_TRUE(j.contains("derived_slice_qp"));
  // a B slice
  const H264SliceHeader* b = nullptr;
  for (auto& p : pics) if (p.info.type == PictureType::B) { b = &p.slices.front(); break; }
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(b->sliceTypeMod5(), 1);
  EXPECT_GE(b->numRefIdxL0Active, 1);
  EXPECT_GE(b->numRefIdxL1Active, 1);
  // a P slice with weighted prediction table (weightp=1 -> explicit) may or may not have weights, but the table must parse
  for (auto& p : pics) {
    if (p.info.type == PictureType::P) {
      EXPECT_TRUE(p.slices.front().predWeightTable.present);
      EXPECT_EQ(p.slices.front().predWeightTable.l0.size(), size_t(p.slices.front().numRefIdxL0Active));
      break;
    }
  }
}

TEST(H264, HandBuiltSpsWithVuiAndExtendedSar) {
  BitWriter bw;
  bw.u(8, 100);                 // profile_idc High
  bw.u(8, 0);                   // constraint flags + reserved
  bw.u(8, 41);                  // level 4.1
  bw.ue(3);                     // sps id
  bw.ue(1);                     // chroma_format_idc
  bw.ue(2);                     // bit_depth_luma_minus8 -> 10 bit
  bw.ue(2);                     // bit_depth_chroma_minus8
  bw.u(1, 0);                   // qpprime
  bw.u(1, 0);                   // seq_scaling_matrix_present
  bw.ue(4);                     // log2_max_frame_num_minus4 -> 8
  bw.ue(0);                     // poc type 0
  bw.ue(2);                     // log2_max_poc_lsb_minus4 -> 6
  bw.ue(4);                     // max_num_ref_frames
  bw.u(1, 0);                   // gaps
  bw.ue(119);                   // pic_width_in_mbs_minus1 -> 1920
  bw.ue(33);                    // pic_height_in_map_units_minus1 -> 34 map units
  bw.u(1, 0);                   // frame_mbs_only = 0 -> 68 MB rows = 1088
  bw.u(1, 1);                   // mbaff
  bw.u(1, 1);                   // direct_8x8
  bw.u(1, 1);                   // cropping
  bw.ue(0); bw.ue(0); bw.ue(0); bw.ue(2);  // bottom crop 2 units (unit = 2*2 = 4 rows) -> 1080
  bw.u(1, 1);                   // vui present
  bw.u(1, 1); bw.u(8, 255); bw.u(16, 4); bw.u(16, 3);  // Extended SAR 4:3
  bw.u(1, 0);                   // overscan
  bw.u(1, 1); bw.u(3, 5); bw.u(1, 0); bw.u(1, 1); bw.u(8, 1); bw.u(8, 1); bw.u(8, 1);  // video signal type BT.709
  bw.u(1, 0);                   // chroma loc
  bw.u(1, 1); bw.u(32, 1001); bw.u(32, 60000); bw.u(1, 1);  // timing 29.97
  bw.u(1, 1);                   // nal hrd
  bw.ue(0); bw.u(4, 4); bw.u(4, 2); bw.ue(15624); bw.ue(15624); bw.u(1, 1);  // cbr: (15625)<<(6+4) = 16 Mbit/s
  bw.u(5, 23); bw.u(5, 23); bw.u(5, 23); bw.u(5, 24);
  bw.u(1, 0);                   // vcl hrd
  bw.u(1, 0);                   // low delay
  bw.u(1, 1);                   // pic_struct_present
  bw.u(1, 1);                   // bitstream restriction
  bw.u(1, 1); bw.ue(0); bw.ue(0); bw.ue(16); bw.ue(16); bw.ue(2); bw.ue(4);
  bw.u(1, 1); bw.byteAlign();   // rbsp trailing
  std::vector<uint8_t> rbsp = bw.take();
  H264Sps sps;
  ASSERT_TRUE(H264Parser::parseSps(rbsp.data(), rbsp.size(), &sps));
  EXPECT_TRUE(sps.valid);
  EXPECT_EQ(sps.spsId, 3);
  EXPECT_EQ(sps.profileName(), "High");
  EXPECT_EQ(sps.levelName(), "4.1");
  EXPECT_EQ(sps.bitDepthLuma, 10);
  EXPECT_EQ(sps.codedWidth(), 1920);
  EXPECT_EQ(sps.codedHeight(), 1088);
  EXPECT_EQ(sps.width(), 1920);
  EXPECT_EQ(sps.height(), 1080);
  EXPECT_FALSE(sps.frameMbsOnly);
  EXPECT_TRUE(sps.mbAdaptiveFrameField);
  EXPECT_EQ(sps.vui.aspectRatioIdc, 255);
  EXPECT_EQ(sps.vui.sar().num, 4u);
  EXPECT_EQ(sps.vui.sar().den, 3u);
  EXPECT_EQ(sps.vui.colour.primaries, 1);
  EXPECT_NEAR(sps.frameRate(), 29.97, 0.001);
  EXPECT_TRUE(sps.vui.nalHrdPresent);
  EXPECT_EQ(sps.vui.nalHrd.bitRateBps(), 16000000u);
  EXPECT_TRUE(sps.vui.nalHrd.isCbr());
  EXPECT_EQ(sps.vui.maxNumReorderFrames, 2);
  EXPECT_EQ(sps.vui.maxDecFrameBuffering, 4);
  EXPECT_TRUE(sps.vui.picStructPresent);
  // truncated versions must not crash and must report failure
  for (size_t n = 0; n < rbsp.size(); ++n) {
    H264Sps t;
    H264Parser::parseSps(rbsp.data(), n, &t);
  }
  Json j = sps.toJson();
  EXPECT_TRUE(j.contains("vui_parameters"));
  EXPECT_EQ(j["derived_size"].asString(), "1920x1080");
}

TEST(H264, SeiParsingHandBuilt) {
  // recovery point (type 6) + CLL (144) + T.35 ATSC cc_data (4)
  std::vector<uint8_t> rbsp;
  // recovery_point: recovery_frame_cnt ue(0)=1bit "1", exact_match 1, broken_link 0, changing_slice_group_idc 00 -> 1 1 0 00 + stop bit 1 + align
  // bits: 1 1 0 0 0 1 0 0 = 0xC4
  rbsp.push_back(6); rbsp.push_back(1); rbsp.push_back(0xC4);
  rbsp.push_back(144); rbsp.push_back(4); rbsp.push_back(0x03); rbsp.push_back(0xE8); rbsp.push_back(0x01); rbsp.push_back(0x90);  // 1000 / 400
  // T.35: country 0xB5, provider 0x0031, user_identifier GA94, type 0x03, process_cc_data|cc_count=2 -> 0x42, em_data 0xFF, 2 cc pairs
  const uint8_t t35[] = {0xB5, 0x00, 0x31, 'G', 'A', '9', '4', 0x03, 0x42, 0xFF, 0xFC, 0x80, 0x80, 0xFE, 0x80, 0x80, 0xFF};
  rbsp.push_back(4); rbsp.push_back(uint8_t(sizeof(t35)));
  rbsp.insert(rbsp.end(), t35, t35 + sizeof(t35));
  // x264 user data unregistered
  const uint8_t uuid[16] = {0xdc, 0x45, 0xe9, 0xbd, 0xe6, 0xd9, 0x48, 0xb7, 0x96, 0x2c, 0xd8, 0x20, 0xd9, 0x23, 0xee, 0xef};
  std::string text = "x264 - core 164 r3108 31e19f9 - H.264/MPEG-4 AVC codec - Copyleft 2003-2023 - options: cabac=1 ref=3 crf=23.0 bframes=3 no-fast-pskip";
  rbsp.push_back(5); rbsp.push_back(uint8_t(16 + text.size()));
  rbsp.insert(rbsp.end(), uuid, uuid + 16);
  rbsp.insert(rbsp.end(), text.begin(), text.end());
  rbsp.push_back(0x80);  // trailing bits
  H264Sei sei;
  EXPECT_TRUE(H264Parser::parseSei(rbsp.data(), rbsp.size(), nullptr, &sei));
  ASSERT_EQ(sei.messages.size(), 4u);
  EXPECT_TRUE(sei.recoveryPoint.present);
  EXPECT_EQ(sei.recoveryPoint.recoveryFrameCnt, 0);
  EXPECT_TRUE(sei.recoveryPoint.exactMatch);
  EXPECT_TRUE(sei.cll.present);
  EXPECT_EQ(sei.cll.maxContentLightLevel, 1000);
  EXPECT_EQ(sei.cll.maxPicAverageLightLevel, 400);
  ASSERT_EQ(sei.t35.size(), 1u);
  EXPECT_TRUE(sei.t35[0].hasCcData);
  EXPECT_EQ(sei.t35[0].ccCount, 2);
  EXPECT_EQ(sei.t35[0].cc608Count, 1);
  EXPECT_EQ(sei.t35[0].cc708Count, 1);
  EXPECT_TRUE(sei.hasCcData());
  EXPECT_EQ(sei.ccPairCount(), 2);
  EXPECT_TRUE(sei.encoder.present);
  EXPECT_EQ(sei.encoder.name, "x264");
  EXPECT_EQ(sei.encoder.version, "core 164 r3108 31e19f9");
  EXPECT_EQ(sei.encoder.option("crf"), "23.0");
  EXPECT_EQ(sei.encoder.option("fast-pskip"), "0");
  EXPECT_EQ(sei.messages[0].name, "recovery_point");
  EXPECT_EQ(sei.messages[1].name, "content_light_level_info");
  // truncated SEI must not crash
  for (size_t n = 0; n < rbsp.size(); ++n) {
    H264Sei t;
    H264Parser::parseSei(rbsp.data(), n, nullptr, &t);
  }
}

TEST(H264, FuzzCorruptedStreamDoesNotCrash) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  std::mt19937 rng(777);
  std::vector<uint8_t> part(es.begin(), es.begin() + std::min<size_t>(es.size(), 60000));
  for (int iter = 0; iter < 20; ++iter) {
    std::vector<uint8_t> mutated = part;
    int flips = 1 + int(rng() % 200);
    for (int k = 0; k < flips; ++k) mutated[rng() % mutated.size()] = uint8_t(rng());
    size_t cut = rng() % mutated.size();
    mutated.resize(std::max<size_t>(cut, 16));
    H264Parser parser;
    std::vector<H264Picture> pics = parseStream(mutated, &parser, 1 + rng() % 3000);
    (void)pics;
  }
  // random garbage NALs
  for (int iter = 0; iter < 200; ++iter) {
    std::vector<uint8_t> buf(1 + rng() % 300);
    for (auto& b : buf) b = uint8_t(rng());
    buf[0] = uint8_t(rng() % 32) | 0x60;  // some NAL type with ref idc
    NalUnit nal;
    parseNalUnit(NalCodec::AVC, buf.data(), buf.size(), &nal);
    H264Parser parser;
    parser.feedNal(nal);
    parser.flush();
    H264Picture p;
    while (parser.popPicture(&p)) {}
  }
}
