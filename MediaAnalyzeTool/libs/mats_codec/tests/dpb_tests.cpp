#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>

#include "mats/codec/Av1Parser.h"
#include "mats/codec/Dpb.h"
#include "mats/codec/H264Parser.h"
#include "mats/codec/HevcParser.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/codec/Nal.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

void runAnalyzer(VideoEsAnalyzer& a, const std::vector<uint8_t>& es, size_t chunk = 4096) {
  for (size_t pos = 0; pos < es.size(); pos += chunk) a.feed(es.data() + pos, std::min(chunk, es.size() - pos));
  a.flush();
}

// Generic DPB sanity checks (independent of any external decoder).
void checkSnapshots(const VideoEsAnalyzer& a, bool requireNoMissing, int capacitySlack) {
  const auto& pics = a.pictures();
  const auto& snaps = a.dpbSnapshots();
  ASSERT_EQ(snaps.size(), pics.size());
  std::vector<int64_t> outputs;
  for (size_t i = 0; i < snaps.size(); ++i) {
    const DpbSnapshot& s = snaps[i];
    EXPECT_EQ(s.decodeIndex, int64_t(i));
    // DPB size stays within the capacity (current picture not stored yet)
    if (s.dpbCapacity > 0) {
      EXPECT_LE(int(s.entries.size()), s.dpbCapacity - 1 + capacitySlack) << "picture " << i;
    }
    for (int l = 0; l < 2; ++l) {
      const auto& list = l == 0 ? s.refList0 : s.refList1;
      for (const auto& e : list) {
        if (requireNoMissing) {
          EXPECT_FALSE(e.missing) << "picture " << i << " list " << l;
        }
        if (e.missing) continue;
        // lists only reference pictures present in the DPB, marked as reference
        ASSERT_GE(e.dpbIndex, 0);
        ASSERT_LT(size_t(e.dpbIndex), s.entries.size());
        const DpbEntry& d = s.entries[size_t(e.dpbIndex)];
        EXPECT_EQ(d.decodeIndex, e.decodeIndex);
        EXPECT_NE(d.marking & (kDpbShortTerm | kDpbLongTerm), 0u);
        EXPECT_NE(d.marking & kDpbUsedByCurrent, 0u);
        EXPECT_LT(e.decodeIndex, s.decodeIndex);
      }
    }
    // no duplicate pictures in the DPB
    std::set<int64_t> ids;
    for (const auto& e : s.entries)
      if (e.decodeIndex >= 0) {
      EXPECT_TRUE(ids.insert(e.decodeIndex).second);
    }
    outputs.insert(outputs.end(), s.outputDecodeIndices.begin(), s.outputDecodeIndices.end());
  }
  outputs.insert(outputs.end(), a.dpbFinalOutputs().begin(), a.dpbFinalOutputs().end());
  // every shown picture is output exactly once and in display order
  std::vector<int64_t> displayOfOutputs;
  std::set<int64_t> seen;
  for (int64_t d : outputs) {
    EXPECT_TRUE(seen.insert(d).second) << "picture output twice: " << d;
    ASSERT_GE(d, 0);
    ASSERT_LT(size_t(d), pics.size());
    displayOfOutputs.push_back(pics[size_t(d)].displayIndex);
  }
  size_t shown = 0;
  for (const auto& p : pics) shown += (p.isShown && !(p.flags & kPicShowExisting)) ? 1 : 0;
  size_t showExisting = 0;
  for (const auto& p : pics) showExisting += (p.flags & kPicShowExisting) ? 1 : 0;
  if (showExisting == 0) {
    EXPECT_EQ(outputs.size(), shown);
    for (size_t k = 1; k < displayOfOutputs.size(); ++k) {
      EXPECT_LT(displayOfOutputs[k - 1], displayOfOutputs[k]) << "output order differs from display order at " << k;
    }
  }
}

}  // namespace

