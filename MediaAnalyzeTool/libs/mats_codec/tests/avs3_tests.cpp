// AVS3 parser tests. No AVS3 encoder is available, so the streams are synthetic: a BitWriter based builder that
// emits sequence / picture headers following the syntax documented in Avs3Parser.h. These tests check parser
// self-consistency and robustness; they do NOT validate the syntax against real encoder output.
#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/Avs3Parser.h"
#include "mats/codec/CodecId.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/BitReader.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

struct SeqSpec {
  int profile = kAvs3ProfileMain;
  int level = 0x22;
  bool progressive = true;
  bool fieldCoded = false;
  bool libraryStream = false;
  bool libraryEnable = false;
  int width = 1920, height = 1080;
  int chroma = 1;
  int samplePrecision = 1;
  int encodingPrecision = 2;
  int aspect = 3;
  int frameRateCode = 3;
  uint32_t bitRate400 = 10000;  // 4 Mbit/s
  bool lowDelay = false;
  bool temporalId = true;
  uint32_t bbv = 1222;
  int maxDpbMinus1 = 15;
  bool rpl1IndexExist = true;
  bool rpl1Same = false;
  std::vector<std::vector<int>> rpl0 = {{1}, {3, -1}, {1, 1}};   // coded (differential) delta DOI values
  std::vector<std::vector<int>> rpl1 = {{-1}, {-2, 1}};
  int defActive0 = 1, defActive1 = 0;
  int lcuMinus2 = 5;            // 128
  bool wq = false;
  bool loadWq = false;
  bool amvr = true;
  int hmvp = 8;
  bool dt = true;
  int reorderDelay = 2;
  bool stable = true, uniform = true;
  int patchW = 14, patchH = 8;
  bool breakMarker = false;
};

void putRpls(BitWriter& w, bool libraryEnable, const std::vector<int>& v) {
  if (libraryEnable) w.u(1, 0);
  w.ue(uint32_t(v.size()));
  for (int x : v) {
    w.ue(uint32_t(x < 0 ? -x : x));
    if (x != 0) w.u(1, x < 0 ? 1u : 0u);
  }
}

void stuffing(BitWriter& w) {
  w.u(1, 1);
  w.byteAlign(0);
}

