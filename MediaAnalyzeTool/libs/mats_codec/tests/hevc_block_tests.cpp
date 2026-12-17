// HevcBlockParser tests: CABAC slice data parsing sync, motion vectors / QP / modes against FFmpeg reference
// checksums, bit accounting, statistics / overlays / JSON, robustness against corrupted input.
//
// Fixtures (tests/data/hevcblk/*.265) are x265 encodes of FFmpeg's synthetic testsrc2 pattern, see
// tests/data/hevcblk/generate.sh. The expected PU / CU checksums were computed from an instrumented FFmpeg 8.1
// HEVC decoder that dumped, per decoded picture, every prediction unit (x, y, w, h, pred_flag, mv/ref_idx per
// used list) and every coding unit (x, y, size, QpY, pred mode, part mode, IntraPredModeY[0]) in decoding order;
// the values are hashed with FNV-1a 64 over little endian int32 (see puHash() / cuHash() below).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/BlockOverlay.h"
#include "mats/codec/HevcBlockParser.h"

using namespace mats::codec;

namespace {

#ifndef MATS_HEVCBLK_FIXTURES_DIR
#define MATS_HEVCBLK_FIXTURES_DIR ""
#endif

std::vector<uint8_t> readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return {};
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string fixture(const std::string& name) { return std::string(MATS_HEVCBLK_FIXTURES_DIR) + "/" + name; }

struct Fnv {
  uint64_t h = 0xcbf29ce484222325ull;
  void add(int32_t v) {
    uint32_t u = uint32_t(v);
    for (int i = 0; i < 4; ++i) {
      h ^= (u >> (8 * i)) & 0xFF;
      h *= 0x100000001b3ull;
    }
  }
};

uint64_t puHash(const std::vector<HevcPictureBlocks>& pics, size_t* count) {
  Fnv f;
  *count = 0;
  for (const auto& p : pics) {
    f.add(p.poc);
    for (const auto& pu : p.pus) {
      if (pu.interDir == 0) continue;
      ++*count;
      f.add(pu.x);
      f.add(pu.y);
      f.add(pu.w);
      f.add(pu.h);
      f.add(pu.interDir);
      for (int l = 0; l < 2; ++l) {
        if (!pu.usesList(l)) continue;
        f.add(pu.mv[l].x);
        f.add(pu.mv[l].y);
        f.add(pu.refIdx[l]);
      }
    }
  }
  return f.h;
}

uint64_t cuHash(const std::vector<HevcPictureBlocks>& pics, size_t* count) {
  Fnv f;
  *count = 0;
  for (const auto& p : pics) {
    f.add(p.poc);
    for (const auto& cu : p.cus) {
      ++*count;
      f.add(cu.x);
      f.add(cu.y);
      f.add(cu.size());
      f.add(cu.qpY);
      f.add(int(cu.predMode));
      f.add(int(cu.partMode));
      f.add((cu.isIntra() && !cu.pcm) ? cu.intraLuma[0] : 1);
    }
  }
  return f.h;
}

struct ParseResult {
  std::vector<HevcPictureBlocks> pics;
  HevcBlockParser::Counters counters;
  HevcBlockStats stream;
};

ParseResult parseBuffer(const std::vector<uint8_t>& data, size_t chunk = 0) {
  ParseResult r;
  HevcBlockParser parser;
  parser.setPictureCallback([&r](HevcPictureBlocks& p) { r.pics.push_back(std::move(p)); });
  if (chunk == 0) {
    parser.feedAnnexB(data.data(), data.size());
  } else {
    for (size_t pos = 0; pos < data.size(); pos += chunk)
      parser.feedAnnexB(data.data() + pos, std::min(chunk, data.size() - pos));
  }
  parser.flush();
  r.counters = parser.counters();
  r.stream = parser.streamStats();
  return r;
}

struct FixtureRef {
  const char* file;
  size_t pictures;
  size_t pus;
  size_t cus;
  uint64_t puHash;
  uint64_t cuHash;
};

// Reference values from the instrumented FFmpeg decoder (see the file header).
const FixtureRef kFixtures[] = {
    {"bframes_aq.265", 12, 1259, 1224, 0xd9dda456abe8b579ull, 0x673c4d8a857bc3d9ull},
    {"cqp_slices_10bit.265", 6, 583, 882, 0x4b2cbb8b6feada84ull, 0xff98a62935c57092ull},
    {"ctu16_tskip.265", 5, 398, 576, 0xdf49924f2555b7c6ull, 0x7a6f3a32cb3466dcull},
    {"lossless_intra.265", 3, 60, 342, 0xb381add8af87ff4dull, 0x28a78bbdd84b5d35ull},
    {"main422_10.265", 4, 205, 366, 0x56633750e4670088ull, 0xec8d4422803714dbull},
    {"pan.265", 8, 430, 653, 0x034263838fd9f4d6ull, 0x80b8acc6f9d75e5bull},
};

bool haveFixtures() { return !readFile(fixture("pan.265")).empty(); }

}  // namespace

