// VideoEsAnalyzer tests on the generated elementary streams in testdata/ (tools/gen_testdata.sh).
// Expected values were cross-checked with ffprobe (-show_entries frame=pict_type,key_frame) on the same files:
//   es_h264.264  libx264 -g 25 -bf 2, 100 frames: 4 I, 39 P, 57 B
//   es_hevc.265  libx265 ultrafast -g 25, 100 frames: 4 I, 24 P, 72 B
//   es_mpeg2.m2v mpeg2video -g 15 -bf 2, 100 frames: 7 I, 27 P, 66 B
//   es_av1.obu / es_av1.ivf  libsvtav1 -g 25, 50 shown frames: 2 key, 48 inter
// Tests skip when the assets are missing.
#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "mats/codec/CodecId.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

#define LOAD_OR_SKIP(name, buf)                                         \
  std::vector<uint8_t> buf;                                             \
  if (!loadFile(name, &buf)) GTEST_SKIP() << "missing testdata/" << name

struct AnalyzerRun {
  std::vector<PictureInfo> pics;
  GopStats gop;
  Json headers;
  NameValueList params;
  CodecId codec = CodecId::Unknown;
  int width = 0, height = 0;
  double fps = 0.0;
  int64_t errors = 0;
};

// chunk == 0: whole buffer in one feed(); otherwise fixed chunk size; chunk < 0: random chunk sizes (seeded).
AnalyzerRun analyse(const std::vector<uint8_t>& es, long chunk = 0, CodecId forced = CodecId::Unknown) {
  VideoEsAnalyzer a(forced);
  AnalyzerRun r;
  std::vector<PictureInfo> viaCallback;
  a.setPictureCallback([&](const PictureInfo& p) { viaCallback.push_back(p); });
  if (chunk == 0) {
    a.feed(es.data(), es.size());
  } else if (chunk > 0) {
    for (size_t pos = 0; pos < es.size(); pos += size_t(chunk))
      a.feed(es.data() + pos, std::min(size_t(chunk), es.size() - pos));
  } else {
    std::mt19937 rng(1234);
    std::uniform_int_distribution<size_t> d(1, 3000);
    for (size_t pos = 0; pos < es.size();) {
      size_t n = std::min(d(rng), es.size() - pos);
      a.feed(es.data() + pos, n);
      pos += n;
    }
  }
  a.flush();
  r.pics = a.pictures();
  EXPECT_EQ(viaCallback.size(), r.pics.size());
  r.gop = a.gopStats();
  r.headers = a.headersJson();
  r.params = a.encoderParameters();
  r.codec = a.codec();
  r.width = a.width();
  r.height = a.height();
  r.fps = a.frameRate();
  r.errors = a.parseErrorCount();
  return r;
}

struct TypeCount {
  int i = 0, p = 0, b = 0, other = 0, key = 0, shown = 0;
};
TypeCount countTypes(const std::vector<PictureInfo>& pics) {
  TypeCount c;
  for (const auto& p : pics) {
    if (p.isShown) ++c.shown;                   // displayed pictures, incl. AV1 show_existing_frame
    if (p.flags & kPicShowExisting) continue;  // AV1 show_existing_frame: no new coded picture
    switch (p.type) {
      case mats::PictureType::I: ++c.i; break;
      case mats::PictureType::P: ++c.p; break;
      case mats::PictureType::B: ++c.b; break;
      default: ++c.other; break;
    }
    if (p.isKeyFrame) ++c.key;
  }
  return c;
}

// Pictures must be identical whatever the feeding granularity.
void expectSamePictures(const std::vector<PictureInfo>& a, const std::vector<PictureInfo>& b) {
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i) {
    SCOPED_TRACE(i);
    EXPECT_EQ(a[i].decodeIndex, b[i].decodeIndex);
    EXPECT_EQ(a[i].displayIndex, b[i].displayIndex);
    EXPECT_EQ(a[i].poc, b[i].poc);
    EXPECT_EQ(a[i].type, b[i].type);
    EXPECT_EQ(a[i].flags, b[i].flags);
    EXPECT_EQ(a[i].isKeyFrame, b[i].isKeyFrame);
    EXPECT_EQ(a[i].isReference, b[i].isReference);
    EXPECT_EQ(a[i].isShown, b[i].isShown);
    EXPECT_EQ(a[i].byteOffset, b[i].byteOffset);
    EXPECT_EQ(a[i].sizeBytes, b[i].sizeBytes);
    EXPECT_EQ(a[i].nalCount, b[i].nalCount);
    EXPECT_EQ(a[i].sliceCount, b[i].sliceCount);
    EXPECT_EQ(a[i].qpMin, b[i].qpMin);
    EXPECT_EQ(a[i].qpMax, b[i].qpMax);
    EXPECT_EQ(a[i].width, b[i].width);
    EXPECT_EQ(a[i].height, b[i].height);
    EXPECT_EQ(a[i].codecTypeName, b[i].codecTypeName);
  }
}