TEST(Dpb, H264SnapshotsFromX264Stream) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  VideoEsAnalyzer a;
  int callbacks = 0;
  a.setDpbCallback([&](const DpbSnapshot&) { ++callbacks; });
  runAnalyzer(a, es);
  ASSERT_GT(a.pictureCount(), 50);
  EXPECT_TRUE(a.dpbSupported());
  EXPECT_EQ(callbacks, a.pictureCount());
  // H.264 (C.4.5): the DPB may be full when a picture is decoded (the current one is stored after bumping)
  checkSnapshots(a, true, 1);
  // cross-check list sizes against num_ref_idx_active of an independent parse
  H264Parser parser;
  AnnexBSplitter splitter;
  std::vector<H264Picture> pics;
  auto onNal = [&](const AnnexBSplitter::Output& o) {
    NalUnit nal;
    parseNalUnit(NalCodec::AVC, o.data.data(), o.data.size(), &nal);
    nal.streamOffset = o.offset;
    nal.startCodeLen = o.startCodeLen;
    parser.feedNal(nal);
    H264Picture p;
    while (parser.popPicture(&p)) pics.push_back(std::move(p));
  };
  splitter.feed(es.data(), es.size(), onNal);
  splitter.flush(onNal);
  parser.flush();
  H264Picture p;
  while (parser.popPicture(&p)) pics.push_back(std::move(p));
  ASSERT_EQ(pics.size(), a.dpbSnapshots().size());
  int bWithBothDirections = 0;
  for (size_t i = 0; i < pics.size(); ++i) {
    const DpbSnapshot& s = a.dpbSnapshots()[i];
    const H264SliceHeader& sh = pics[i].slices.front();
    int t = sh.sliceTypeMod5();
    if (t == 2) {
      EXPECT_TRUE(s.refList0.empty());
      EXPECT_TRUE(s.refList1.empty());
    } else {
      EXPECT_EQ(int(s.refList0.size()), sh.numRefIdxL0Active) << i;
      if (t == 1) {
        EXPECT_EQ(int(s.refList1.size()), sh.numRefIdxL1Active) << i;
      } else {
        EXPECT_TRUE(s.refList1.empty());
      }
    }
    if (t == 1 && !s.refList0.empty() && !s.refList1.empty()) {
      // default B list order: closest past picture first in L0, closest future picture first in L1
      if (!sh.refPicListModificationL0 && s.refList0[0].poc < s.poc && s.refList1[0].poc > s.poc) ++bWithBothDirections;
    }
    if (t == 0 && !sh.refPicListModificationL0 && s.refList0.size() >= 2) {
      // P list: descending frame_num (most recent first)
      EXPECT_GT(s.refList0[0].decodeIndex, s.refList0[1].decodeIndex);
    }
  }
  EXPECT_GT(bWithBothDirections, 10);
  // resolved snapshot: display indices filled
  DpbSnapshot r;
  ASSERT_TRUE(a.dpbSnapshot(10, &r));
  EXPECT_GE(r.displayIndex, 0);
  for (const auto& e : r.entries) EXPECT_GE(e.displayIndex, 0);
  Json j = r.toJson();
  EXPECT_TRUE(j["entries"].isArray());
  EXPECT_TRUE(j["ref_list0"].isArray());
}

TEST(Dpb, HevcSnapshotsFromX265Stream) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  VideoEsAnalyzer a;
  runAnalyzer(a, es, 10000);
  ASSERT_GT(a.pictureCount(), 50);
  checkSnapshots(a, true, 0);
  const HevcSps* sps = a.hevc()->activeSps();
  ASSERT_NE(sps, nullptr);
  int maxDec = sps->ordering.back().maxDecPicBufferingMinus1 + 1;
  int lists = 0;
  for (const auto& s : a.dpbSnapshots()) {
    EXPECT_EQ(s.dpbCapacity, maxDec);
    if (s.type == mats::PictureType::P || s.type == mats::PictureType::B) {
      ++lists;
      EXPECT_EQ(int(s.refList0.size()), s.numRefIdxActive[0]);
      EXPECT_GT(s.numRefIdxActive[0], 0);
      if (s.type == mats::PictureType::B) {
        EXPECT_EQ(int(s.refList1.size()), s.numRefIdxActive[1]);
      }
      // the RPS marks every picture used by the current one
      for (const auto& e : s.refList0) EXPECT_NE(s.entries[size_t(e.dpbIndex)].marking & kDpbUsedByCurrent, 0u);
    }
  }
  EXPECT_GT(lists, 50);
  // independent cross-check of the list sizes with HevcParser slice headers
  HevcParser parser;
  AnnexBSplitter splitter;
  std::vector<int> numL0;
  auto drain = [&]() {
    HevcPicture p;
    while (parser.popPicture(&p)) {
      int n = 0;
      for (const auto& sh : p.slices)
        if (!sh.dependentSliceSegment && sh.sliceType != 2) {
          n = sh.numRefIdxL0Active;
          break;
        }
      numL0.push_back(n);
    }
  };
  auto onNal = [&](const AnnexBSplitter::Output& o) {
    NalUnit nal;
    parseNalUnit(NalCodec::HEVC, o.data.data(), o.data.size(), &nal);
    nal.streamOffset = o.offset;
    nal.startCodeLen = o.startCodeLen;
    parser.feedNal(nal);
    drain();
  };
  splitter.feed(es.data(), es.size(), onNal);
  splitter.flush(onNal);
  parser.flush();
  drain();
  ASSERT_EQ(numL0.size(), a.dpbSnapshots().size());
  for (size_t i = 0; i < numL0.size(); ++i) EXPECT_EQ(int(a.dpbSnapshots()[i].refList0.size()), numL0[i]) << i;
}

