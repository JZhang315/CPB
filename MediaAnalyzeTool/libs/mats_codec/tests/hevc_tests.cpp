#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <set>

#include "mats/codec/HevcParser.h"
#include "mats/codec/Nal.h"
#include "mats/core/BitReader.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

std::vector<HevcPicture> parseStream(const std::vector<uint8_t>& es, HevcParser* parser, size_t chunk = 0) {
  std::vector<HevcPicture> pics;
  AnnexBSplitter splitter;
  auto onNal = [&](const AnnexBSplitter::Output& o) {
    NalUnit nal;
    parseNalUnit(NalCodec::HEVC, o.data.data(), o.data.size(), &nal);
    nal.streamOffset = o.offset;
    nal.startCodeLen = o.startCodeLen;
    parser->feedNal(nal);
    HevcPicture p;
    while (parser->popPicture(&p)) pics.push_back(std::move(p));
  };
  if (chunk == 0) chunk = es.size();
  for (size_t pos = 0; pos < es.size(); pos += chunk) splitter.feed(es.data() + pos, std::min(chunk, es.size() - pos), onNal);
  splitter.flush(onNal);
  parser->flush();
  HevcPicture p;
  while (parser->popPicture(&p)) pics.push_back(std::move(p));
  return pics;
}

// Builds a NalUnit from a 2-byte HEVC header + RBSP (adds emulation prevention as parseNalUnit expects raw bytes).
NalUnit makeNal(int type, const std::vector<uint8_t>& rbsp, std::vector<uint8_t>* storage) {
  storage->clear();
  storage->push_back(uint8_t(type << 1));
  storage->push_back(1);  // layer 0, tid 1
  int zeros = 0;
  for (uint8_t b : rbsp) {
    if (zeros >= 2 && b <= 3) {
      storage->push_back(3);
      zeros = 0;
    }
    storage->push_back(b);
    zeros = (b == 0) ? zeros + 1 : 0;
  }
  NalUnit nal;
  parseNalUnit(NalCodec::HEVC, storage->data(), storage->size(), &nal);
  nal.streamOffset = 4;
  nal.startCodeLen = 4;
  return nal;
}

void writePtl(BitWriter& bw, int profileIdc, int levelIdc) {
  bw.u(2, 0);           // profile space
  bw.u(1, 0);           // tier
  bw.u(5, uint64_t(profileIdc));
  bw.u(32, 0x60000000); // compat flags 1,2
  bw.u(1, 1); bw.u(1, 0); bw.u(1, 0); bw.u(1, 1);  // progressive, interlaced, non packed, frame only
  bw.u(32, 0); bw.u(12, 0);  // 44 reserved bits (43 + inbld)
  bw.u(8, uint64_t(levelIdc));
}

std::vector<uint8_t> buildSps() {
  BitWriter bw;
  bw.u(4, 0); bw.u(3, 0); bw.u(1, 1);
  writePtl(bw, 1, 93);
  bw.ue(0);        // sps id
  bw.ue(1);        // chroma 4:2:0
  bw.ue(1920); bw.ue(1080);
  bw.u(1, 0);      // conformance window
  bw.ue(2); bw.ue(2);  // 10 bit
  bw.ue(4);        // log2_max_poc_lsb_minus4 -> 8
  bw.u(1, 1);      // sub layer ordering info present
  bw.ue(4); bw.ue(2); bw.ue(0);
  bw.ue(0); bw.ue(3);  // min cb 8, ctb 64
  bw.ue(0); bw.ue(3);  // min tb 4, max tb 32
  bw.ue(1); bw.ue(1);
  bw.u(1, 0);      // scaling list
  bw.u(1, 1);      // amp
  bw.u(1, 1);      // sao
  bw.u(1, 0);      // pcm
  bw.ue(2);        // num_short_term_ref_pic_sets
  // RPS0: 2 negative (-1, -2) used
  bw.ue(2); bw.ue(0); bw.ue(0); bw.u(1, 1); bw.ue(0); bw.u(1, 1);
  // RPS1: inter prediction from RPS0 with deltaRps = -1
  bw.u(1, 1); bw.u(1, 1); bw.ue(0); bw.u(1, 1); bw.u(1, 1); bw.u(1, 1);
  bw.u(1, 0);      // long term
  bw.u(1, 1);      // temporal mvp
  bw.u(1, 1);      // strong intra smoothing
  bw.u(1, 1);      // vui
  bw.u(1, 1); bw.u(8, 1);  // sar 1:1
  bw.u(1, 0);      // overscan
  bw.u(1, 1); bw.u(3, 5); bw.u(1, 0); bw.u(1, 1); bw.u(8, 9); bw.u(8, 16); bw.u(8, 9);
  bw.u(1, 0);      // chroma loc
  bw.u(1, 0); bw.u(1, 0); bw.u(1, 0); bw.u(1, 0);  // neutral, field_seq, frame_field_info, default display window
  bw.u(1, 1); bw.u(32, 1001); bw.u(32, 60000); bw.u(1, 0); bw.u(1, 0);  // timing, no poc proportional, no hrd
  bw.u(1, 0);      // bitstream restriction
  bw.u(1, 0);      // sps extension
  bw.u(1, 1); bw.byteAlign();
  return bw.take();
}

