// H264BlockParser tests: slice data sync on committed x264 fixtures (CAVLC / CABAC, MBAFF, 4:2:2 / 4:4:4, 10-bit,
// monochrome, lossless / I_PCM), API modes, overlay / lookup helpers, statistics, JSON and robustness against
// corrupted input. MV / QP exactness against FFmpeg is checked by mats_codec_h264_ffmpeg_tests.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/H264BlockInfo.h"
#include "mats/codec/Nal.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string fixture(const char* name) { return std::string(MATS_H264BLK_TEST_DATA_DIR) + "/" + name; }

std::vector<std::string> allFixtures() {
  std::vector<std::string> out;
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(MATS_H264BLK_TEST_DATA_DIR, ec))
    if (e.path().extension() == ".264") out.push_back(e.path().string());
  std::sort(out.begin(), out.end());
  return out;
}

bool load(const std::string& path, std::vector<uint8_t>* out) { return readFile(path, out).ok() && !out->empty(); }

struct Parsed {
  std::vector<H264PictureBlocks> pics;
  H264BlockParser::Counters counters;
  int64_t errors = 0;
  H264BlockStats total;
};

Parsed parseAll(const std::vector<uint8_t>& data, bool callback = true) {
  Parsed r;
  H264BlockParser p;
  if (callback) p.setPictureCallback([&](const H264PictureBlocks& pic) { r.pics.push_back(pic); });
  p.feedAnnexB(data.data(), data.size());
  p.flush();
  if (!callback) {
    H264PictureBlocks pic;
    while (p.popPicture(&pic)) r.pics.push_back(std::move(pic));
  }
  r.counters = p.counters();
  r.errors = p.errorCount();
  r.total = p.streamStats().total();
  return r;
}

#define LOAD_OR_SKIP(path, data)                                         \
  std::vector<uint8_t> data;                                             \
  if (!load(path, &data)) GTEST_SKIP() << "missing fixture " << (path);

}  // namespace

TEST(H264Block, Names) {
  EXPECT_STREQ(h264MbTypeName(kH264MbINxN), "I_NxN");
  EXPECT_STREQ(h264MbTypeName(kH264MbIPcm), "I_PCM");
  EXPECT_STREQ(h264MbTypeName(1), "I_16x16_0_0_0");
  EXPECT_STREQ(h264MbTypeName(24), "I_16x16_3_2_1");
  EXPECT_STREQ(h264MbTypeName(kH264MbPFirst + 1), "P_L0_L0_16x8");
  EXPECT_STREQ(h264MbTypeName(kH264MbPSkip), "P_Skip");
  EXPECT_STREQ(h264MbTypeName(kH264MbBDirect16x16), "B_Direct_16x16");
  EXPECT_STREQ(h264MbTypeName(kH264MbBFirst + 21), "B_Bi_Bi_8x16");
  EXPECT_STREQ(h264MbTypeName(kH264MbB8x8), "B_8x8");
  EXPECT_STREQ(h264MbTypeName(kH264MbBSkip), "B_Skip");
  EXPECT_STREQ(h264SubMbTypeName(false, 3), "P_L0_4x4");
  EXPECT_STREQ(h264SubMbTypeName(true, 0), "B_Direct_8x8");
  EXPECT_STREQ(h264SubMbTypeName(true, 12), "B_Bi_4x4");
  EXPECT_STREQ(h264Intra4x4ModeName(8), "Horizontal_Up");
  EXPECT_STREQ(h264SyntaxClassName(H264SyntaxClass::Mvd), "mvd");
  EXPECT_STREQ(blockCategoryName(BlockCategory::InterBi), "Bi");
}