TEST(Dpb, Mpeg2Anchors) {
  std::vector<uint8_t> es;
  if (!loadFile("es_mpeg2.m2v", &es)) GTEST_SKIP() << "es_mpeg2.m2v missing";
  VideoEsAnalyzer a;
  runAnalyzer(a, es);
  ASSERT_GT(a.pictureCount(), 50);
  checkSnapshots(a, false, 1);
  int b = 0;
  for (const auto& s : a.dpbSnapshots()) {
    EXPECT_LE(s.entries.size(), 2u);
    if (s.type == mats::PictureType::P) {
      ASSERT_EQ(s.refList0.size(), 1u);
      EXPECT_FALSE(s.refList0[0].missing);
    }
    if (s.type == mats::PictureType::B) {
      ASSERT_EQ(s.refList1.size(), 1u);
      EXPECT_FALSE(s.refList1[0].missing);
      if (!s.refList0[0].missing) {
        ++b;
        EXPECT_LT(s.refList0[0].decodeIndex, s.refList1[0].decodeIndex);
      }
    }
  }
  EXPECT_GT(b, 20);
}

TEST(Dpb, Av1Slots) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.ivf", &es)) GTEST_SKIP() << "es_av1.ivf missing";
  VideoEsAnalyzer a;
  runAnalyzer(a, es);
  ASSERT_GT(a.pictureCount(), 20);
  checkSnapshots(a, true, 1);
  int inter = 0;
  for (const auto& s : a.dpbSnapshots()) {
    EXPECT_LE(s.entries.size(), 8u);
    uint32_t slots = 0;
    for (const auto& e : s.entries) {
      EXPECT_EQ(slots & e.slotMask, 0u);  // a slot holds one frame
      slots |= e.slotMask;
    }
    if (!s.refList0.empty()) {
      ++inter;
      EXPECT_EQ(s.refList0.size(), 4u);
      EXPECT_EQ(s.refList1.size(), 3u);
      EXPECT_EQ(s.refList0[0].name, "LAST_FRAME");
      EXPECT_EQ(s.refList1[2].name, "ALTREF_FRAME");
    }
  }
  EXPECT_GT(inter, 10);
}

// ---------------------------------------------------------------- synthetic H.264 model checks

namespace {
H264Sps syntheticSps(int maxRefFrames) {
  H264Sps sps;
  sps.valid = true;
  sps.levelIdc = 30;
  sps.picWidthInMbs = 40;
  sps.picHeightInMapUnits = 23;
  sps.log2MaxFrameNum = 4;
  sps.maxNumRefFrames = maxRefFrames;
  sps.vuiPresent = true;
  sps.vui.bitstreamRestriction = true;
  sps.vui.maxDecFrameBuffering = maxRefFrames;
  sps.vui.maxNumReorderFrames = 0;
  return sps;
}
H264Picture syntheticPic(bool idr, int frameNum, int poc, int sliceType, bool ref, int numL0) {
  H264Picture p;
  p.idr = idr;
  p.frameNum = uint32_t(frameNum);
  p.picOrderCnt = poc;
  p.nalRefIdc = ref ? 1 : 0;
  p.info.type = sliceType == 2 ? mats::PictureType::I : mats::PictureType::P;
  H264SliceHeader sh;
  sh.sliceType = sliceType;
  sh.frameNum = uint32_t(frameNum);
  sh.numRefIdxL0Active = numL0;
  p.slices.push_back(sh);
  return p;
}
}  // namespace