std::vector<uint8_t> buildPps() {
  BitWriter bw;
  bw.ue(0); bw.ue(0);
  bw.u(1, 0); bw.u(1, 0); bw.u(3, 0);
  bw.u(1, 1);      // sign data hiding
  bw.u(1, 0);      // cabac init present
  bw.ue(0); bw.ue(0);
  bw.se(-4);       // init_qp 22
  bw.u(1, 0); bw.u(1, 0);
  bw.u(1, 1); bw.ue(1);  // cu qp delta depth 1
  bw.se(0); bw.se(0);
  bw.u(1, 0); bw.u(1, 0); bw.u(1, 0); bw.u(1, 0);
  bw.u(1, 1);      // tiles
  bw.u(1, 0);      // wpp
  bw.ue(1); bw.ue(1); bw.u(1, 0); bw.ue(9); bw.ue(7); bw.u(1, 1);
  bw.u(1, 1);      // loop filter across slices
  bw.u(1, 0);      // deblocking control
  bw.u(1, 0);      // scaling list
  bw.u(1, 0);      // lists modification
  bw.ue(0);        // parallel merge
  bw.u(1, 0);      // slice header extension
  bw.u(1, 0);      // pps extension
  bw.u(1, 1); bw.byteAlign();
  return bw.take();
}

std::vector<uint8_t> buildIdrSlice(int qpDelta) {
  BitWriter bw;
  bw.u(1, 1);      // first_slice_segment_in_pic
  bw.u(1, 0);      // no_output_of_prior_pics
  bw.ue(0);        // pps id
  bw.ue(2);        // I
  bw.u(1, 1); bw.u(1, 1);  // sao luma/chroma
  bw.se(qpDelta);
  bw.u(1, 1);      // slice_loop_filter_across_slices
  bw.ue(3); bw.ue(7); bw.u(8, 100); bw.u(8, 200); bw.u(8, 50);
  bw.u(1, 1); bw.byteAlign();  // byte_alignment
  bw.u(8, 0xAB); bw.u(8, 0xCD);  // slice data
  return bw.take();
}

std::vector<uint8_t> buildTrailSlice(int pocLsb, int sliceType, bool first) {
  BitWriter bw;
  bw.u(1, first ? 1 : 0);
  bw.ue(0);        // pps id
  if (!first) bw.u(9, 5);  // slice_segment_address (PicSizeInCtbs = 510 -> 9 bits)
  bw.ue(uint32_t(sliceType));
  bw.u(8, uint64_t(pocLsb));
  bw.u(1, 1);      // short_term_ref_pic_set_sps_flag
  bw.u(1, 1);      // idx 1 (2 sets -> 1 bit)
  bw.u(1, 1);      // slice temporal mvp
  bw.u(1, 0); bw.u(1, 0);  // sao
  if (sliceType != 2) {
    bw.u(1, 1); bw.ue(2);  // override: 3 refs
    if (sliceType == 0) { bw.ue(0); bw.u(1, 0); }  // l1, mvd_l1_zero
    if (sliceType == 0) bw.u(1, 1);  // collocated_from_l0
    bw.ue(1);  // collocated_ref_idx (l0 > 1)
    bw.ue(2);  // five_minus_max_num_merge_cand
  }
  bw.se(-2);
  // deblocking: not present; loop filter across slices: sao off, deblocking enabled -> flag present
  bw.u(1, 0);
  bw.ue(0);        // entry points
  bw.u(1, 1); bw.byteAlign();
  bw.u(8, 0x12);
  return bw.take();
}

}  // namespace