// ------------------------------------------------------------------------------------------------ sync + reference

TEST(HevcBlock, FixturesParseInSyncAndMatchFfmpeg) {
  if (!haveFixtures()) GTEST_SKIP() << "fixtures missing: " << MATS_HEVCBLK_FIXTURES_DIR;
  int64_t slices = 0, inSync = 0;
  for (const FixtureRef& ref : kFixtures) {
    SCOPED_TRACE(ref.file);
    std::vector<uint8_t> data = readFile(fixture(ref.file));
    ASSERT_FALSE(data.empty());
    ParseResult r = parseBuffer(data);
    slices += r.counters.slices;
    inSync += r.counters.slicesInSync;
    EXPECT_EQ(r.counters.slicesFailed, 0);
    EXPECT_EQ(r.counters.slicesInSync, r.counters.slices);
    EXPECT_EQ(r.counters.missingReferences, 0);
    ASSERT_EQ(r.pics.size(), ref.pictures);
    for (const auto& p : r.pics) {
      EXPECT_TRUE(p.complete);
      EXPECT_TRUE(p.syncOk);
      EXPECT_TRUE(p.errors.empty()) << (p.errors.empty() ? "" : p.errors.front());
    }
    size_t nPu = 0, nCu = 0;
    EXPECT_EQ(puHash(r.pics, &nPu), ref.puHash);
    EXPECT_EQ(cuHash(r.pics, &nCu), ref.cuHash);
    EXPECT_EQ(nPu, ref.pus);
    EXPECT_EQ(nCu, ref.cus);
  }
  EXPECT_EQ(slices, inSync);
  std::printf("[hevc_block] fixture slices in exact sync: %lld / %lld\n", (long long)inSync, (long long)slices);
}

TEST(HevcBlock, ChunkedFeedingGivesIdenticalResults) {
  if (!haveFixtures()) GTEST_SKIP();
  std::vector<uint8_t> data = readFile(fixture("bframes_aq.265"));
  ParseResult whole = parseBuffer(data);
  for (size_t chunk : {size_t(1), size_t(7), size_t(188), size_t(4096)}) {
    ParseResult part = parseBuffer(data, chunk);
    size_t a = 0, b = 0;
    EXPECT_EQ(puHash(part.pics, &a), puHash(whole.pics, &b)) << chunk;
    EXPECT_EQ(cuHash(part.pics, &a), cuHash(whole.pics, &b)) << chunk;
  }
}

TEST(HevcBlock, NalFeedingAndPullMode) {
  if (!haveFixtures()) GTEST_SKIP();
  std::vector<uint8_t> data = readFile(fixture("cqp_slices_10bit.265"));
  std::vector<NalUnitRef> refs;
  findNalUnits(data.data(), data.size(), &refs);
  ASSERT_FALSE(refs.empty());
  HevcBlockParser parser;
  for (const NalUnitRef& r : refs) EXPECT_TRUE(parser.feedNal(data.data() + r.offset, r.size, int64_t(r.offset)).ok());
  parser.flush();
  std::vector<HevcPictureBlocks> pics;
  HevcPictureBlocks p;
  while (parser.popPicture(&p)) pics.push_back(std::move(p));
  ASSERT_EQ(pics.size(), 6u);
  size_t n = 0;
  EXPECT_EQ(puHash(pics, &n), 0x4b2cbb8b6feada84ull);
  EXPECT_EQ(pics[0].slices.size(), 2u);  // slices=3 on a 2 CTU row picture: one slice per CTU row
  EXPECT_GE(pics[1].slices[1].streamOffset, 0);
}