std::vector<uint8_t> unit(int sc, const std::vector<uint8_t>& payload) {
  std::vector<uint8_t> out = {0, 0, 1, uint8_t(sc)};
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

// Returns the payload (after the start code); *headerBits receives the bit count before stuffing.
std::vector<uint8_t> seqPayload(const SeqSpec& s, int* headerBits = nullptr) {
  BitWriter w;
  w.u(8, uint64_t(s.profile));
  w.u(8, uint64_t(s.level));
  w.u(1, s.progressive);
  w.u(1, s.fieldCoded);
  w.u(1, s.libraryStream);
  if (!s.libraryStream) {
    w.u(1, s.libraryEnable);
    if (s.libraryEnable) w.u(1, 0);
  }
  w.u(1, s.breakMarker ? 0 : 1);
  w.u(14, uint64_t(s.width));
  w.u(1, 1);
  w.u(14, uint64_t(s.height));
  w.u(2, uint64_t(s.chroma));
  w.u(3, uint64_t(s.samplePrecision));
  if (s.profile == kAvs3ProfileMain10 || s.profile == kAvs3ProfileHigh10) w.u(3, uint64_t(s.encodingPrecision));
  w.u(1, 1);
  w.u(4, uint64_t(s.aspect));
  w.u(4, uint64_t(s.frameRateCode));
  w.u(1, 1);
  w.u(18, s.bitRate400 & 0x3FFFF);
  w.u(1, 1);
  w.u(12, s.bitRate400 >> 18);
  w.u(1, s.lowDelay);
  w.u(1, s.temporalId);
  w.u(1, 1);
  w.u(18, s.bbv);
  w.u(1, 1);
  w.u(4, uint64_t(s.maxDpbMinus1));
  w.u(1, s.rpl1IndexExist);
  w.u(1, s.rpl1Same);
  w.u(1, 1);
  w.ue(uint32_t(s.rpl0.size()));
  for (const auto& r : s.rpl0) putRpls(w, s.libraryEnable, r);
  if (!s.rpl1Same) {
    w.ue(uint32_t(s.rpl1.size()));
    for (const auto& r : s.rpl1) putRpls(w, s.libraryEnable, r);
  }
  w.ue(uint32_t(s.defActive0));
  w.ue(uint32_t(s.defActive1));
  w.u(3, uint64_t(s.lcuMinus2));
  w.u(2, 0);   // min cu 4
  w.u(2, 2);   // max part ratio 16
  w.u(3, 0);   // max split times 6
  w.u(3, 0);   // min qt 4
  w.u(3, 4);   // max bt 64
  w.u(2, 1);   // max eqt 16
  w.u(1, 1);
  if (s.profile == kAvs3ProfileMain || s.profile == kAvs3ProfileMain10) {
    w.u(1, s.wq);
    if (s.wq) {
      w.u(1, s.loadWq);
      if (s.loadWq) for (int i = 0; i < 80; ++i) w.ue(uint32_t(16 + (i % 7)));
    }
    w.u(1, 1);  // st
    w.u(1, 1);  // sao
    w.u(1, 1);  // alf
    w.u(1, 1);  // affine
    w.u(1, 0);  // smvd
    w.u(1, 0);  // ipcm
    w.u(1, s.amvr);
    w.u(4, uint64_t(s.hmvp));
    w.u(1, 1);  // umve
    if (s.amvr && s.hmvp) w.u(1, 1);  // emvr
    w.u(1, 1);  // ipf
    w.u(1, 1);  // tscpm
    w.u(1, 1);
    w.u(1, s.dt);
    if (s.dt) w.u(2, 2);
    w.u(1, 1);  // pbt
    if (!s.lowDelay) w.u(5, uint64_t(s.reorderDelay));
    w.u(1, 1);  // cross patch loop filter
    w.u(1, 0);  // ref colocated patch
    w.u(1, s.stable);
    if (s.stable) {
      w.u(1, s.uniform);
      if (s.uniform) {
        w.u(1, 1);
        w.ue(uint32_t(s.patchW));
        w.ue(uint32_t(s.patchH));
      }
    }
    w.u(2, 0);  // reserved
  } else {
    w.u(16, 0xBEEF);  // phase-2 tool syntax stand-in (not parsed)
  }
  if (headerBits) *headerBits = int(w.bitCount());
  stuffing(w);
  return w.take();
}

struct PicSpec {
  bool intra = true;
  bool randomAccessDecodable = true;
  int codingType = kAvs3CodingTypeP;
  uint32_t bbvDelay = 0xFFFFFFFF;
  bool timeCode = false;
  uint32_t tc = 0;
  int doi = 0;
  int tid = 0;
  int outDelay = 0;
  int bbvCheck = 0;
  bool progressive = true;
  int structure = 1;
  bool tff = false, rff = false;
  bool topFieldPicture = false;
  bool rplFlag[2] = {true, true};
  int rplIdx[2] = {0, 0};
  std::vector<int> explicitRpl[2];
  bool override = false;
  int active[2] = {1, 1};
  bool fixedQp = true;
  int qp = 32;
  bool lfDisable = false, lfParam = true;
  int alpha = -1, beta = 2;
  bool cqDisable = false;
  int cb = 1, cr = -1;
};

std::vector<uint8_t> picPayload(const SeqSpec& s, const PicSpec& p) {
  BitWriter w;
  if (p.intra) {
    w.u(32, p.bbvDelay);
    w.u(1, p.timeCode);
    if (p.timeCode) w.u(24, p.tc);
  } else {
    w.u(1, p.randomAccessDecodable);
    w.u(32, p.bbvDelay);
    w.u(2, uint64_t(p.codingType));
  }
  w.u(8, uint64_t(p.doi & 255));
  if (s.temporalId) w.u(3, uint64_t(p.tid));
  if (!s.lowDelay) w.ue(uint32_t(p.outDelay));
  else w.ue(uint32_t(p.bbvCheck));
  w.u(1, p.progressive);
  if (!p.progressive) w.u(1, uint64_t(p.structure));
  w.u(1, p.tff);
  w.u(1, p.rff);
  if (s.fieldCoded) {
    w.u(1, p.topFieldPicture);
    w.u(1, 0);
  }
  for (int l = 0; l < 2; ++l) {
    const auto& sets = (l == 1 && s.rpl1Same) ? s.rpl0 : (l == 0 ? s.rpl0 : s.rpl1);
    bool flag = p.rplFlag[l];
    if (l == 1 && !s.rpl1IndexExist) {
      flag = p.rplFlag[0];
    } else {
      w.u(1, flag);
    }
    if (flag) {
      if (l == 1 && !s.rpl1IndexExist) continue;
      if (sets.size() > 1) w.ue(uint32_t(p.rplIdx[l]));
    } else {
      putRpls(w, false, p.explicitRpl[l]);
    }
  }
  bool isB = !p.intra && p.codingType == kAvs3CodingTypeB;
  if (!p.intra) {
    w.u(1, p.override);
    if (p.override) {
      w.ue(uint32_t(p.active[0] - 1));
      if (isB) w.ue(uint32_t(p.active[1] - 1));
    }
  }
  w.u(1, p.fixedQp);
  w.u(7, uint64_t(p.qp));
  int structure = p.progressive ? 1 : p.structure;
  if (!p.intra && !(isB && structure == 1)) w.u(1, 0);
  w.u(1, p.lfDisable);
  if (!p.lfDisable) {
    w.u(1, p.lfParam);
    if (p.lfParam) {
      w.se(p.alpha);
      w.se(p.beta);
    }
  }
  w.u(1, p.cqDisable);
  if (!p.cqDisable) {
    w.se(p.cb);
    w.se(p.cr);
  }
  w.u(12, 0xA5A);  // stand-in for the unparsed remainder (weight quant / ALF ...)
  stuffing(w);
  return w.take();
}

std::vector<uint8_t> patch(int index, size_t bytes) {
  std::vector<uint8_t> p;
  for (size_t i = 0; i < bytes; ++i) p.push_back(uint8_t(0x40 + (i * 7 + size_t(index)) % 0x80));
  return unit(index, p);
}

std::vector<uint8_t> displayExtension() {
  BitWriter w;
  w.u(4, 2);
  w.u(3, 5);
  w.u(1, 0);
  w.u(1, 1);
  w.u(8, 9);
  w.u(8, 16);
  w.u(8, 9);
  w.u(14, 1920);
  w.u(1, 1);
  w.u(14, 1080);
  w.u(1, 0);
  stuffing(w);
  return w.take();
}

void append(std::vector<uint8_t>& out, const std::vector<uint8_t>& v) { out.insert(out.end(), v.begin(), v.end()); }

struct StreamPic {
  PicSpec spec;
  int patches;
};

// Two GOPs in decode order: I0 P3 B1 B2 | I6 B4(RASL) B5(RASL) P9 B7 B8; output_reorder_delay 2 -> POC = DOI + delay - 2.
std::vector<StreamPic> twoGops() {
  std::vector<StreamPic> v;
  auto mk = [](bool intra, int type, int doi, int poc, int qp, bool rad) {
    PicSpec p;
    p.intra = intra;
    p.codingType = type;
    p.doi = doi;
    p.outDelay = poc - doi + 2;
    p.qp = qp;
    p.randomAccessDecodable = rad;
    p.tid = (type == kAvs3CodingTypeB) ? 1 : 0;
    if (type == kAvs3CodingTypeB) p.rplIdx[1] = 1;
    return p;
  };
  v.push_back({mk(true, 0, 0, 0, 30, true), 2});
  v.push_back({mk(false, kAvs3CodingTypeP, 1, 3, 33, true), 2});
  v.push_back({mk(false, kAvs3CodingTypeB, 2, 1, 36, true), 1});
  v.push_back({mk(false, kAvs3CodingTypeB, 3, 2, 36, true), 1});
  v.push_back({mk(true, 0, 4, 6, 29, true), 2});
  v.push_back({mk(false, kAvs3CodingTypeB, 5, 4, 37, false), 1});
  v.push_back({mk(false, kAvs3CodingTypeB, 6, 5, 37, false), 1});
  v.push_back({mk(false, kAvs3CodingTypeP, 7, 9, 34, true), 2});
  v.push_back({mk(false, kAvs3CodingTypeB, 8, 7, 38, true), 1});
  v.push_back({mk(false, kAvs3CodingTypeB, 9, 8, 38, true), 1});
  return v;
}

std::vector<uint8_t> buildStream(const SeqSpec& s, const std::vector<StreamPic>& pics, bool withSeqEnd = true) {
  std::vector<uint8_t> out;
  for (size_t i = 0; i < pics.size(); ++i) {
    if (pics[i].spec.intra) {
      append(out, unit(kAvs3SequenceHeader, seqPayload(s)));
      if (i == 0) {
        append(out, unit(kAvs3Extension, displayExtension()));
        const char text[] = "uavs3e 1.2.0 - options: preset=3 rc=crf crf=32";
        append(out, unit(kAvs3UserData, std::vector<uint8_t>(text, text + sizeof(text) - 1)));
      }
    }
    append(out, unit(pics[i].spec.intra ? kAvs3IntraPictureHeader : kAvs3InterPictureHeader, picPayload(s, pics[i].spec)));
    for (int k = 0; k < pics[i].patches; ++k) {
      append(out, patch(k, 40 + size_t(i) * 3));
      append(out, unit(kAvs3PatchEnd, {0x80}));
    }
  }
  if (withSeqEnd) append(out, unit(kAvs3SequenceEnd, {}));
  return out;
}

std::vector<Avs3Picture> parseAll(const std::vector<uint8_t>& data, size_t chunk, Avs3Parser* parserOut = nullptr) {
  Avs3Parser local;
  Avs3Parser& p = parserOut ? *parserOut : local;
  std::vector<Avs3Picture> pics;
  if (chunk == 0) chunk = data.size();
  for (size_t pos = 0; pos < data.size(); pos += chunk) {
    p.feed(data.data() + pos, std::min(chunk, data.size() - pos));
    Avs3Picture pic;
    while (p.popPicture(&pic)) pics.push_back(pic);
  }
  p.flush();
  Avs3Picture pic;
  while (p.popPicture(&pic)) pics.push_back(pic);
  return pics;
}

}  // namespace