TEST(Hevc, X265StreamHeaders) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  HevcParser parser;
  std::vector<HevcPicture> pics = parseStream(es, &parser);
  const HevcSps* sps = parser.activeSps();
  ASSERT_NE(sps, nullptr);
  EXPECT_EQ(sps->ptl.generalProfileIdc, 1);
  EXPECT_EQ(sps->profileName(), "Main");
  EXPECT_EQ(sps->levelName(), "2.1");  // ffprobe: level 63
  EXPECT_EQ(sps->width(), 640);
  EXPECT_EQ(sps->height(), 360);
  EXPECT_EQ(sps->picHeightInLumaSamples, 368);
  EXPECT_TRUE(sps->conformanceWindow);
  EXPECT_EQ(sps->confWinBottom, 4);
  EXPECT_EQ(sps->chromaFormatIdc, 1);
  EXPECT_EQ(sps->bitDepthLuma, 8);
  EXPECT_EQ(sps->ctbSize(), 32);     // x265 ultrafast: ctu=32
  EXPECT_EQ(sps->minCbSize(), 16);   // min-cu-size=16
  EXPECT_EQ(sps->maxTbSize(), 32);   // max-tu-size=32
  EXPECT_FALSE(sps->sampleAdaptiveOffsetEnabled);  // no-sao
  EXPECT_FALSE(sps->ampEnabled);                   // no-amp
  EXPECT_TRUE(sps->strongIntraSmoothingEnabled);
  EXPECT_TRUE(sps->temporalMvpEnabled);
  EXPECT_EQ(sps->log2MaxPicOrderCntLsb, 8);        // log2-max-poc-lsb=8
  EXPECT_TRUE(sps->vuiPresent);
  EXPECT_TRUE(sps->vui.timingInfoPresent);
  EXPECT_NEAR(sps->frameRate(), 25.0, 0.001);
  EXPECT_NEAR(parser.frameRate(), 25.0, 0.001);
  EXPECT_TRUE(sps->vui.videoSignalTypePresent);
  EXPECT_EQ(sps->vui.videoFormat, 5);
  EXPECT_FALSE(sps->vui.videoFullRange);
  const HevcVps* vps = parser.activeVps();
  ASSERT_NE(vps, nullptr);
  EXPECT_EQ(vps->maxSubLayers, 1);
  EXPECT_FALSE(vps->timingInfoPresent);  // x265 writes timing only in the SPS VUI
  const HevcPps* pps = parser.activePps();
  ASSERT_NE(pps, nullptr);
  EXPECT_TRUE(pps->entropyCodingSyncEnabled);  // wpp
  EXPECT_FALSE(pps->tilesEnabled);
  EXPECT_FALSE(pps->signDataHidingEnabled);    // no-signhide
  EXPECT_TRUE(pps->cuQpDeltaEnabled);          // aq-mode=1
  EXPECT_EQ(parser.width(), 640);
  EXPECT_EQ(parser.height(), 360);
  Json h = parser.headersJson();
  EXPECT_EQ(h["vps"].size(), 1u);
  EXPECT_EQ(h["sps"].size(), 1u);
  EXPECT_EQ(h["pps"].size(), 1u);
  EXPECT_EQ(h["sps"][0]["derived_ctb_size"].asInt(), 32);
  EXPECT_TRUE(h.contains("sei"));
  NameValueList params;
  parser.encoderParameters(&params);
  bool sawWpp = false;
  for (auto& kv : params) if (kv.first.find("WPP") != std::string::npos) sawWpp = kv.second == "enabled";
  EXPECT_TRUE(sawWpp);
}