// ------------------------------------------------------------------------------------------------ QP

TEST(HevcBlock, ConstantQpWithoutAqEqualsSliceQp) {
  if (!haveFixtures()) GTEST_SKIP();
  ParseResult r = parseBuffer(readFile(fixture("cqp_slices_10bit.265")));
  ASSERT_FALSE(r.pics.empty());
  for (const auto& p : r.pics) {
    EXPECT_EQ(p.bitDepthLuma, 10);
    for (const auto& ctu : p.ctus) {
      const int sliceQp = p.slices[size_t(ctu.sliceIdx)].sliceQpY;
      for (int i = ctu.firstCu; i < ctu.firstCu + ctu.numCu; ++i) {
        const HevcCuInfo& cu = p.cus[size_t(i)];
        if (cu.transquantBypass) continue;
        ASSERT_EQ(int(cu.qpY), sliceQp) << "poc " << p.poc << " cu " << cu.x << "," << cu.y;
      }
    }
  }
}

TEST(HevcBlock, AdaptiveQuantisationVariesQpWithinRange) {
  if (!haveFixtures()) GTEST_SKIP();
  ParseResult r = parseBuffer(readFile(fixture("bframes_aq.265")));
  const HevcBlockStats& s = r.stream;
  EXPECT_LT(s.qpMin, s.qpMax);
  EXPECT_GE(s.qpMin, 0);
  EXPECT_LE(s.qpMax, 51);
  bool deltaCoded = false;
  for (const auto& p : r.pics)
    for (const auto& cu : p.cus) deltaCoded = deltaCoded || cu.cuQpDeltaCoded;
  EXPECT_TRUE(deltaCoded);
  // per picture QP stays close to the slice QP
  for (const auto& p : r.pics)
    for (const auto& cu : p.cus) EXPECT_LE(std::abs(int(cu.qpY) - p.slices[0].sliceQpY), 26);
}

// ------------------------------------------------------------------------------------------------ motion

TEST(HevcBlock, PanDominantMotionMatchesKnownSpeed) {
  if (!haveFixtures()) GTEST_SKIP();
  // A static picture seen through a window moving right by 4 pixels per frame: content of the previous picture
  // is found 4 pixels to the right, i.e. mv = (+16, 0) in quarter samples for references at POC - 1.
  ParseResult r = parseBuffer(readFile(fixture("pan.265")));
  int checked = 0;
  for (const auto& p : r.pics) {
    if (p.sliceType == 2) continue;
    std::map<std::pair<int, int>, uint64_t> hist;
    for (const auto& pu : p.pus)
      if (pu.usesList(0) && pu.refPoc[0] == p.poc - 1) hist[{pu.mv[0].x, pu.mv[0].y}] += uint64_t(pu.w) * pu.h;
    ASSERT_FALSE(hist.empty());
    auto best = std::max_element(hist.begin(), hist.end(),
                                 [](const auto& a, const auto& b) { return a.second < b.second; });
    EXPECT_EQ(best->first.first, 16) << "poc " << p.poc;
    EXPECT_EQ(best->first.second, 0) << "poc " << p.poc;
    ++checked;
  }
  EXPECT_GE(checked, 5);
}

TEST(HevcBlock, MotionVectorsConsistentWithCandidates) {
  if (!haveFixtures()) GTEST_SKIP();
  ParseResult r = parseBuffer(readFile(fixture("bframes_aq.265")));
  int amvp = 0, merge = 0;
  for (const auto& p : r.pics) {
    for (const auto& pu : p.pus) {
      if (pu.interDir == 0) continue;
      ASSERT_GT(pu.numCand, 0);
      const HevcMvCandidate* c = &p.candidates[size_t(pu.firstCand)];
      if (pu.merge) {
        ++merge;
        ASSERT_LT(pu.mergeIdx, pu.numCand);
        const HevcMvCandidate& m = c[pu.mergeIdx];
        uint8_t flags = m.predFlags;
        if (flags == 3 && pu.w + pu.h == 12) flags = 1;  // 8x4 / 4x8 bi-prediction restriction
        EXPECT_EQ(pu.interDir, flags);
        for (int l = 0; l < 2; ++l)
          if (pu.usesList(l)) {
            EXPECT_EQ(pu.mv[l], m.mv[l]);
            EXPECT_EQ(pu.refIdx[l], m.refIdx[l]);
          }
      } else {
        ++amvp;
        int k = 0;
        for (int l = 0; l < 2; ++l) {
          if (!pu.usesList(l)) continue;
          ASSERT_GE(pu.mvpFlag[l], 0);
          const HevcMvCandidate& cand = c[2 * k + pu.mvpFlag[l]];
          EXPECT_EQ(cand.list, l);
          EXPECT_EQ(pu.mvp[l], cand.mv[l]);
          EXPECT_EQ(int(pu.mv[l].x), int(int16_t(pu.mvp[l].x + pu.mvd[l].x)));
          EXPECT_EQ(int(pu.mv[l].y), int(int16_t(pu.mvp[l].y + pu.mvd[l].y)));
          ++k;
        }
      }
    }
  }
  EXPECT_GT(amvp, 20);
  EXPECT_GT(merge, 20);
}