TEST(H264Block, FixturesSyncCompletely) {
  const auto files = allFixtures();
  if (files.empty()) GTEST_SKIP() << "no fixtures";
  for (const std::string& f : files) {
    SCOPED_TRACE(f);
    std::vector<uint8_t> data;
    ASSERT_TRUE(load(f, &data));
    const Parsed r = parseAll(data);
    ASSERT_FALSE(r.pics.empty());
    EXPECT_EQ(r.errors, 0);
    EXPECT_EQ(r.counters.slices, r.counters.slicesSynced);
    EXPECT_EQ(r.counters.slicesParsed, r.counters.slices);
    EXPECT_EQ(r.counters.mbsParsed, r.counters.mbsExpected);
    for (const H264PictureBlocks& pic : r.pics) {
      EXPECT_TRUE(pic.complete()) << "picture " << pic.decodeIndex;
      for (const H264SliceBlockInfo& s : pic.slices) {
        EXPECT_TRUE(s.parsed && s.synced) << s.error;
        EXPECT_EQ(s.dataBitPos + s.dataBits, s.rbspBits);   // slice data ends exactly at the stop bit
      }
    }
  }
}

TEST(H264Block, FixtureFeatures) {
  struct Expect {
    const char* name;
    bool cabac, mbaff;
    int chroma, bitDepth;
  };
  const Expect cases[] = {{"cavlc_baseline_slices.264", false, false, 1, 8}, {"cavlc_mbaff_8x8.264", false, true, 1, 8},
                          {"cabac_mbaff_temporal.264", true, true, 1, 8},    {"cabac_high10_aq.264", true, false, 1, 10},
                          {"cabac_422_8x8.264", true, false, 2, 8},          {"cavlc_444_8x8.264", false, false, 3, 8},
                          {"cabac_mono.264", true, false, 0, 8}};
  for (const Expect& e : cases) {
    SCOPED_TRACE(e.name);
    LOAD_OR_SKIP(fixture(e.name), data);
    const Parsed r = parseAll(data);
    ASSERT_FALSE(r.pics.empty());
    bool anyMbaff = false;
    for (const auto& p : r.pics) {
      EXPECT_EQ(p.cabac, e.cabac);
      EXPECT_EQ(p.chromaFormatIdc, e.chroma);
      EXPECT_EQ(p.bitDepthLuma, e.bitDepth);
      anyMbaff = anyMbaff || p.mbaff;
    }
    EXPECT_EQ(anyMbaff, e.mbaff);
  }
  // MBAFF fixture must contain field macroblock pairs, B pictures and direct macroblocks
  {
    LOAD_OR_SKIP(fixture("cabac_mbaff_temporal.264"), data);
    const Parsed r = parseAll(data);
    EXPECT_GT(r.total.pictureType[2], 0u);
    uint64_t fieldMbs = 0;
    for (const auto& p : r.pics)
      for (const auto& mb : p.mbs) fieldMbs += mb.fieldMb ? 1 : 0;
    EXPECT_GT(fieldMbs, 0u);
    EXPECT_GT(r.total.mbCategory[size_t(BlockCategory::Skip)].count + r.total.mbCategory[size_t(BlockCategory::Direct)].count, 0u);
  }
  // lossless 4:4:4 and I_PCM
  {
    LOAD_OR_SKIP(fixture("cabac_pcm_lossless.264"), data);
    const Parsed r = parseAll(data);
    EXPECT_GT(r.total.pcm.count, 0u);
  }
  {
    LOAD_OR_SKIP(fixture("cabac_444_lossless.264"), data);
    const Parsed r = parseAll(data);
    bool lossless = false;
    for (const auto& p : r.pics)
      for (const auto& mb : p.mbs) lossless = lossless || mb.lossless;
    EXPECT_TRUE(lossless);
  }
}