TEST(Hevc, X265PicturesPocAndTypes) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  HevcParser parser;
  std::vector<HevcPicture> pics = parseStream(es, &parser);
  ASSERT_EQ(pics.size(), 100u);
  EXPECT_EQ(parser.parseErrorCount(), 0);
  int nI = 0, nP = 0, nB = 0, nIrap = 0, nIdr = 0, nCra = 0, nNonRef = 0;
  std::vector<size_t> irapIdx;
  std::set<int32_t> pocs;
  int64_t total = 0;
  bool bRef = false;
  for (size_t i = 0; i < pics.size(); ++i) {
    const PictureInfo& info = pics[i].info;
    EXPECT_EQ(info.width, 640);
    EXPECT_EQ(info.height, 360);
    EXPECT_EQ(info.sliceCount, 1);
    EXPECT_EQ(info.tileCount, 1);
    EXPECT_GT(info.sizeBytes, 0);
    EXPECT_TRUE(info.pocValid);
    EXPECT_GE(info.qpMin, 10);
    EXPECT_LE(info.qpMax, 51);
    EXPECT_EQ(info.temporalId, 0);
    EXPECT_EQ(info.fieldStructure, FieldStructure::Frame);
    total += info.sizeBytes;
    pocs.insert(info.poc);
    if (info.type == PictureType::I) ++nI;
    if (info.type == PictureType::P) ++nP;
    if (info.type == PictureType::B) { ++nB; if (info.isReference) bRef = true; }
    if (info.isIrap) { ++nIrap; irapIdx.push_back(i); EXPECT_TRUE(info.isKeyFrame); }
    if (info.flags & kPicIdr) ++nIdr;
    if (info.flags & kPicCra) ++nCra;
    if (!info.isReference) { ++nNonRef; EXPECT_TRUE(info.flags & kPicSubLayerNonRef); EXPECT_EQ(pics[i].nalType, kHevcNalTrailN); }
  }
  EXPECT_EQ(total, int64_t(es.size()));
  EXPECT_EQ(pics[0].info.byteOffset, 0);
  EXPECT_EQ(nI, 4);
  EXPECT_EQ(nIrap, 4);
  EXPECT_EQ(nIdr, 1);
  EXPECT_EQ(nCra, 3);   // x265 open-gop
  EXPECT_EQ(nP, 24);
  EXPECT_EQ(nB, 72);
  EXPECT_EQ(nNonRef, 48);
  EXPECT_TRUE(bRef);    // b-pyramid
  ASSERT_EQ(irapIdx.size(), 4u);
  EXPECT_EQ(irapIdx[0], 0u);
  EXPECT_EQ(irapIdx[1], 25u);
  EXPECT_EQ(irapIdx[2], 50u);
  EXPECT_EQ(irapIdx[3], 75u);
  EXPECT_EQ(pics[0].nalType, kHevcNalIdrNLp);
  EXPECT_EQ(pics[0].info.codecTypeName, "IDR_N_LP");
  EXPECT_EQ(pics[25].nalType, kHevcNalCra);
  EXPECT_TRUE(pics[0].info.flags & kPicClosedGopStart);
  // POC continues across CRAs (no reset): all 100 POCs unique 0..99
  EXPECT_EQ(pocs.size(), 100u);
  EXPECT_EQ(*pocs.begin(), 0);
  EXPECT_EQ(*pocs.rbegin(), 99);
  EXPECT_EQ(pics[25].info.poc, 25);
  // x265 encoder info
  const EncoderInfo& enc = parser.encoderInfo();
  EXPECT_TRUE(enc.present);
  EXPECT_EQ(enc.name, "x265");
  EXPECT_EQ(enc.option("ctu"), "32");
  EXPECT_EQ(enc.option("bframes"), "3");
  EXPECT_EQ(enc.option("bitrate"), "1000");
  EXPECT_EQ(enc.option("wpp"), "1");
  EXPECT_EQ(enc.option("sao"), "0");
  EXPECT_TRUE(enc.hasOption("crf") || enc.hasOption("bitrate"));
  EXPECT_TRUE(pics[0].info.hasSei);
  // slice header details
  const HevcSliceHeader& sh = pics[1].slices.front();
  EXPECT_TRUE(sh.valid);
  EXPECT_TRUE(sh.firstSliceSegmentInPic);
  EXPECT_FALSE(sh.dependentSliceSegment);
  EXPECT_GE(sh.numRefIdxL0Active, 1);
  EXPECT_EQ(sh.sliceQpY, parser.activePps()->initQp + sh.sliceQpDelta);
  Json j = sh.toJson();
  EXPECT_TRUE(j.contains("short_term_rps"));
}

TEST(Hevc, ChunkedFeedingMatchesOneShot) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  HevcParser ref;
  std::vector<HevcPicture> a = parseStream(es, &ref);
  for (size_t chunk : {size_t(1), size_t(188), size_t(4096)}) {
    HevcParser parser;
    std::vector<HevcPicture> b = parseStream(es, &parser, chunk);
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) {
      EXPECT_EQ(a[i].info.byteOffset, b[i].info.byteOffset);
      EXPECT_EQ(a[i].info.sizeBytes, b[i].info.sizeBytes);
      EXPECT_EQ(a[i].info.poc, b[i].info.poc);
    }
  }
}