// ---------------------------------------------------------------- sequence header

TEST(Avs3Parser, SequenceHeaderMainComplete) {
  SeqSpec s;
  int bits = 0;
  std::vector<uint8_t> pl = seqPayload(s, &bits);
  Avs3SequenceHeader h;
  ASSERT_TRUE(parseAvs3SequenceHeader(pl.data(), pl.size(), &h));
  EXPECT_TRUE(h.valid);
  EXPECT_TRUE(h.warnings.empty());
  EXPECT_EQ(h.markerBitErrors, 0);
  EXPECT_EQ(h.profileId, 0x20);
  EXPECT_EQ(h.levelId, 0x22);
  EXPECT_EQ(avs3LevelName(h.levelId), "4.0.60 (0x22)");
  EXPECT_TRUE(h.progressiveSequence);
  EXPECT_EQ(h.horizontalSize, 1920);
  EXPECT_EQ(h.verticalSize, 1080);
  EXPECT_EQ(h.chromaFormat, 1);
  EXPECT_EQ(h.bitDepth(), 8);
  EXPECT_EQ(h.encodingPrecision, 0);
  EXPECT_EQ(h.aspectRatio, 3);
  EXPECT_DOUBLE_EQ(h.frameRate(), 25.0);
  EXPECT_EQ(h.bitRateBps(), 4000000u);
  EXPECT_FALSE(h.lowDelay);
  EXPECT_TRUE(h.temporalIdEnableFlag);
  EXPECT_EQ(h.bbvBufferSize, 1222u);
  EXPECT_EQ(h.maxDpbMinus1, 15);
  ASSERT_TRUE(h.rplParsed);
  ASSERT_EQ(h.rpls[0].size(), 3u);
  ASSERT_EQ(h.rpls[1].size(), 2u);
  EXPECT_EQ(h.rpls[0][1].numOfRefPic, 2);
  EXPECT_EQ(h.rpls[0][1].deltaDoi[0], 3);
  EXPECT_EQ(h.rpls[0][1].deltaDoi[1], 2);   // differential: 3 + (-1)
  EXPECT_EQ(h.rpls[1][0].deltaDoi[0], -1);
  EXPECT_EQ(h.numRefDefaultActiveMinus1[0], 1);
  ASSERT_TRUE(h.partitionParsed);
  EXPECT_EQ(h.lcuSize(), 128);
  EXPECT_EQ(h.log2MaxBtSizeMinus2, 4);
  ASSERT_TRUE(h.toolsParsed);
  EXPECT_TRUE(h.saoEnableFlag);
  EXPECT_TRUE(h.alfEnableFlag);
  EXPECT_TRUE(h.affineEnableFlag);
  EXPECT_FALSE(h.smvdEnableFlag);
  EXPECT_EQ(h.numOfHmvpCand, 8);
  EXPECT_TRUE(h.emvrEnableFlag);
  EXPECT_TRUE(h.dtEnableFlag);
  EXPECT_EQ(h.log2MaxDtSizeMinus4, 2);
  EXPECT_EQ(h.outputReorderDelay, 2);
  EXPECT_TRUE(h.uniformPatchFlag);
  EXPECT_EQ(h.patchWidthMinus1, 14);
  EXPECT_EQ(h.patchHeightMinus1, 8);
  EXPECT_EQ(h.parsedBits, bits);
  EXPECT_TRUE(h.unparsedFrom.empty());
  Json j = h.toJson();
  EXPECT_EQ(j.get("horizontal_size", 0), 1920);
  EXPECT_FALSE(j.contains("raw_hex"));
}