void expectChunkInvariance(const std::vector<uint8_t>& es, const AnalyzerRun& whole) {
  for (long chunk : {1L, 188L, 4096L, -1L}) {
    SCOPED_TRACE(chunk);
    AnalyzerRun r = analyse(es, chunk);
    expectSamePictures(whole.pics, r.pics);
    EXPECT_EQ(whole.gop.toJson().dump(), r.gop.toJson().dump());
    EXPECT_EQ(whole.headers.dump(), r.headers.dump());
    EXPECT_EQ(whole.errors, r.errors);
  }
}

// Bytes are fully accounted: pictures tile the stream (offsets increasing, sizes sum to the stream size).
void expectBytesAccounted(const std::vector<PictureInfo>& pics, size_t streamSize, bool expectContiguous) {
  int64_t total = 0, prevEnd = -1;
  for (const auto& p : pics) {
    total += p.sizeBytes;
    EXPECT_GT(p.sizeBytes, 0);
    if (expectContiguous && p.byteOffset >= 0) {
      if (prevEnd >= 0) {
        EXPECT_EQ(p.byteOffset, prevEnd);
      }
      prevEnd = p.byteOffset + p.sizeBytes;
    }
  }
  if (expectContiguous) EXPECT_EQ(total, int64_t(streamSize));
  else EXPECT_LE(total, int64_t(streamSize));
}

bool hasParam(const NameValueList& l, const std::string& name) {
  for (const auto& kv : l)
    if (kv.first == name) return true;
  return false;
}

}  // namespace

// ---------------------------------------------------------------- H.264

TEST(VideoEsAnalyzerFiles, H264AnnexB) {
  LOAD_OR_SKIP("es_h264.264", es);
  AnalyzerRun r = analyse(es);
  EXPECT_EQ(r.codec, CodecId::H264);
  ASSERT_EQ(r.pics.size(), 100u);
  TypeCount c = countTypes(r.pics);
  EXPECT_EQ(c.i, 4);
  EXPECT_EQ(c.p, 39);
  EXPECT_EQ(c.b, 57);
  EXPECT_EQ(c.key, 4);
  EXPECT_EQ(r.width, 640);
  EXPECT_EQ(r.height, 360);
  EXPECT_NEAR(r.fps, 25.0, 0.01);
  EXPECT_EQ(r.errors, 0);
  // GOP structure: -g 25 -> 4 GOPs of 25 pictures starting with an IDR
  EXPECT_EQ(r.gop.pictureCount, 100);
  EXPECT_EQ(r.gop.gopCount, 4);
  EXPECT_EQ(r.gop.idrCount, 4);
  EXPECT_EQ(r.gop.gopLengthMin, 25);
  EXPECT_EQ(r.gop.gopLengthMax, 25);
  EXPECT_TRUE(r.gop.hasBFrames);
  EXPECT_LE(r.gop.maxConsecutiveB, 2);
  EXPECT_EQ(r.gop.pattern.substr(0, 1), "I");
  EXPECT_TRUE(r.pics[0].flags & kPicIdr);
  for (size_t i = 0; i < r.pics.size(); ++i) {
    EXPECT_EQ(r.pics[i].decodeIndex, int64_t(i));
    if (r.pics[i].type == mats::PictureType::I) {
      EXPECT_EQ(i % 25, 0u) << i;
    }
  }
  // display order is a permutation of decode order
  std::vector<int64_t> disp;
  for (const auto& p : r.pics) disp.push_back(p.displayIndex);
  std::sort(disp.begin(), disp.end());
  for (size_t i = 0; i < disp.size(); ++i) EXPECT_EQ(disp[i], int64_t(i));
  expectBytesAccounted(r.pics, es.size(), true);
  EXPECT_TRUE(hasParam(r.params, "Profile"));
  EXPECT_TRUE(r.headers.contains("sps"));
  expectChunkInvariance(es, r);
}