// ------------------------------------------------------------------------------------------------ structure

TEST(HevcBlock, BlocksTileThePictureAndLookupsWork) {
  if (!haveFixtures()) GTEST_SKIP();
  for (const char* name : {"bframes_aq.265", "main422_10.265", "ctu16_tskip.265", "lossless_intra.265"}) {
    SCOPED_TRACE(name);
    ParseResult r = parseBuffer(readFile(fixture(name)));
    for (const auto& p : r.pics) {
      uint64_t cuArea = 0;
      for (size_t i = 0; i < p.cus.size(); ++i) {
        const HevcCuInfo& cu = p.cus[i];
        cuArea += uint64_t(cu.size()) * cu.size();
        uint64_t puArea = 0, tuArea = 0;
        for (int k = cu.firstPu; k < cu.firstPu + cu.numPu; ++k) puArea += uint64_t(p.pus[size_t(k)].w) * p.pus[size_t(k)].h;
        for (int k = cu.firstTu; k < cu.firstTu + cu.numTu; ++k) tuArea += uint64_t(p.tus[size_t(k)].size()) * p.tus[size_t(k)].size();
        EXPECT_EQ(puArea, uint64_t(cu.size()) * cu.size());
        if (cu.rqtRootCbf) {
          EXPECT_EQ(tuArea, uint64_t(cu.size()) * cu.size());
        }
        EXPECT_EQ(cu.bits, cu.predBits + cu.transformBits);
        // lookups at the CU corners
        EXPECT_EQ(p.cuIndexAt(cu.x, cu.y), int(i));
        EXPECT_EQ(p.cuIndexAt(cu.x + cu.size() - 1, cu.y + cu.size() - 1), int(i));
        const HevcPuInfo* pu = p.puAt(cu.x, cu.y);
        ASSERT_NE(pu, nullptr);
        EXPECT_EQ(pu->cuIdx, int(i));
        if (cu.numTu) {
          const HevcTuInfo* tu = p.tuAt(cu.x, cu.y);
          ASSERT_NE(tu, nullptr);
          EXPECT_EQ(tu->cuIdx, int(i));
        }
      }
      EXPECT_EQ(cuArea, uint64_t(p.width) * p.height);
      EXPECT_EQ(p.cuAt(-1, 0), nullptr);
      EXPECT_EQ(p.cuAt(p.width, 0), nullptr);
      // bit accounting: CTU sizes add up to the slice data size (alignment bits between substreams excepted)
      for (const auto& s : p.slices) {
        uint64_t sum = 0;
        for (int c = s.firstCtu; c < s.firstCtu + s.numCtu; ++c) {
          const HevcCtuInfo& ctu = p.ctus[size_t(c)];
          sum += ctu.bits;
          EXPECT_EQ(ctu.bits, ctu.predBits + ctu.transformBits + ctu.otherBits);
        }
        EXPECT_LE(sum, s.dataBits);
        EXPECT_GE(sum + 8 * uint64_t(s.numEntryPoints), s.dataBits);
      }
    }
  }
}