TEST(H264Block, CallbackPullAndPerNalFeedAgree) {
  LOAD_OR_SKIP(fixture("cabac_main_bpyramid.264"), data);
  const Parsed a = parseAll(data, true);
  const Parsed b = parseAll(data, false);
  // per NAL feeding with stream offsets
  std::vector<H264PictureBlocks> c;
  {
    H264BlockParser p;
    std::vector<NalUnitRef> refs;
    findNalUnits(data.data(), data.size(), &refs);
    for (const auto& r : refs) {
      NalUnit nal;
      ASSERT_TRUE(parseNalUnit(NalCodec::AVC, data.data() + r.offset, r.size, &nal));
      nal.streamOffset = int64_t(r.offset);
      EXPECT_TRUE(p.feedNal(nal).ok());
      H264PictureBlocks pic;
      while (p.popPicture(&pic)) c.push_back(std::move(pic));
    }
    p.flush();
    H264PictureBlocks pic;
    while (p.popPicture(&pic)) c.push_back(std::move(pic));
  }
  ASSERT_EQ(a.pics.size(), b.pics.size());
  ASSERT_EQ(a.pics.size(), c.size());
  for (size_t i = 0; i < a.pics.size(); ++i) {
    EXPECT_EQ(a.pics[i].poc, b.pics[i].poc);
    EXPECT_EQ(a.pics[i].poc, c[i].poc);
    ASSERT_EQ(a.pics[i].mbs.size(), c[i].mbs.size());
    ASSERT_EQ(a.pics[i].partitions.size(), c[i].partitions.size());
    for (size_t m = 0; m < a.pics[i].mbs.size(); ++m) {
      EXPECT_EQ(a.pics[i].mbs[m].mbType, c[i].mbs[m].mbType);
      EXPECT_EQ(a.pics[i].mbs[m].qpY, c[i].mbs[m].qpY);
      EXPECT_EQ(a.pics[i].mbs[m].bits, c[i].mbs[m].bits);
    }
    for (size_t k = 0; k < a.pics[i].partitions.size(); ++k) {
      EXPECT_EQ(a.pics[i].partitions[k].mv[0][0], c[i].partitions[k].mv[0][0]);
      EXPECT_EQ(a.pics[i].partitions[k].mv[1][1], c[i].partitions[k].mv[1][1]);
    }
  }
}

TEST(H264Block, MacroblockContentsAreConsistent) {
  for (const char* name : {"cabac_high_spatial.264", "cavlc_mbaff_8x8.264", "cabac_mbaff_bff.264", "cavlc_high_8x8_b.264"}) {
    SCOPED_TRACE(name);
    LOAD_OR_SKIP(fixture(name), data);
    const Parsed r = parseAll(data);
    for (const H264PictureBlocks& pic : r.pics) {
      int qpOff = 6 * (pic.bitDepthLuma - 8);
      uint64_t mbBits = 0;
      for (const H264MbInfo& mb : pic.mbs) {
        ASSERT_TRUE(mb.decoded);
        EXPECT_GE(mb.qpY, -qpOff);
        EXPECT_LE(mb.qpY, 51);
        EXPECT_GE(mb.bits, mb.bitsPred + mb.bitsResidual);
        mbBits += mb.bits;
        if (mb.isIntra()) {
          EXPECT_EQ(mb.numPartitions, 0);
          if (mb.mbType == kH264MbINxN) {
            for (int i = 0; i < 16; ++i) {
              EXPECT_GE(mb.intraModes[i], 0);
              EXPECT_LE(mb.intraModes[i], 8);
            }
          }
          continue;
        }
        ASSERT_GT(mb.numPartitions, 0);
        int area = 0;
        for (uint32_t i = 0; i < mb.numPartitions; ++i) {
          const H264Partition& p = pic.partitions[mb.firstPartition + i];
          area += p.w * p.h;
          EXPECT_TRUE(p.predFlag(0) || p.predFlag(1));
          if (p.direct || mb.isSkip()) {
            for (int l = 0; l < 2; ++l) EXPECT_TRUE(p.mvd[l][0] == 0 && p.mvd[l][1] == 0);
          }
          if (pic.pictureType == 'P') {
            EXPECT_FALSE(p.predFlag(1));
          }
        }
        EXPECT_EQ(area, 256);
      }
      uint64_t sliceBits = 0;
      for (const auto& s : pic.slices) sliceBits += s.dataBits;
      EXPECT_EQ(mbBits, sliceBits);   // macroblock bits add up to the slice data size exactly
    }
  }
}