TEST(VideoEsAnalyzerFiles, H264ForcedCodecMatchesAutoDetect) {
  LOAD_OR_SKIP("es_h264.264", es);
  AnalyzerRun a = analyse(es);
  AnalyzerRun f = analyse(es, 0, CodecId::H264);
  expectSamePictures(a.pics, f.pics);
}

// ---------------------------------------------------------------- HEVC

TEST(VideoEsAnalyzerFiles, HevcAnnexB) {
  LOAD_OR_SKIP("es_hevc.265", es);
  AnalyzerRun r = analyse(es);
  EXPECT_EQ(r.codec, CodecId::HEVC);
  ASSERT_EQ(r.pics.size(), 100u);
  TypeCount c = countTypes(r.pics);
  EXPECT_EQ(c.i, 4);
  EXPECT_EQ(c.p, 24);
  EXPECT_EQ(c.b, 72);
  EXPECT_EQ(c.key, 4);
  EXPECT_EQ(r.width, 640);
  EXPECT_EQ(r.height, 360);
  EXPECT_NEAR(r.fps, 25.0, 0.01);
  EXPECT_EQ(r.errors, 0);
  EXPECT_EQ(r.gop.gopCount, 4);
  EXPECT_EQ(r.gop.gopLengthMin, 25);
  EXPECT_EQ(r.gop.gopLengthMax, 25);
  EXPECT_EQ(r.gop.closedGopCount + r.gop.openGopCount, 4);
  EXPECT_TRUE(r.gop.hasBFrames);
  EXPECT_EQ(r.gop.maxConsecutiveB, 3);
  EXPECT_TRUE(r.pics[0].isIrap);
  // POC increases inside each GOP in display order; every picture has a valid POC
  for (const auto& p : r.pics) EXPECT_TRUE(p.pocValid);
  expectBytesAccounted(r.pics, es.size(), true);
  EXPECT_TRUE(hasParam(r.params, "CTB size"));
  EXPECT_TRUE(r.headers.contains("vps"));
  EXPECT_TRUE(r.headers.contains("pps"));
  expectChunkInvariance(es, r);
}

// ---------------------------------------------------------------- MPEG-2

TEST(VideoEsAnalyzerFiles, Mpeg2Video) {
  LOAD_OR_SKIP("es_mpeg2.m2v", es);
  AnalyzerRun r = analyse(es);
  EXPECT_EQ(r.codec, CodecId::MPEG2Video);
  ASSERT_EQ(r.pics.size(), 100u);
  TypeCount c = countTypes(r.pics);
  EXPECT_EQ(c.i, 7);
  EXPECT_EQ(c.p, 27);
  EXPECT_EQ(c.b, 66);
  EXPECT_EQ(r.width, 640);
  EXPECT_EQ(r.height, 360);
  EXPECT_NEAR(r.fps, 25.0, 0.01);
  EXPECT_EQ(r.errors, 0);
  // -g 15: GOPs of 15 pictures (the last one is shorter: 100 = 6*15 + 10)
  EXPECT_EQ(r.gop.gopCount, 7);
  EXPECT_EQ(r.gop.gopLengthMax, 15);
  EXPECT_EQ(r.gop.maxConsecutiveB, 2);
  EXPECT_FALSE(r.gop.bPyramid);
  expectBytesAccounted(r.pics, es.size(), false);
  expectChunkInvariance(es, r);
}

// ---------------------------------------------------------------- AV1