TEST(Avs3Parser, SequenceHeaderMain10LowDelayWeightQuant) {
  SeqSpec s;
  s.profile = kAvs3ProfileMain10;
  s.samplePrecision = 2;
  s.encodingPrecision = 2;
  s.lowDelay = true;
  s.rpl1Same = true;
  s.wq = true;
  s.loadWq = true;
  s.amvr = false;
  s.stable = false;
  int bits = 0;
  std::vector<uint8_t> pl = seqPayload(s, &bits);
  Avs3SequenceHeader h;
  ASSERT_TRUE(parseAvs3SequenceHeader(pl.data(), pl.size(), &h));
  EXPECT_TRUE(h.warnings.empty());
  EXPECT_EQ(h.bitDepth(), 10);
  EXPECT_EQ(h.codingBitDepth(), 10);
  EXPECT_TRUE(h.lowDelay);
  EXPECT_EQ(h.rpls[1].size(), h.rpls[0].size());
  EXPECT_TRUE(h.weightQuantEnableFlag);
  EXPECT_TRUE(h.loadSeqWeightQuantDataFlag);
  EXPECT_FALSE(h.emvrEnableFlag);
  EXPECT_EQ(h.outputReorderDelay, 0);
  EXPECT_TRUE(h.toolsParsed);
  EXPECT_EQ(h.parsedBits, bits);
}

TEST(Avs3Parser, SequenceHeaderHighProfileIsPartial) {
  SeqSpec s;
  s.profile = kAvs3ProfileHigh10;
  s.samplePrecision = 2;
  std::vector<uint8_t> pl = seqPayload(s);
  Avs3SequenceHeader h;
  ASSERT_TRUE(parseAvs3SequenceHeader(pl.data(), pl.size(), &h));
  EXPECT_TRUE(h.valid);
  EXPECT_TRUE(h.rplParsed);
  EXPECT_TRUE(h.partitionParsed);
  EXPECT_FALSE(h.toolsParsed);
  EXPECT_NE(h.unparsedFrom.find("tool flags"), std::string::npos);
  EXPECT_TRUE(h.toJson().contains("raw_hex"));
  EXPECT_EQ(h.encodingPrecision, 2);
}