TEST(H264Block, LookupAndOverlay) {
  for (const char* name : {"cabac_high_temporal.264", "cabac_mbaff_temporal.264"}) {
    SCOPED_TRACE(name);
    LOAD_OR_SKIP(fixture(name), data);
    const Parsed r = parseAll(data);
    for (const H264PictureBlocks& pic : r.pics) {
      BlockOverlay ov;
      pic.toOverlay(&ov);
      EXPECT_EQ(ov.codec, "H.264");
      EXPECT_EQ(ov.codingBlocks.size(), pic.mbs.size());
      size_t vectors = 0, partBlocks = 0;
      for (const auto& mb : pic.mbs) {
        if (mb.isIntra()) {
          ++partBlocks;
          continue;
        }
        partBlocks += mb.numPartitions;
        for (uint32_t i = 0; i < mb.numPartitions; ++i) {
          const auto& p = pic.partitions[mb.firstPartition + i];
          vectors += size_t(p.predFlag(0)) + size_t(p.predFlag(1));
        }
      }
      EXPECT_EQ(ov.vectors.size(), vectors);
      EXPECT_EQ(ov.predictionBlocks.size(), partBlocks);
      EXPECT_LE(ov.qpMin, ov.qpMax);
      // every macroblock centre maps back to the macroblock (MBAFF: storage position)
      for (const auto& mb : pic.mbs) {
        // field MBs of an MBAFF pair own the lines of their parity inside the 32 line pair
        const int px = mb.x + 5;
        const int py = (pic.mbaff && mb.fieldMb) ? (mb.mbY / 2) * 32 + 2 * 3 + int(mb.mbAddr & 1) : mb.y + 7;
        const H264MbInfo* found = pic.mbAt(px, py);
        ASSERT_NE(found, nullptr);
        EXPECT_EQ(found->mbAddr, mb.mbAddr);
        const H264MbInfo* m2 = nullptr;
        const H264Partition* part = pic.partitionAt(px, py, &m2);
        if (m2 && !m2->isIntra()) {
          EXPECT_NE(part, nullptr);
        }
      }
      const OverlayBlock* b = ov.codingBlockAt(1, 1);
      ASSERT_NE(b, nullptr);
      EXPECT_EQ(b->index, 0u);
    }
  }
}

TEST(H264Block, StatisticsAndBitAccounting) {
  for (const char* name : {"cavlc_high_8x8_b.264", "cabac_main_bpyramid.264", "cabac_pcm_lossless.264"}) {
    SCOPED_TRACE(name);
    LOAD_OR_SKIP(fixture(name), data);
    const Parsed r = parseAll(data);
    const H264BlockStats& t = r.total;
    EXPECT_EQ(t.pictures, r.pics.size());
    EXPECT_EQ(t.mbTotal.count, uint64_t(r.counters.mbsParsed));
    uint64_t typeSum = 0, catSum = 0, qpSum = 0;
    for (const auto& v : t.mbType) typeSum += v.count;
    for (const auto& v : t.mbCategory) catSum += v.count;
    for (const auto& v : t.qpHist) qpSum += v.count;
    EXPECT_EQ(typeSum, t.mbTotal.count);
    EXPECT_EQ(catSum, t.mbTotal.count);
    EXPECT_EQ(qpSum, t.mbTotal.count);
    EXPECT_LE(t.qpMin, t.qpMax);
    EXPECT_GE(t.qpAvg(), double(t.qpMin));
    EXPECT_LE(t.qpAvg(), double(t.qpMax));
    EXPECT_EQ(t.slices, t.slicesSynced);
    // the per syntax element estimates add up to the measured slice data size (CAVLC exact except stop bits)
    ASSERT_GT(t.sliceDataBits, 0u);
    EXPECT_LT(std::fabs(t.bitsResidual()), 0.01 * double(t.sliceDataBits) + 64.0);
    // inter partition areas cover the inter macroblocks
    uint64_t partArea = 0;
    for (const auto& v : t.partSize) partArea += v.area;
    uint64_t interArea = 0;
    for (const auto& pic : r.pics)
      for (const auto& mb : pic.mbs) interArea += mb.isInter() ? 256 : 0;
    EXPECT_EQ(partArea, interArea);
    EXPECT_LE(t.mvAll.zero, t.mvAll.count);
    // stream accumulator: per type sums equal the total
    H264BlockStats sum;
    for (const auto& pic : r.pics) sum.add(pic.stats);
    EXPECT_EQ(sum.mbTotal.count, t.mbTotal.count);
    EXPECT_EQ(sum.mbBits, t.mbBits);
    const Json j = t.toJson();
    EXPECT_TRUE(j.contains("mb_types"));
    EXPECT_TRUE(j.contains("mv"));
    EXPECT_TRUE(j.contains("qp"));
    EXPECT_TRUE(j["bits"].contains("elements"));
    EXPECT_EQ(j["bits"]["elements"].size(), size_t(kH264SyntaxClassCount));
  }
}