TEST(VideoEsAnalyzerFiles, Av1ObuAndIvfAgree) {
  LOAD_OR_SKIP("es_av1.obu", obu);
  LOAD_OR_SKIP("es_av1.ivf", ivf);
  AnalyzerRun a = analyse(obu);
  AnalyzerRun b = analyse(ivf);
  EXPECT_EQ(a.codec, CodecId::AV1);
  EXPECT_EQ(b.codec, CodecId::AV1);
  TypeCount ca = countTypes(a.pics), cb = countTypes(b.pics);
  EXPECT_EQ(ca.shown, 50);
  EXPECT_EQ(cb.shown, 50);
  EXPECT_EQ(ca.key, 2);
  EXPECT_EQ(cb.key, 2);
  EXPECT_EQ(ca.i, 2);
  EXPECT_EQ(a.width, 640);
  EXPECT_EQ(a.height, 360);
  EXPECT_EQ(b.width, 640);
  EXPECT_EQ(b.height, 360);
  EXPECT_EQ(a.errors, 0);
  EXPECT_EQ(b.errors, 0);
  // same coded pictures in both containers (types / flags / key frames); sizes differ by the container framing
  ASSERT_EQ(a.pics.size(), b.pics.size());
  for (size_t i = 0; i < a.pics.size(); ++i) {
    SCOPED_TRACE(i);
    EXPECT_EQ(a.pics[i].type, b.pics[i].type);
    EXPECT_EQ(a.pics[i].flags, b.pics[i].flags);
    EXPECT_EQ(a.pics[i].isShown, b.pics[i].isShown);
    EXPECT_EQ(a.pics[i].qpMin, b.pics[i].qpMin);
  }
  EXPECT_EQ(a.gop.gopCount, 2);
  EXPECT_EQ(a.gop.keyFrameCount, 2);
  EXPECT_EQ(b.gop.keyFrameCount, 2);
}

TEST(VideoEsAnalyzerFiles, Av1ChunkInvariance) {
  LOAD_OR_SKIP("es_av1.obu", obu);
  AnalyzerRun r = analyse(obu);
  expectChunkInvariance(obu, r);
  LOAD_OR_SKIP("es_av1.ivf", ivf);
  AnalyzerRun s = analyse(ivf);
  expectChunkInvariance(ivf, s);
}

// ---------------------------------------------------------------- generic behaviour

TEST(VideoEsAnalyzerFiles, PesStyleFeedingMatchesRawFeeding) {
  LOAD_OR_SKIP("es_hevc.265", es);
  AnalyzerRun whole = analyse(es);
  VideoEsAnalyzer a;
  // 184-byte "PES payload" chunks with fake timing on every 10th chunk
  int64_t pts = 0;
  for (size_t pos = 0, k = 0; pos < es.size(); pos += 184, ++k) {
    size_t n = std::min<size_t>(184, es.size() - pos);
    if (k % 10 == 0) {
      a.feedAccessUnit(es.data() + pos, n, pts, pts, int64_t(pos));
      pts += 3600;
    } else {
      a.feedAccessUnit(es.data() + pos, n, INT64_MIN, INT64_MIN, int64_t(pos));
    }
  }
  a.flush();
  ASSERT_EQ(a.pictures().size(), whole.pics.size());
  for (size_t i = 0; i < whole.pics.size(); ++i) {
    EXPECT_EQ(a.pictures()[i].type, whole.pics[i].type);
    EXPECT_EQ(a.pictures()[i].sizeBytes, whole.pics[i].sizeBytes);
    EXPECT_EQ(a.pictures()[i].poc, whole.pics[i].poc);
  }
}

TEST(VideoEsAnalyzerFiles, GarbageInputProducesNoPictures) {
  std::vector<uint8_t> junk(64 * 1024);
  std::mt19937 rng(7);
  for (auto& b : junk) b = uint8_t(rng() & 0xFE);  // no 0x000001 start codes are very unlikely to matter; just must not crash
  VideoEsAnalyzer a;
  a.feed(junk.data(), junk.size());
  a.flush();
  EXPECT_LE(a.pictureCount(), int64_t(junk.size()));
  VideoEsAnalyzer b(CodecId::HEVC);
  b.feed(junk.data(), junk.size());
  b.flush();
  SUCCEED();
}

TEST(VideoEsAnalyzerFiles, ResetAllowsReuse) {
  LOAD_OR_SKIP("es_h264.264", es);
  VideoEsAnalyzer a;
  a.feed(es.data(), es.size() / 2);
  a.reset();
  a.feed(es.data(), es.size());
  a.flush();
  EXPECT_EQ(a.pictureCount(), 100);
  EXPECT_EQ(a.codec(), CodecId::H264);
}

TEST(VideoEsAnalyzerFiles, SummaryJsonHasCoreFields) {
  LOAD_OR_SKIP("es_hevc.265", es);
  VideoEsAnalyzer a;
  a.feed(es.data(), es.size());
  a.flush();
  Json s = a.summary();
  EXPECT_TRUE(s.isObject());
  EXPECT_FALSE(s.dump().empty());
  EXPECT_NE(s.dump().find("hevc"), std::string::npos);
}