TEST(Hevc, TenBitStreamFromTs) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc10.265", &es)) GTEST_SKIP() << "es_hevc10.265 missing (extract with ffmpeg -i ts_hevc.ts -c:v copy -f hevc)";
  HevcParser parser;
  std::vector<HevcPicture> pics = parseStream(es, &parser);
  const HevcSps* sps = parser.activeSps();
  ASSERT_NE(sps, nullptr);
  EXPECT_EQ(sps->bitDepthLuma, 10);
  EXPECT_EQ(sps->bitDepthChroma, 10);
  EXPECT_EQ(sps->profileName(), "Main 10");
  EXPECT_EQ(sps->width(), 640);
  EXPECT_EQ(sps->height(), 360);
  EXPECT_GT(pics.size(), 100u);
  for (auto& p : pics) {
    EXPECT_GE(p.info.qpMin, -12);
    EXPECT_LE(p.info.qpMax, 51);
  }
}

TEST(Hevc, HandBuiltParameterSetsAndSlices) {
  std::vector<uint8_t> spsRbsp = buildSps(), ppsRbsp = buildPps();
  HevcSps sps;
  ASSERT_TRUE(HevcParser::parseSps(spsRbsp.data(), spsRbsp.size(), &sps));
  EXPECT_TRUE(sps.valid);
  EXPECT_EQ(sps.width(), 1920);
  EXPECT_EQ(sps.height(), 1080);
  EXPECT_EQ(sps.bitDepthLuma, 10);
  EXPECT_EQ(sps.ctbSize(), 64);
  EXPECT_EQ(sps.minCbSize(), 8);
  EXPECT_EQ(sps.maxTbSize(), 32);
  EXPECT_EQ(sps.picWidthInCtbs(), 30);
  EXPECT_EQ(sps.picHeightInCtbs(), 17);
  EXPECT_EQ(sps.levelName(), "3.1");
  EXPECT_EQ(sps.profileName(), "Main");
  EXPECT_NEAR(sps.frameRate(), 59.94, 0.01);
  EXPECT_EQ(sps.vui.colour.primaries, 9);
  EXPECT_EQ(sps.vui.colour.transfer, 16);
  EXPECT_EQ(sps.vui.sar().num, 1u);
  ASSERT_EQ(sps.shortTermRps.size(), 2u);
  EXPECT_EQ(sps.shortTermRps[0].numNegativePics(), 2);
  EXPECT_EQ(sps.shortTermRps[0].deltaPocS0[1], -2);
  // inter predicted RPS: {-1,-2,-3}
  EXPECT_TRUE(sps.shortTermRps[1].interRefPicSetPrediction);
  ASSERT_EQ(sps.shortTermRps[1].numNegativePics(), 3);
  EXPECT_EQ(sps.shortTermRps[1].deltaPocS0[0], -1);
  EXPECT_EQ(sps.shortTermRps[1].deltaPocS0[1], -2);
  EXPECT_EQ(sps.shortTermRps[1].deltaPocS0[2], -3);
  EXPECT_EQ(sps.shortTermRps[1].numPositivePics(), 0);
  EXPECT_EQ(sps.shortTermRps[1].numUsedByCurr(), 3);
  HevcPps pps;
  ASSERT_TRUE(HevcParser::parsePps(ppsRbsp.data(), ppsRbsp.size(), &pps));
  EXPECT_EQ(pps.initQp, 22);
  EXPECT_TRUE(pps.tilesEnabled);
  EXPECT_EQ(pps.numTileColumns, 2);
  EXPECT_EQ(pps.numTileRows, 2);
  EXPECT_EQ(pps.tileCount(), 4);
  std::vector<int> cw, rh;
  pps.tileGrid(sps, &cw, &rh);
  ASSERT_EQ(cw.size(), 2u);
  EXPECT_EQ(cw[0], 10);
  EXPECT_EQ(cw[1], 20);
  EXPECT_EQ(rh[0], 8);
  EXPECT_EQ(rh[1], 9);
  // uniform spacing variant
  HevcPps uni = pps;
  uni.uniformSpacing = true;
  uni.tileGrid(sps, &cw, &rh);
  EXPECT_EQ(cw[0] + cw[1], 30);
  EXPECT_EQ(rh[0] + rh[1], 17);

  // full parser flow: VPS-less stream (SPS/PPS only), IDR + two TRAIL pictures
  HevcParser parser;
  std::vector<uint8_t> st;
  parser.feedNal(makeNal(kHevcNalSps, spsRbsp, &st));
  parser.feedNal(makeNal(kHevcNalPps, ppsRbsp, &st));
  parser.feedNal(makeNal(kHevcNalIdrNLp, buildIdrSlice(3), &st));
  parser.feedNal(makeNal(kHevcNalTrailR, buildTrailSlice(4, 1, true), &st));      // P, POC 4
  parser.feedNal(makeNal(kHevcNalTrailR, buildTrailSlice(4, 1, false), &st));     // second slice of the same picture
  parser.feedNal(makeNal(kHevcNalTrailN, buildTrailSlice(2, 0, true), &st));      // B non-ref, POC 2
  parser.flush();
  std::vector<HevcPicture> pics;
  HevcPicture p;
  while (parser.popPicture(&p)) pics.push_back(p);
  ASSERT_EQ(pics.size(), 3u);
  EXPECT_EQ(parser.parseErrorCount(), 0);
  EXPECT_EQ(pics[0].info.type, PictureType::I);
  EXPECT_TRUE(pics[0].info.flags & kPicIdr);
  EXPECT_EQ(pics[0].info.poc, 0);
  EXPECT_EQ(pics[0].info.qpMin, 25);
  EXPECT_EQ(pics[0].info.tileCount, 4);
  EXPECT_EQ(pics[0].info.nalCount, 3);  // SPS + PPS + slice
  EXPECT_EQ(pics[0].slices.front().numEntryPointOffsets, 3u);
  EXPECT_EQ(pics[0].slices.front().entryPointOffsetMinus1[1], 200u);
  EXPECT_EQ(pics[1].info.type, PictureType::P);
  EXPECT_EQ(pics[1].info.poc, 4);
  EXPECT_EQ(pics[1].info.sliceCount, 2);
  EXPECT_EQ(pics[1].slices[1].sliceSegmentAddress, 5u);
  EXPECT_EQ(pics[1].slices[0].numRefIdxL0Active, 3);
  EXPECT_EQ(pics[1].slices[0].collocatedRefIdx, 1);
  EXPECT_EQ(pics[1].slices[0].maxNumMergeCand(), 3);
  EXPECT_EQ(pics[1].slices[0].sliceQpY, 20);
  EXPECT_EQ(pics[1].slices[0].shortTermRps.numNegativePics(), 3);
  EXPECT_EQ(pics[2].info.type, PictureType::B);
  EXPECT_EQ(pics[2].info.poc, 2);
  EXPECT_FALSE(pics[2].info.isReference);
  // truncated SPS / PPS never crash
  for (size_t n = 0; n < spsRbsp.size(); ++n) { HevcSps t; HevcParser::parseSps(spsRbsp.data(), n, &t); }
  for (size_t n = 0; n < ppsRbsp.size(); ++n) { HevcPps t; HevcParser::parsePps(ppsRbsp.data(), n, &t); }
}