TEST(H264Block, JsonOutput) {
  LOAD_OR_SKIP(fixture("cabac_high_spatial.264"), data);
  const Parsed r = parseAll(data);
  ASSERT_GT(r.pics.size(), 2u);
  for (const auto& pic : r.pics) {
    const Json j = pic.toJson(true);
    std::string err;
    const Json back = Json::parse(j.dump(), &err);
    EXPECT_TRUE(err.empty()) << err;
    EXPECT_EQ(back["mbs"].size(), pic.mbs.size());
    EXPECT_EQ(back["slices"].size(), pic.slices.size());
    EXPECT_TRUE(back["complete"].asBool());
    const Json mb = pic.mbJson(pic.mbs[pic.mbs.size() / 2]);
    EXPECT_TRUE(mb.contains("mb_type"));
    EXPECT_TRUE(mb.contains("qp_y"));
    EXPECT_TRUE(mb.contains("bits"));
  }
  H264BlockStatsAccumulator acc;
  for (const auto& pic : r.pics) acc.add(pic);
  const Json a = acc.toJson();
  EXPECT_TRUE(a.contains("total"));
  EXPECT_TRUE(a.contains("B"));
  EXPECT_EQ(acc.total().pictures, r.pics.size());
}

TEST(H264Block, TruncatedAndUnsupportedInput) {
  LOAD_OR_SKIP(fixture("cavlc_baseline_slices.264"), data);
  // truncated in the middle of the stream: last picture incomplete, errors reported, no crash
  std::vector<uint8_t> cut(data.begin(), data.begin() + std::ptrdiff_t(data.size() * 2 / 3));
  const Parsed r = parseAll(cut);
  EXPECT_GT(r.pics.size(), 0u);
  EXPECT_GT(r.errors, 0);
  // slice data partitioning NAL types are reported as unsupported
  std::vector<uint8_t> dp = data;
  std::vector<NalUnitRef> refs;
  findNalUnits(dp.data(), dp.size(), &refs);
  for (const auto& ref : refs) {
    if ((dp[ref.offset] & 0x1F) == kH264NalSliceNonIdr) {
      dp[ref.offset] = uint8_t((dp[ref.offset] & 0xE0) | kH264NalSliceDpA);
      break;
    }
  }
  H264BlockParser p;
  p.feedAnnexB(dp.data(), dp.size());
  p.flush();
  EXPECT_EQ(p.counters().slicesUnsupported, 1);
  // reset() clears state
  p.reset();
  EXPECT_EQ(p.counters().slices, 0);
  EXPECT_EQ(p.errorCount(), 0);
}