TEST(Avs3Parser, SequenceHeaderMarkerAndReservedValues) {
  SeqSpec s;
  s.breakMarker = true;
  s.frameRateCode = 15;
  std::vector<uint8_t> pl = seqPayload(s);
  Avs3SequenceHeader h;
  ASSERT_TRUE(parseAvs3SequenceHeader(pl.data(), pl.size(), &h));
  EXPECT_EQ(h.markerBitErrors, 1);
  EXPECT_GE(h.warnings.size(), 2u);
  // not accepted by the detector
  std::vector<uint8_t> es = unit(kAvs3SequenceHeader, pl);
  EXPECT_EQ(avs3ProbeStream(es.data(), es.size()), 0);
  // every truncation is handled
  std::vector<uint8_t> good = seqPayload(SeqSpec());
  for (size_t n = 0; n <= good.size(); ++n) {
    Avs3SequenceHeader t;
    bool ok = parseAvs3SequenceHeader(good.data(), n, &t);
    if (n < 14) {
      EXPECT_FALSE(ok);
      EXPECT_FALSE(t.error.empty());
    }
    (void)t.toJson();
  }
}

// ---------------------------------------------------------------- picture headers

TEST(Avs3Parser, PictureHeaders) {
  SeqSpec s;
  std::vector<uint8_t> spl = seqPayload(s);
  Avs3SequenceHeader seq;
  ASSERT_TRUE(parseAvs3SequenceHeader(spl.data(), spl.size(), &seq));
  {
    PicSpec p;
    p.timeCode = true;
    p.tc = 0x123456;
    p.doi = 200;
    p.outDelay = 2;
    p.qp = 45;
    p.lfParam = true;
    p.alpha = -3;
    p.beta = 4;
    std::vector<uint8_t> pl = picPayload(s, p);
    Avs3PictureHeader h;
    ASSERT_TRUE(parseAvs3PictureHeader(pl.data(), pl.size(), kAvs3IntraPictureHeader, &seq, &h));
    EXPECT_TRUE(h.valid);
    EXPECT_TRUE(h.complete);
    EXPECT_TRUE(h.warnings.empty());
    EXPECT_EQ(h.pictureType(), mats::PictureType::I);
    EXPECT_EQ(h.bbvDelay, 0xFFFFFFFFu);
    EXPECT_TRUE(h.timeCodeFlag);
    EXPECT_EQ(h.timeCode, 0x123456u);
    EXPECT_EQ(h.decodeOrderIndex, 200);
    EXPECT_EQ(h.pictureOutputDelay, 2);
    EXPECT_EQ(h.pictureQp, 45);
    EXPECT_TRUE(h.fixedPictureQpFlag);
    EXPECT_EQ(h.alphaCOffset, -3);
    EXPECT_EQ(h.betaOffset, 4);
    EXPECT_EQ(h.chromaQuantParamDeltaCb, 1);
    EXPECT_EQ(h.chromaQuantParamDeltaCr, -1);
    EXPECT_EQ(h.rpl[0].numOfRefPic, 1);
    EXPECT_FALSE(h.unparsedFrom.empty());   // weight quant / ALF ... are not parsed
  }
  {
    // P picture with an explicit L0 list, override of the active references, deblocking disabled
    PicSpec p;
    p.intra = false;
    p.codingType = kAvs3CodingTypeP;
    p.rplFlag[0] = false;
    p.explicitRpl[0] = {2, 2};
    p.rplIdx[1] = 1;
    p.override = true;
    p.active[0] = 2;
    p.qp = 50;
    p.lfDisable = true;
    p.cqDisable = true;
    p.tid = 3;
    std::vector<uint8_t> pl = picPayload(s, p);
    Avs3PictureHeader h;
    ASSERT_TRUE(parseAvs3PictureHeader(pl.data(), pl.size(), kAvs3InterPictureHeader, &seq, &h));
    EXPECT_TRUE(h.complete);
    EXPECT_EQ(h.pictureType(), mats::PictureType::P);
    EXPECT_FALSE(h.refPicListSetFlag[0]);
    EXPECT_EQ(h.rpl[0].numOfRefPic, 2);
    EXPECT_EQ(h.rpl[0].deltaDoi[1], 4);
    EXPECT_EQ(h.refPicListSetIdx[1], 1);
    EXPECT_EQ(h.rpl[1].numOfRefPic, 2);
    EXPECT_TRUE(h.numRefIdxActiveOverrideFlag);
    EXPECT_EQ(h.numRefIdxActive[0], 2);
    EXPECT_EQ(h.temporalId, 3);
    EXPECT_EQ(h.pictureQp, 50);
    EXPECT_TRUE(h.loopFilterDisableFlag);
    EXPECT_TRUE(h.chromaQuantParamDisableFlag);
  }
  {
    // B picture, default active references, not random access decodable
    PicSpec p;
    p.intra = false;
    p.codingType = kAvs3CodingTypeB;
    p.randomAccessDecodable = false;
    p.rplIdx[0] = 2;
    p.qp = 40;
    std::vector<uint8_t> pl = picPayload(s, p);
    Avs3PictureHeader h;
    ASSERT_TRUE(parseAvs3PictureHeader(pl.data(), pl.size(), kAvs3InterPictureHeader, &seq, &h));
    EXPECT_TRUE(h.complete);
    EXPECT_EQ(h.pictureType(), mats::PictureType::B);
    EXPECT_FALSE(h.randomAccessDecodableFlag);
    EXPECT_EQ(h.refPicListSetIdx[0], 2);
    EXPECT_EQ(h.numRefIdxActive[0], 2);
    EXPECT_EQ(h.numRefIdxActive[1], 1);
    EXPECT_EQ(h.pictureQp, 40);
  }
  {
    // field coded sequence, interlaced B field picture
    SeqSpec fs = s;
    fs.progressive = false;
    fs.fieldCoded = true;
    std::vector<uint8_t> fpl = seqPayload(fs);
    Avs3SequenceHeader fseq;
    ASSERT_TRUE(parseAvs3SequenceHeader(fpl.data(), fpl.size(), &fseq));
    PicSpec p;
    p.intra = false;
    p.codingType = kAvs3CodingTypeB;
    p.progressive = false;
    p.structure = 0;
    p.topFieldPicture = true;
    p.qp = 41;
    std::vector<uint8_t> pl = picPayload(fs, p);
    Avs3PictureHeader h;
    ASSERT_TRUE(parseAvs3PictureHeader(pl.data(), pl.size(), kAvs3InterPictureHeader, &fseq, &h));
    EXPECT_TRUE(h.complete);
    EXPECT_FALSE(h.progressiveFrame);
    EXPECT_EQ(h.pictureStructure, 0);
    EXPECT_TRUE(h.topFieldPictureFlag);
    EXPECT_EQ(h.pictureQp, 41);
  }
  {
    // without a sequence header only the sequence independent fields are parsed
    PicSpec p;
    p.intra = false;
    p.codingType = kAvs3CodingTypeB;
    std::vector<uint8_t> pl = picPayload(s, p);
    Avs3PictureHeader h;
    EXPECT_FALSE(parseAvs3PictureHeader(pl.data(), pl.size(), kAvs3InterPictureHeader, nullptr, &h));
    EXPECT_EQ(h.pictureType(), mats::PictureType::B);
    EXPECT_FALSE(h.valid);
    EXPECT_NE(h.unparsedFrom.find("no sequence header"), std::string::npos);
  }
  {
    // library pictures enabled: the picture header is not parsed beyond time_code
    SeqSpec ls = s;
    ls.libraryEnable = true;
    std::vector<uint8_t> lpl = seqPayload(ls);
    Avs3SequenceHeader lseq;
    ASSERT_TRUE(parseAvs3SequenceHeader(lpl.data(), lpl.size(), &lseq));
    EXPECT_TRUE(lseq.libraryPictureEnableFlag);
    EXPECT_TRUE(lseq.toolsParsed);
    PicSpec p;
    std::vector<uint8_t> pl = picPayload(s, p);
    Avs3PictureHeader h;
    EXPECT_FALSE(parseAvs3PictureHeader(pl.data(), pl.size(), kAvs3IntraPictureHeader, &lseq, &h));
    EXPECT_NE(h.unparsedFrom.find("library"), std::string::npos);
  }
}