TEST(Dpb, H264SlidingWindowAndMmco) {
  H264Sps sps = syntheticSps(2);
  H264DpbModel m;
  DpbSnapshot s = m.process(syntheticPic(true, 0, 0, 2, true, 0), &sps, 0);
  EXPECT_TRUE(s.entries.empty());
  s = m.process(syntheticPic(false, 1, 2, 0, true, 1), &sps, 1);
  ASSERT_EQ(s.refList0.size(), 1u);
  EXPECT_EQ(s.refList0[0].decodeIndex, 0);
  s = m.process(syntheticPic(false, 2, 4, 0, true, 2), &sps, 2);
  ASSERT_EQ(s.refList0.size(), 2u);
  EXPECT_EQ(s.refList0[0].decodeIndex, 1);  // highest PicNum first
  EXPECT_EQ(s.refList0[1].decodeIndex, 0);
  // sliding window with max_num_ref_frames = 2: picture 0 is dropped when 2 is stored
  s = m.process(syntheticPic(false, 3, 6, 0, true, 2), &sps, 3);
  ASSERT_EQ(s.refList0.size(), 2u);
  EXPECT_EQ(s.refList0[0].decodeIndex, 2);
  EXPECT_EQ(s.refList0[1].decodeIndex, 1);
  for (const auto& e : s.entries) EXPECT_NE(e.decodeIndex, 0);
  // MMCO 1 removes picture 2 (picNumX = 4 - 1 - 1 = 2), then ref_pic_list_modification brings picture 3 to idx 0
  H264Picture p4 = syntheticPic(false, 4, 8, 0, true, 2);
  p4.slices[0].decRefPicMarking.adaptiveRefPicMarkingMode = true;
  H264Mmco op;
  op.op = 1;
  op.differenceOfPicNumsMinus1 = 1;
  p4.slices[0].decRefPicMarking.mmco.push_back(op);
  p4.slices[0].refPicListModificationL0 = true;
  H264RefPicListModification mod;
  mod.modificationOfPicNumsIdc = 0;
  mod.value = 1;  // picNum = 4 - 2 = 2 -> picture 2 first
  p4.slices[0].rplmL0.push_back(mod);
  mod.modificationOfPicNumsIdc = 3;
  p4.slices[0].rplmL0.push_back(mod);
  s = m.process(p4, &sps, 4);
  ASSERT_EQ(s.refList0.size(), 2u);
  EXPECT_EQ(s.refList0[0].decodeIndex, 2);
  EXPECT_EQ(s.refList0[1].decodeIndex, 3);
  s = m.process(syntheticPic(false, 5, 10, 0, true, 2), &sps, 5);
  std::set<int64_t> refs;
  for (const auto& e : s.entries)
    if (e.marking & kDpbShortTerm) refs.insert(e.decodeIndex);
  EXPECT_EQ(refs, (std::set<int64_t>{3, 4}));  // picture 2 removed by MMCO 1, picture 1 by the sliding window earlier
}

TEST(Analyzer, ExplicitCodecMatchesAutoDetect) {
  struct Case {
    const char* file;
    CodecId codec;
  };
  const Case cases[] = {{"es_h264.264", CodecId::H264},
                        {"es_hevc.265", CodecId::HEVC},
                        {"es_mpeg2.m2v", CodecId::MPEG2Video},
                        {"es_av1.ivf", CodecId::AV1},
                        {"es_av1.obu", CodecId::AV1}};
  int ran = 0;
  for (const auto& c : cases) {
    std::vector<uint8_t> es;
    if (!loadFile(c.file, &es)) continue;
    ++ran;
    VideoEsAnalyzer autoA;
    runAnalyzer(autoA, es, 3000);
    VideoEsAnalyzer explicitA(c.codec);
    runAnalyzer(explicitA, es, 3000);
    VideoEsAnalyzer setA;
    setA.setCodec(c.codec);
    runAnalyzer(setA, es, 1 << 20);
    EXPECT_EQ(autoA.codec(), c.codec) << c.file;
    EXPECT_GT(autoA.pictureCount(), 10) << c.file;
    EXPECT_EQ(explicitA.pictureCount(), autoA.pictureCount()) << c.file;
    EXPECT_EQ(setA.pictureCount(), autoA.pictureCount()) << c.file;
    EXPECT_EQ(explicitA.width(), autoA.width()) << c.file;
    EXPECT_EQ(explicitA.gopStats().pattern, autoA.gopStats().pattern) << c.file;
    EXPECT_EQ(explicitA.syntaxUnits().size(), autoA.syntaxUnits().size()) << c.file;
    EXPECT_EQ(explicitA.parseErrorCount(), autoA.parseErrorCount()) << c.file;
  }
  if (ran == 0) GTEST_SKIP() << "no test streams";
}