TEST(HevcBlock, TransquantBypassAndIntraModes) {
  if (!haveFixtures()) GTEST_SKIP();
  ParseResult r = parseBuffer(readFile(fixture("lossless_intra.265")));
  ASSERT_FALSE(r.pics.empty());
  const auto& p = r.pics[0];
  EXPECT_EQ(p.sliceType, 2);
  for (const auto& cu : p.cus) {
    EXPECT_TRUE(cu.transquantBypass);
    EXPECT_TRUE(cu.isIntra());
    for (int i = 0; i < cu.numIntraPu(); ++i) EXPECT_LT(cu.intraLuma[i], 35);
  }
  EXPECT_GT(r.stream.cuTransquantBypass.count, 0u);
  uint64_t modes = 0;
  for (const auto& m : r.stream.intraLumaModes) modes += m.count;
  EXPECT_EQ(modes, r.stream.puIntra.count - r.stream.puPcm.count);
}

// ------------------------------------------------------------------------------------------------ stats / JSON

TEST(HevcBlock, StatisticsOverlaysAndJson) {
  if (!haveFixtures()) GTEST_SKIP();
  ParseResult r = parseBuffer(readFile(fixture("bframes_aq.265")));
  HevcBlockStats acc;
  for (const auto& p : r.pics) acc.addPicture(p);
  const HevcBlockStats& s = r.stream;
  EXPECT_EQ(acc.cuTotal.count, s.cuTotal.count);
  EXPECT_EQ(acc.mvCount, s.mvCount);
  EXPECT_EQ(s.pictures, r.pics.size());
  EXPECT_EQ(s.puL0.count + s.puL1.count + s.puBi.count + s.puSkip.count, s.puInterTotal.count);
  EXPECT_EQ(s.puDirAll[0].count + s.puDirAll[1].count + s.puDirAll[2].count, s.puInterTotal.count);
  EXPECT_LE(s.puMerged.count, s.puL0.count + s.puL1.count + s.puBi.count);
  EXPECT_EQ(s.cuIntra.area + s.cuInter.area + s.cuSkip.area, s.pictureArea);
  EXPECT_EQ(s.mvCountList[0] + s.mvCountList[1], s.mvCount);
  uint64_t refUse = 0;
  for (const auto& l : s.refIdx)
    for (const auto& e : l) refUse += e.count;
  EXPECT_EQ(refUse, s.mvCount);
  EXPECT_GT(s.puBi.count, 0u);
  EXPECT_GT(s.ctuBitsMax, s.ctuBitsMin);
  EXPECT_NEAR(s.intraPercent() + s.interPercent() + s.skipPercent(), 100.0, 1e-6);
  // syntax element bit estimates add up to the measured slice data size within 2 %
  EXPECT_GT(s.syntax.measuredBits, 0u);
  EXPECT_LT(std::abs(s.syntax.residual()), 0.02 * double(s.syntax.measuredBits));
  EXPECT_GT(s.syntax.bins[size_t(HevcSyntaxElement::SigCoeffFlag)], 0u);
  EXPECT_GT(s.syntax.bins[size_t(HevcSyntaxElement::SplitCuFlag)], 0u);

  const HevcPictureBlocks& p = r.pics[1];
  std::vector<HevcOverlayRect> rects;
  p.cuRects(&rects);
  EXPECT_EQ(rects.size(), p.cus.size());
  p.puRects(&rects);
  EXPECT_EQ(rects.size(), p.pus.size());
  p.tuRects(&rects);
  EXPECT_EQ(rects.size(), p.tus.size());
  std::vector<HevcMvArrow> arrows;
  p.mvArrows(&arrows);
  size_t used = 0;
  for (const auto& pu : p.pus) used += size_t(pu.usesList(0)) + size_t(pu.usesList(1));
  EXPECT_EQ(arrows.size(), used);
  for (const auto& a : arrows) {
    const HevcPuInfo& pu = p.pus[size_t(a.puIndex)];
    EXPECT_FLOAT_EQ(a.x1 - a.x0, float(pu.mv[a.list].x) / 4.0f);
    EXPECT_FLOAT_EQ(a.y1 - a.y0, float(pu.mv[a.list].y) / 4.0f);
  }

  BlockOverlay ov;
  p.toOverlay(&ov);
  EXPECT_EQ(ov.codec, "HEVC");
  EXPECT_EQ(ov.codingBlocks.size(), p.cus.size());
  EXPECT_EQ(ov.predictionBlocks.size(), p.pus.size());
  EXPECT_EQ(ov.vectors.size(), used);
  EXPECT_EQ(ov.transforms.size(), p.tus.size());
  EXPECT_LE(ov.qpMin, ov.qpMax);
  for (const auto& v : ov.vectors) {
    const OverlayBlock& b = ov.predictionBlocks[v.blockIndex];
    const HevcPuInfo& pu = p.pus[b.index];
    EXPECT_FLOAT_EQ(v.dx, float(pu.mv[v.list].x) / 4.0f);
    EXPECT_NE(b.category, BlockCategory::Intra);
  }
  const HevcPuInfo& anyPu = p.pus[p.pus.size() / 2];
  const OverlayBlock* cb = ov.codingBlockAt(anyPu.x, anyPu.y);
  ASSERT_NE(cb, nullptr);
  EXPECT_EQ(int(cb->index), anyPu.cuIdx);
  EXPECT_EQ(cb->qp, p.cus[size_t(anyPu.cuIdx)].qpY);

  mats::Json j = s.toJson();
  EXPECT_TRUE(j["pu_type_inter"]["Pred_BI"].isObject());
  EXPECT_TRUE(j["mv"]["max_abs_x"].isNumber());
  EXPECT_TRUE(j["syntax_bits"]["elements"].isArray());
  EXPECT_TRUE(j["qp"]["histogram"].isArray());
  mats::Json pj = p.toJson(true);
  EXPECT_EQ(pj["cus"].size(), p.cus.size());
  const HevcPuInfo& pu0 = p.pus[0];
  mats::Json bi = p.blockInfoJson(pu0.x, pu0.y);
  EXPECT_TRUE(bi["ctu"].isObject());
  EXPECT_TRUE(bi["cu"]["part_mode"].isString());
  EXPECT_TRUE(bi["pu"].isObject());
}