// ---------------------------------------------------------------- full stream

TEST(Avs3Parser, StreamPicturesAndAccounting) {
  SeqSpec s;
  std::vector<StreamPic> spec = twoGops();
  std::vector<uint8_t> es = buildStream(s, spec);
  for (size_t chunk : {size_t(0), size_t(1), size_t(7), size_t(333)}) {
    SCOPED_TRACE("chunk " + std::to_string(chunk));
    Avs3Parser p;
    std::vector<Avs3Picture> pics = parseAll(es, chunk, &p);
    ASSERT_EQ(pics.size(), spec.size());
    EXPECT_EQ(p.parseErrorCount(), 0) << p.lastError();
    EXPECT_EQ(p.sequenceHeaderCount(), 2);
    int64_t total = 0, expect = 0;
    for (size_t i = 0; i < pics.size(); ++i) {
      const Avs3Picture& pic = pics[i];
      const PicSpec& ps = spec[i].spec;
      EXPECT_TRUE(pic.header.complete) << i;
      EXPECT_EQ(pic.info.type, ps.intra ? mats::PictureType::I : (ps.codingType == kAvs3CodingTypeB ? mats::PictureType::B : mats::PictureType::P));
      EXPECT_EQ(pic.info.qpMin, ps.qp);
      EXPECT_EQ(pic.header.decodeOrderIndex, ps.doi);
      EXPECT_TRUE(pic.info.pocValid);
      EXPECT_EQ(pic.info.poc, ps.doi + ps.outDelay - 2);
      EXPECT_EQ(pic.patchCount, spec[i].patches);
      EXPECT_EQ(pic.info.sliceCount, spec[i].patches);
      EXPECT_EQ(pic.info.temporalId, ps.tid);
      EXPECT_EQ(pic.sequenceHeaderBefore, ps.intra);
      EXPECT_EQ(pic.info.isKeyFrame, ps.intra);
      EXPECT_EQ((pic.info.flags & kPicRasl) != 0, !ps.randomAccessDecodable);
      EXPECT_EQ(pic.info.width, 1920);
      EXPECT_EQ(pic.info.byteOffset, expect);
      expect = pic.info.byteOffset + pic.info.sizeBytes;
      total += pic.info.sizeBytes;
    }
    EXPECT_EQ(total, int64_t(es.size()));
    EXPECT_TRUE(pics.back().sequenceEnd);
    EXPECT_EQ(pics[0].extensionCount, 1);
    EXPECT_EQ(pics[0].userDataCount, 1);
    EXPECT_EQ(pics[0].info.nalCount, 4 + 2 * 2);   // seq + ext + user data + picture header + 2 x (patch + patch end)
    ASSERT_NE(p.sequenceDisplayExtension(), nullptr);
    EXPECT_EQ(p.sequenceDisplayExtension()->transferCharacteristics, 16);
    EXPECT_TRUE(p.encoderInfo().present);
    EXPECT_EQ(p.encoderInfo().name, "uavs3e");
    EXPECT_DOUBLE_EQ(p.frameRate(), 25.0);
    EXPECT_EQ(p.patchCount(), 14);
    NameValueList params;
    p.encoderParameters(&params);
    bool foundTools = false;
    for (const auto& kv : params) foundTools |= kv.first == "Coding tools" && kv.second.find("affine") != std::string::npos;
    EXPECT_TRUE(foundTools);
    Json h = p.headersJson();
    EXPECT_TRUE(h.contains("sequence_header"));
    EXPECT_TRUE(h.contains("sequence_display_extension"));
  }
}