TEST(Analyzer, StreamViewerUnitsAndTrees) {
  std::vector<uint8_t> es;
  if (!loadFile("es_hevc.265", &es)) GTEST_SKIP() << "es_hevc.265 missing";
  VideoEsAnalyzer::Options opt;
  opt.retainStreamBytes = true;
  VideoEsAnalyzer a(CodecId::Unknown, opt);
  runAnalyzer(a, es, 5000);
  const auto& units = a.syntaxUnits();
  ASSERT_GT(units.size(), 100u);
  EXPECT_EQ(units.back().endOffset(), int64_t(es.size()));
  // a slice of the 20th picture: tree uses the parameter sets seen before
  int64_t sliceUnit = -1;
  for (const auto& u : units)
    if (u.isVcl && a.pictureIndexOfUnit(u.index) == 20) {
      sliceUnit = u.index;
      break;
    }
  ASSERT_GE(sliceUnit, 0);
  SyntaxElement tree;
  ASSERT_TRUE(a.syntaxTree(sliceUnit, &tree).ok());
  EXPECT_EQ(tree.find("error"), nullptr);
  ASSERT_NE(tree.find("slice_segment_header()"), nullptr);
  const SyntaxElement* qp = tree.find("SliceQpY");
  ASSERT_NE(qp, nullptr);
  EXPECT_EQ(double(qp->numeric), a.pictures()[20].qp);  // single slice pictures
  std::vector<uint8_t> bytes;
  ASSERT_TRUE(a.unitBytes(sliceUnit, &bytes));
  EXPECT_EQ(bytes.size(), size_t(a.syntaxUnit(sliceUnit)->size));
  EXPECT_EQ(bytes[0], 0);
  // caller supplied bytes give the same tree
  SyntaxElement tree2;
  ASSERT_TRUE(a.syntaxTree(sliceUnit, bytes.data(), bytes.size(), &tree2).ok());
  EXPECT_EQ(tree2.nodeCount(), tree.nodeCount());
  // without retention unitBytes fails but trees from external bytes work
  VideoEsAnalyzer b;
  runAnalyzer(b, es, 5000);
  EXPECT_FALSE(b.unitBytes(sliceUnit, &bytes));
  SyntaxElement tree3;
  ASSERT_TRUE(b.syntaxTree(sliceUnit, es.data() + b.syntaxUnit(sliceUnit)->offset, b.syntaxUnit(sliceUnit)->size, &tree3).ok());
  EXPECT_EQ(tree3.nodeCount(), tree.nodeCount());
}

TEST(Analyzer, Av1StreamViewerUsesParsedFrameHeaders) {
  std::vector<uint8_t> es;
  if (!loadFile("es_av1.obu", &es)) GTEST_SKIP() << "es_av1.obu missing";
  VideoEsAnalyzer::Options opt;
  opt.retainStreamBytes = true;
  VideoEsAnalyzer a(CodecId::AV1, opt);
  runAnalyzer(a, es, 7000);
  int traced = 0;
  for (const auto& u : a.syntaxUnits()) {
    if (u.kind != SyntaxUnitKind::Av1Obu || (u.type != kAv1ObuFrame && u.type != kAv1ObuFrameHeader)) continue;
    SyntaxElement t;
    ASSERT_TRUE(a.syntaxTree(u.index, &t).ok());
    EXPECT_EQ(t.find("error"), nullptr) << "unit " << u.index;
    ++traced;
  }
  EXPECT_GT(traced, 20);
}