TEST(Hevc, SeiHandBuilt) {
  std::vector<uint8_t> rbsp;
  // MDCV (137): 3 primaries + wp + max/min
  const uint16_t vals[8] = {13250, 34500, 7500, 3000, 34000, 16000, 15635, 16450};
  rbsp.push_back(137); rbsp.push_back(24);
  for (uint16_t v : vals) { rbsp.push_back(uint8_t(v >> 8)); rbsp.push_back(uint8_t(v)); }
  uint32_t maxL = 10000000, minL = 50;
  for (int s = 24; s >= 0; s -= 8) rbsp.push_back(uint8_t(maxL >> s));
  for (int s = 24; s >= 0; s -= 8) rbsp.push_back(uint8_t(minL >> s));
  // time_code (136): num_clock_ts=1, clock_timestamp_flag=1, units_field_based=0, counting_type=0 (5), full=1, disc=0, dropped=0, n_frames=12 (9 bits), s=30, m=15, h=1, time_offset_length=0
  BitWriter bw;
  bw.u(2, 1); bw.u(1, 1); bw.u(1, 0); bw.u(5, 0); bw.u(1, 1); bw.u(1, 0); bw.u(1, 0); bw.u(9, 12); bw.u(6, 30); bw.u(6, 15); bw.u(5, 1); bw.u(5, 0);
  bw.u(1, 1); bw.byteAlign();
  std::vector<uint8_t> tc = bw.take();
  rbsp.push_back(136); rbsp.push_back(uint8_t(tc.size()));
  rbsp.insert(rbsp.end(), tc.begin(), tc.end());
  // T.35 HDR10+ (ST 2094-40): B5 00 3C 00 01 04 ...
  const uint8_t hdr10p[] = {0xB5, 0x00, 0x3C, 0x00, 0x01, 0x04, 0x01, 0x00, 0x00};
  rbsp.push_back(4); rbsp.push_back(uint8_t(sizeof(hdr10p)));
  rbsp.insert(rbsp.end(), hdr10p, hdr10p + sizeof(hdr10p));
  // active parameter sets (129): vps 0, self contained 1, no update 1, num_sps_ids_minus1 ue(0), sps id ue(0) -> bits 0000 1 1 1 1 + stop
  rbsp.push_back(129); rbsp.push_back(2); rbsp.push_back(0x0F); rbsp.push_back(0x80);
  rbsp.push_back(0x80);
  HevcSei sei;
  EXPECT_TRUE(HevcParser::parseSei(rbsp.data(), rbsp.size(), false, nullptr, &sei));
  ASSERT_EQ(sei.messages.size(), 4u);
  EXPECT_TRUE(sei.mdcv.present);
  EXPECT_EQ(sei.mdcv.primariesX[0], 13250);
  EXPECT_NEAR(sei.mdcv.maxLuminanceCdm2(), 1000.0, 0.001);
  EXPECT_NEAR(sei.mdcv.minLuminanceCdm2(), 0.005, 0.0001);
  EXPECT_TRUE(sei.hasTimeCode);
  ASSERT_EQ(sei.timeCodes.size(), 1u);
  EXPECT_EQ(sei.timeCodes[0].toString(), "01:15:30:12");
  ASSERT_EQ(sei.t35.size(), 1u);
  EXPECT_TRUE(sei.t35[0].hdr10Plus);
  EXPECT_TRUE(sei.hasHdr10Plus());
  EXPECT_TRUE(sei.hasActiveParameterSets);
  EXPECT_EQ(sei.activeVpsId, 0);
  // suffix decoded picture hash (MD5)
  std::vector<uint8_t> suffix;
  suffix.push_back(132); suffix.push_back(49); suffix.push_back(0);
  for (int i = 0; i < 48; ++i) suffix.push_back(uint8_t(i));
  suffix.push_back(0x80);
  HevcSei s2;
  EXPECT_TRUE(HevcParser::parseSei(suffix.data(), suffix.size(), true, nullptr, &s2));
  EXPECT_TRUE(s2.pictureHash.present);
  EXPECT_STREQ(s2.pictureHash.hashTypeName(), "MD5");
  EXPECT_EQ(s2.pictureHash.values.size(), 3u);
  EXPECT_EQ(s2.messages[0].name, "decoded_picture_hash");
  for (size_t n = 0; n < rbsp.size(); ++n) { HevcSei t; HevcParser::parseSei(rbsp.data(), n, false, nullptr, &t); }
}

TEST(Hevc, FuzzCorruptedStreamDoesNotCrash) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  std::mt19937 rng(4242);
  std::vector<uint8_t> part(es.begin(), es.begin() + std::min<size_t>(es.size(), 60000));
  for (int iter = 0; iter < 20; ++iter) {
    std::vector<uint8_t> mutated = part;
    int flips = 1 + int(rng() % 200);
    for (int k = 0; k < flips; ++k) mutated[rng() % mutated.size()] = uint8_t(rng());
    mutated.resize(std::max<size_t>(rng() % mutated.size(), 16));
    HevcParser parser;
    parseStream(mutated, &parser, 1 + rng() % 3000);
  }
  for (int iter = 0; iter < 200; ++iter) {
    std::vector<uint8_t> buf(2 + rng() % 300);
    for (auto& b : buf) b = uint8_t(rng());
    buf[0] = uint8_t((rng() % 48) << 1);
    buf[1] = 1;
    NalUnit nal;
    parseNalUnit(NalCodec::HEVC, buf.data(), buf.size(), &nal);
    HevcParser parser;
    parser.feedNal(nal);
    parser.flush();
    HevcPicture p;
    while (parser.popPicture(&p)) {}
  }
}