TEST(HevcBlock, RefListProviderOverride) {
  if (!haveFixtures()) GTEST_SKIP();
  std::vector<uint8_t> data = readFile(fixture("bframes_aq.265"));
  ParseResult base = parseBuffer(data);
  // Supply the same lists the RPS based construction produced: results must be identical.
  std::map<std::pair<int, uint32_t>, HevcRefListOverride> lists;
  for (const auto& p : base.pics)
    for (const auto& s : p.slices) {
      HevcRefListOverride o;
      for (int l = 0; l < 2; ++l) {
        o.poc[l] = s.refPocList[l];
        for (uint8_t lt : s.refIsLongTerm[l]) o.isLongTerm[l].push_back(lt != 0);
      }
      lists[{p.poc, s.segmentAddress}] = o;
    }
  HevcBlockParser parser;
  int calls = 0;
  parser.setRefListProvider([&](const HevcSliceHeader& sh, int32_t poc, HevcRefListOverride* out) {
    auto it = lists.find({poc, sh.sliceSegmentAddress});
    if (it == lists.end()) return false;
    *out = it->second;
    ++calls;
    return true;
  });
  std::vector<HevcPictureBlocks> pics;
  parser.setPictureCallback([&](HevcPictureBlocks& p) { pics.push_back(std::move(p)); });
  parser.feedAnnexB(data.data(), data.size());
  parser.flush();
  size_t a = 0, b = 0;
  EXPECT_GT(calls, 0);
  EXPECT_EQ(puHash(pics, &a), puHash(base.pics, &b));
}

// ------------------------------------------------------------------------------------------------ robustness