TEST(Avs3Parser, AnalyzerAutoDetectAndGopStructure) {
  SeqSpec s;
  std::vector<uint8_t> es = buildStream(s, twoGops());
  VideoEsAnalyzer a;
  for (size_t pos = 0; pos < es.size(); pos += 100) a.feed(es.data() + pos, std::min<size_t>(100, es.size() - pos));
  a.flush();
  EXPECT_EQ(a.codec(), CodecId::AVS3);
  EXPECT_EQ(a.streamFormat(), StreamFormat::Avs3Es);
  ASSERT_NE(a.avs3(), nullptr);
  EXPECT_EQ(a.pictureCount(), 10);
  EXPECT_EQ(a.width(), 1920);
  EXPECT_EQ(a.height(), 1080);
  EXPECT_DOUBLE_EQ(a.frameRate(), 25.0);
  GopStats g = a.gopStats();
  EXPECT_EQ(g.pattern, "IPBBIBBPBB");
  EXPECT_EQ(g.iStats.count, 2);
  EXPECT_EQ(g.bStats.count, 6);
  EXPECT_EQ(g.gopCount, 2);
  EXPECT_EQ(g.closedGopCount, 1);
  EXPECT_EQ(g.openGopCount, 1);   // RASL B pictures before the second I picture
  EXPECT_EQ(g.totalBytes, int64_t(es.size()));
  // display order from POC
  const auto& pics = a.pictures();
  ASSERT_EQ(pics.size(), 10u);
  EXPECT_EQ(pics[1].displayIndex, 3);
  EXPECT_EQ(pics[2].displayIndex, 1);
  Json sum = a.summary();
  EXPECT_EQ(sum.get("codec", ""), "avs3");
  EXPECT_EQ(sum.get("format", ""), "avs3");
}

// ---------------------------------------------------------------- detection