TEST(H264Block, FuzzCorruptedStreamsNeverCrash) {
  const auto files = allFixtures();
  if (files.empty()) GTEST_SKIP() << "no fixtures";
  std::mt19937 rng(0x264B10C);
  int iterations = 0;
  int64_t totalErrors = 0;
  for (const std::string& f : files) {
    std::vector<uint8_t> data;
    ASSERT_TRUE(load(f, &data));
    std::vector<NalUnitRef> refs;
    findNalUnits(data.data(), data.size(), &refs);
    for (int it = 0; it < 12; ++it, ++iterations) {
      std::vector<uint8_t> d = data;
      const int mode = it % 6;
      std::uniform_int_distribution<size_t> pos(0, d.size() - 1);
      if (mode == 0) {   // random bit flips everywhere (incl. headers)
        for (int k = 0; k < 8; ++k) {
          const size_t q = pos(rng);
          d[q] = uint8_t(d[q] ^ (1u << (rng() % 8)));
        }
      } else if (mode == 1) {   // burst errors in slice data
        for (const auto& r : refs) {
          if ((d[r.offset] & 0x1F) != 1 && (d[r.offset] & 0x1F) != 5) continue;
          if (rng() % 3) continue;
          const size_t start = r.offset + 3 + rng() % std::max<size_t>(1, r.size - 3);
          for (size_t k = start; k < std::min(start + 6, r.offset + r.size); ++k) d[k] = uint8_t(rng());
        }
      } else if (mode == 2) {   // truncate NAL units
        std::vector<uint8_t> out;
        for (const auto& r : refs) {
          out.insert(out.end(), {0, 0, 0, 1});
          const size_t n = (rng() % 4 == 0) ? 1 + rng() % r.size : r.size;
          out.insert(out.end(), d.begin() + std::ptrdiff_t(r.offset), d.begin() + std::ptrdiff_t(r.offset + n));
        }
        d.swap(out);
      } else if (mode == 3) {   // drop / duplicate / reorder NAL units
        std::vector<size_t> order;
        for (size_t i = 0; i < refs.size(); ++i) {
          const unsigned c = rng() % 8;
          if (c == 0) continue;
          order.push_back(i);
          if (c == 1) order.push_back(i);
        }
        if (order.size() > 3) std::swap(order[1 + rng() % (order.size() - 2)], order[1 + rng() % (order.size() - 2)]);
        std::vector<uint8_t> out;
        for (size_t i : order) {
          out.insert(out.end(), {0, 0, 0, 1});
          out.insert(out.end(), d.begin() + std::ptrdiff_t(refs[i].offset),
                     d.begin() + std::ptrdiff_t(refs[i].offset + refs[i].size));
        }
        d.swap(out);
      } else if (mode == 4) {   // random bytes replacing the second half
        for (size_t k = d.size() / 2; k < d.size(); ++k) d[k] = uint8_t(rng());
      } else {   // zeroed regions / fake start codes
        for (int k = 0; k < 4; ++k) {
          const size_t p0 = pos(rng);
          for (size_t q = p0; q < std::min(d.size(), p0 + 5); ++q) d[q] = (q == p0 + 3) ? 1 : 0;
        }
      }
      H264BlockParser p;
      int pics = 0;
      p.setPictureCallback([&](const H264PictureBlocks& pic) {
        ++pics;
        BlockOverlay ov;
        pic.toOverlay(&ov);
        (void)pic.toJson(false);
        (void)pic.mbAt(pic.width / 2, pic.height / 2);
      });
      p.feedAnnexB(d.data(), d.size());
      p.flush();
      totalErrors += p.errorCount();
      EXPECT_LE(p.counters().slicesSynced, p.counters().slices);
    }
  }
  // pure garbage
  for (int it = 0; it < 20; ++it, ++iterations) {
    std::vector<uint8_t> g(2000 + rng() % 4000);
    for (auto& b : g) b = uint8_t(rng());
    for (int k = 0; k < 20; ++k) {
      const size_t p0 = rng() % (g.size() - 5);
      g[p0] = 0;
      g[p0 + 1] = 0;
      g[p0 + 2] = 1;
      g[p0 + 3] = uint8_t((rng() % 3 == 0) ? 0x65 : ((rng() % 2) ? 0x67 : 0x41));
    }
    H264BlockParser p;
    p.feedAnnexB(g.data(), g.size());
    p.flush();
  }
  EXPECT_GT(totalErrors, 0);
  EXPECT_GT(iterations, 100);
}