TEST(HevcBlock, CorruptedAndTruncatedInputIsSafe) {
  if (!haveFixtures()) GTEST_SKIP();
  std::mt19937 rng(20261207);
  int runs = 0;
  for (const FixtureRef& ref : kFixtures) {
    const std::vector<uint8_t> orig = readFile(fixture(ref.file));
    ASSERT_FALSE(orig.empty());
    for (int iter = 0; iter < 12; ++iter) {
      std::vector<uint8_t> d = orig;
      switch (iter % 4) {
        case 0:
          for (int i = 0; i < 16; ++i) d[rng() % d.size()] ^= uint8_t(1u << (rng() % 8));
          break;
        case 1:
          d.resize(rng() % d.size());
          break;
        case 2: {
          size_t pos = rng() % d.size();
          for (size_t i = 0; i < 300 && pos + i < d.size(); ++i) d[pos + i] = uint8_t(rng());
          break;
        }
        default: {
          size_t pos = rng() % d.size();
          for (size_t i = 0; i < 3000 && pos + i < d.size(); ++i) d[pos + i] = 0;
          break;
        }
      }
      ParseResult r = parseBuffer(d, 1 + rng() % 3000);
      for (const auto& p : r.pics) {
        (void)p.stats();
        (void)p.toJson(true);
        EXPECT_LE(p.ctus.size(), p.ctuIndexByRs.size());
      }
      ++runs;
    }
  }
  EXPECT_EQ(runs, int(sizeof(kFixtures) / sizeof(kFixtures[0])) * 12);

  // a truncated slice reports an error and is never "in sync"
  std::vector<uint8_t> d = readFile(fixture("pan.265"));
  std::vector<NalUnitRef> refs;
  findNalUnits(d.data(), d.size(), &refs);
  HevcBlockParser parser;
  bool sawError = false;
  for (const NalUnitRef& r : refs) {
    NalUnit nal;
    parseNalUnit(NalCodec::HEVC, d.data() + r.offset, r.size, &nal);
    size_t size = nal.isVcl() ? r.size / 2 : r.size;
    sawError = !parser.feedNal(d.data() + r.offset, size).ok() || sawError;
  }
  parser.flush();
  EXPECT_TRUE(sawError);
  EXPECT_EQ(parser.counters().slicesInSync, 0);
  EXPECT_GT(parser.counters().slices, 0);

  // degenerate inputs
  HevcBlockParser empty;
  empty.feedAnnexB(nullptr, 0);
  const uint8_t garbage[] = {0, 0, 1, 0x40, 0x01, 0xFF, 0xFF, 0, 0, 1, 0x26, 0x01, 0xAF, 0x00, 0x00, 0x01, 0x02};
  empty.feedAnnexB(garbage, sizeof(garbage));
  empty.flush();
  EXPECT_FALSE(empty.feedNal(garbage, 1).ok());
}

// ------------------------------------------------------------------------------------------------ external streams

TEST(HevcBlock, TestdataStreamsParseInSync) {
  int checked = 0;
  for (const char* name : {"es_hevc.265", "es_hevc10.265"}) {
    std::vector<uint8_t> data = readFile(std::string(MATS_TESTDATA_DIR) + "/" + name);
    if (data.empty()) continue;
    SCOPED_TRACE(name);
    ParseResult r = parseBuffer(data);
    EXPECT_GT(r.counters.slices, 0);
    EXPECT_EQ(r.counters.slicesInSync, r.counters.slices);
    ++checked;
  }
  if (!checked) GTEST_SKIP() << "testdata not generated (tools/gen_testdata.sh)";
}

TEST(HevcBlock, GeneratedX265StreamsParseInSync) {
  // Optional: only when ffmpeg with libx265 is in PATH.
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path dir = fs::temp_directory_path(ec) / "mats_hevcblk_test";
  fs::create_directories(dir, ec);
#ifdef _WIN32
  const std::string nul = " >NUL 2>&1";
#else
  const std::string nul = " >/dev/null 2>&1";
#endif
  struct Cfg {
    const char* name;
    const char* params;
  };
  const Cfg cfgs[] = {{"wpp_b", "bframes=3:wpp=1"},
                      {"slices", "slices=4:bframes=2"},
                      {"intra", "keyint=1"},
                      {"amp_sao_off", "amp=1:rect=1:sao=0:bframes=2:wpp=0"}};
  int generated = 0;
  int64_t slices = 0, inSync = 0;
  for (const Cfg& c : cfgs) {
    fs::path out = dir / (std::string(c.name) + ".265");
    std::string cmd = "ffmpeg -hide_banner -loglevel error -f lavfi -i testsrc2=size=320x240:rate=25 -frames:v 8 "
                      "-c:v libx265 -x265-params log-level=error:" +
                      std::string(c.params) + " -f hevc -y \"" + out.string() + "\"" + nul;
    if (std::system(cmd.c_str()) != 0) continue;
    std::vector<uint8_t> data = readFile(out.string());
    if (data.empty()) continue;
    ++generated;
    ParseResult r = parseBuffer(data);
    slices += r.counters.slices;
    inSync += r.counters.slicesInSync;
    EXPECT_EQ(r.counters.slicesInSync, r.counters.slices) << c.name;
  }
  fs::remove_all(dir, ec);
  if (!generated) GTEST_SKIP() << "ffmpeg with libx265 not available";
  EXPECT_EQ(inSync, slices);
}