TEST(Avs3Parser, DetectionVersusMpeg2) {
  SeqSpec s;
  std::vector<uint8_t> es = buildStream(s, twoGops());
  StreamFormat fmt = StreamFormat::Unknown;
  EXPECT_EQ(detectVideoCodec(es.data(), es.size(), &fmt), CodecId::AVS3);
  EXPECT_EQ(fmt, StreamFormat::Avs3Es);
  EXPECT_EQ(avs3ProbeStream(es.data(), es.size()), 10);
  // joining mid-stream (no sequence header): inter picture start codes 0xB6 still identify AVS3
  const std::vector<StreamPic> all = twoGops();
  std::vector<StreamPic> mid(all.begin() + 1, all.begin() + 4);
  std::vector<uint8_t> noSeq = buildStream(s, mid, false);
  EXPECT_EQ(avs3ProbeStream(noSeq.data(), noSeq.size()), 5);
  EXPECT_EQ(detectVideoCodec(noSeq.data(), noSeq.size()), CodecId::AVS3);
  // MPEG-2: sequence_header 0xB3 + sequence_extension + GOP + picture + slice stays MPEG-2
  std::vector<uint8_t> m2 = {0, 0, 1, 0xB3, 0x2D, 0x01, 0xE0, 0x24, 0xFF, 0xFF, 0xE0, 0x18,  // 720x480, 29.97
                             0, 0, 1, 0xB5, 0x14, 0x8A, 0x00, 0x01, 0x00, 0x00,
                             0, 0, 1, 0xB8, 0x00, 0x08, 0x00, 0x40,
                             0, 0, 1, 0x00, 0x00, 0x0F, 0xFF, 0xF8,
                             0, 0, 1, 0x01, 0x12, 0x34, 0x56, 0x78};
  EXPECT_EQ(detectVideoCodec(m2.data(), m2.size(), &fmt), CodecId::MPEG2Video);
  EXPECT_EQ(avs3ProbeStream(m2.data(), m2.size()), 0);
  std::vector<uint8_t> file;
  if (readFile(std::string(MATS_TESTDATA_DIR) + "/es_mpeg2.m2v", &file).ok() && !file.empty()) {
    file.resize(std::min<size_t>(file.size(), 256 * 1024));
    EXPECT_EQ(detectVideoCodec(file.data(), file.size()), CodecId::MPEG2Video);
    EXPECT_EQ(avs3ProbeStream(file.data(), file.size()), 0);
  }
  EXPECT_EQ(codecIdFromName("avs3"), CodecId::AVS3);
  EXPECT_STREQ(codecIdName(CodecId::AVS3), "avs3");
  EXPECT_TRUE(isVideoCodec(CodecId::AVS3));
}

// ---------------------------------------------------------------- robustness

TEST(Avs3Parser, StructuralErrorsAreReported) {
  SeqSpec s;
  std::vector<uint8_t> es;
  append(es, patch(0, 20));                                                    // patch before any picture
  append(es, unit(kAvs3InterPictureHeader, picPayload(s, PicSpec())));         // picture before sequence header
  append(es, patch(0, 20));
  append(es, unit(0x9A, {0x11, 0x22}));                                        // reserved start code
  append(es, unit(kAvs3SequenceHeader, seqPayload(s)));
  append(es, unit(kAvs3IntraPictureHeader, picPayload(s, PicSpec())));         // picture without patches
  append(es, unit(kAvs3IntraPictureHeader, {0xFF}));                           // truncated picture header
  append(es, patch(0, 10));
  Avs3Parser p;
  std::vector<Avs3Picture> pics = parseAll(es, 5, &p);
  ASSERT_EQ(pics.size(), 3u);
  EXPECT_GT(pics[0].info.parseErrors, 0);      // preamble error + no sequence header + reserved start code
  EXPECT_FALSE(pics[0].header.valid);
  EXPECT_GT(pics[1].info.parseErrors, 0);      // no patch
  EXPECT_TRUE(pics[1].header.complete);
  EXPECT_FALSE(pics[2].header.error.empty());  // truncated
  EXPECT_GE(p.parseErrorCount(), 5);
}

TEST(Avs3Parser, RobustAgainstGarbageAndCorruption) {
  std::mt19937 rng(77);
  for (int iter = 0; iter < 100; ++iter) {
    std::vector<uint8_t> g(1 + rng() % 2000);
    for (auto& b : g) b = uint8_t(rng());
    // sprinkle start codes so that the unit parsers are exercised
    for (int k = 0; k < 10 && g.size() > 8; ++k) {
      size_t at = rng() % (g.size() - 5);
      g[at] = 0;
      g[at + 1] = 0;
      g[at + 2] = 1;
      static const uint8_t kCodes[] = {0xB0, 0xB1, 0xB2, 0xB3, 0xB5, 0xB6, 0xB7, 0x00, 0x05, 0x8F, 0xC0};
      g[at + 3] = kCodes[rng() % sizeof(kCodes)];
    }
    Avs3Parser p;
    parseAll(g, 1 + rng() % 300, &p);
    (void)p.headersJson();
    NameValueList params;
    p.encoderParameters(&params);
  }
  SeqSpec s;
  std::vector<uint8_t> es = buildStream(s, twoGops());
  for (int iter = 0; iter < 100; ++iter) {
    std::vector<uint8_t> d = es;
    for (int k = 0; k < 8; ++k) d[rng() % d.size()] ^= uint8_t(1u << (rng() % 8));
    if (iter % 4 == 0) d.resize(rng() % d.size());
    Avs3Parser p;
    std::vector<Avs3Picture> pics = parseAll(d, 1 + rng() % 500, &p);
    EXPECT_LE(pics.size(), 40u);
    VideoEsAnalyzer a(CodecId::AVS3);
    a.feed(d.data(), d.size());
    a.flush();
    (void)a.summary();
  }
}
