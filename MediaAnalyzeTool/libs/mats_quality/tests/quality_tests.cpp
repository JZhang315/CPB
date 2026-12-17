#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>

#include "mats/core/FileUtil.h"
#include "mats/core/StringUtil.h"
#include "mats/quality/FrameMetrics.h"
#include "mats/quality/Metrics.h"
#include "mats/quality/QualityComparer.h"
#include "mats/quality/Vmaf.h"
#include "mats/yuv/YuvFrameSource.h"
#include "mats/yuv/YuvReader.h"

using namespace mats;
using namespace mats::quality;

namespace {

std::string testFile(const char* name) { return joinPath(MATS_TESTDATA_DIR, name); }
#define SKIP_IF_MISSING(path) \
  if (!fileExists(path)) GTEST_SKIP() << "missing test file " << (path)

const char* kRef = "yuv_ref_320x240_i420.yuv";
const char* kDist = "yuv_dist_320x240_i420.yuv";

yuv::YuvFormat fmt320() {
  yuv::YuvFormat f;
  f.width = 320;
  f.height = 240;
  f.format = PixelFormat::YUV420P;
  return f;
}

// Deterministic pseudo random generator (LCG) for reproducible noise.
struct Lcg {
  uint32_t s;
  explicit Lcg(uint32_t seed) : s(seed) {}
  uint32_t next() {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
  }
  int range(int lo, int hi) { return lo + int(next() % uint32_t(hi - lo + 1)); }
};

// Smooth synthetic test image (gradients + shapes) so SSIM-like metrics behave sensibly.
VideoFrame synthFrame(int w, int h, PixelFormat f, int depth) {
  VideoFrame fr;
  fr.allocate(w, h, f);
  int maxv = (1 << depth) - 1;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      double v = 0.5 + 0.3 * std::sin(x * 0.05) * std::cos(y * 0.07) + 0.15 * (((x / 24) + (y / 24)) % 2);
      fr.setSample(0, x, y, int(v * maxv));
      if (pixelFormatInfo(f).hasChroma) {
        fr.setSample(1, x, y, int((0.5 + 0.2 * std::sin(y * 0.03)) * maxv));
        fr.setSample(2, x, y, int((0.5 + 0.2 * std::cos(x * 0.04)) * maxv));
      }
    }
  return fr;
}

VideoFrame addNoise(const VideoFrame& in, int amplitude, uint32_t seed) {
  VideoFrame out = in;
  Lcg rng(seed);
  int maxv = (1 << in.bitDepth()) - 1;
  int planes = pixelFormatInfo(in.format).hasChroma ? 3 : 1;
  for (int p = 0; p < planes; ++p) {
    int pw = p == 0 ? in.width : (in.width + 1) >> pixelFormatInfo(in.format).chromaShiftX;
    int ph = p == 0 ? in.height : (in.height + 1) >> pixelFormatInfo(in.format).chromaShiftY;
    for (int y = 0; y < ph; ++y)
      for (int x = 0; x < pw; ++x) {
        int sx = p == 0 ? x : x << pixelFormatInfo(in.format).chromaShiftX;
        int sy = p == 0 ? y : y << pixelFormatInfo(in.format).chromaShiftY;
        int v = in.sample(p, sx, sy) + rng.range(-amplitude, amplitude);
        out.setSample(p, sx, sy, std::min(maxv, std::max(0, v)));
      }
  }
  return out;
}

}  // namespace

TEST(Metrics, IdenticalFrames) {
  VideoFrame a = synthFrame(128, 96, PixelFormat::YUV420P, 8);
  VideoFrame b = a;
  EXPECT_DOUBLE_EQ(mse(a, b, 0), 0.0);
  EXPECT_TRUE(std::isinf(psnr(a, b, 0)));
  EXPECT_DOUBLE_EQ(psnrCapped(a, b, 0), 100.0);
  EXPECT_DOUBLE_EQ(msad(a, b, 0).mean, 0.0);
  EXPECT_EQ(msad(a, b, 1).maxAbs, 0);
  EXPECT_NEAR(ssim(a, b, 0), 1.0, 1e-9);
  SsimOptions box;
  box.window = SsimOptions::Window::Box8;
  EXPECT_NEAR(ssim(a, b, 0, box), 1.0, 1e-9);
  EXPECT_NEAR(msSsim(a, b, 0), 1.0, 1e-9);
  EXPECT_NEAR(nqi(a, b, 0), 1.0, 1e-9);
  EXPECT_NEAR(vqm(a, b, 0), 0.0, 1e-12);
  EXPECT_DOUBLE_EQ(deltaMean(a, b, 0), 0.0);
  FrameMetrics fm;
  ASSERT_TRUE(computeFrameMetrics(a, b, MetricSet::AllLocal, &fm).ok());
  EXPECT_TRUE(fm.identical);
  EXPECT_TRUE(std::isinf(fm.psnrAvg));
  EXPECT_NEAR(fm.ssimAvg, 1.0, 1e-9);
  // incompatible frames -> NaN / error
  VideoFrame c = synthFrame(64, 48, PixelFormat::YUV420P, 8);
  EXPECT_TRUE(std::isnan(mse(a, c, 0)));
  EXPECT_FALSE(computeFrameMetrics(a, c, MetricSet::Default, &fm).ok());
  VideoFrame d = synthFrame(128, 96, PixelFormat::YUV422P, 8);
  EXPECT_TRUE(std::isnan(ssim(a, d, 0)));
}

TEST(Metrics, NoiseOrdering) {
  VideoFrame a = synthFrame(256, 192, PixelFormat::YUV420P, 8);
  VideoFrame n1 = addNoise(a, 3, 1);
  VideoFrame n2 = addNoise(a, 12, 2);
  VideoFrame n3 = addNoise(a, 40, 3);
  EXPECT_GT(psnr(a, n1, 0), psnr(a, n2, 0));
  EXPECT_GT(psnr(a, n2, 0), psnr(a, n3, 0));
  EXPECT_GT(ssim(a, n1, 0), ssim(a, n2, 0));
  EXPECT_GT(ssim(a, n2, 0), ssim(a, n3, 0));
  EXPECT_LT(ssim(a, n1, 0), 1.0);
  EXPECT_GT(msSsim(a, n1, 0), msSsim(a, n2, 0));
  EXPECT_GT(nqi(a, n1, 0), nqi(a, n2, 0));
  EXPECT_GT(nqi(a, n2, 0), nqi(a, n3, 0));
  EXPECT_LT(vqm(a, n1, 0), vqm(a, n2, 0));
  EXPECT_LT(vqm(a, n2, 0), vqm(a, n3, 0));
  EXPECT_GT(vqm(a, n1, 0), 0.0);
  EXPECT_LT(msad(a, n1, 0).mean, msad(a, n2, 0).mean);
  // symmetry
  EXPECT_DOUBLE_EQ(mse(a, n2, 0), mse(n2, a, 0));
  EXPECT_NEAR(ssim(a, n2, 0), ssim(n2, a, 0), 1e-12);
  EXPECT_NEAR(nqi(a, n2, 0), nqi(n2, a, 0), 1e-12);
  EXPECT_NEAR(vqm(a, n2, 0), vqm(n2, a, 0), 1e-12);
  EXPECT_NEAR(deltaMean(a, n2, 0), -deltaMean(n2, a, 0), 1e-12);
  // single vs multi threaded agree
  MetricsOptions one, many;
  one.threads = 1;
  many.threads = 8;
  EXPECT_DOUBLE_EQ(mse(a, n2, 0, one), mse(a, n2, 0, many));
  EXPECT_NEAR(ssim(a, n2, 0, SsimOptions(), one), ssim(a, n2, 0, SsimOptions(), many), 1e-12);
  EXPECT_NEAR(nqi(a, n2, 0, one), nqi(a, n2, 0, many), 1e-12);
  EXPECT_NEAR(vqm(a, n2, 0, one), vqm(a, n2, 0, many), 1e-12);
  // mse of uniform +5 offset is exactly 25 and psnr 10*log10(255^2/25)
  VideoFrame off = a;
  for (int y = 0; y < a.height; ++y)
    for (int x = 0; x < a.width; ++x) off.setSample(0, x, y, std::min(255, a.sample(0, x, y) + 5));
  bool clipped = false;
  for (int y = 0; y < a.height && !clipped; ++y)
    for (int x = 0; x < a.width; ++x) if (a.sample(0, x, y) > 250) { clipped = true; break; }
  if (!clipped) {
    EXPECT_DOUBLE_EQ(mse(a, off, 0), 25.0);
    EXPECT_NEAR(psnr(a, off, 0), 10.0 * std::log10(255.0 * 255.0 / 25.0), 1e-9);
    EXPECT_NEAR(deltaMean(a, off, 0), -5.0, 1e-12);
    EXPECT_DOUBLE_EQ(msad(a, off, 0).mean, 5.0);
  }
  // no-reference helpers return sane values
  EXPECT_GT(noiseEstimate(n3), noiseEstimate(n1));
  EXPECT_GT(laplacianVariance(n3), laplacianVariance(a));
  EXPECT_GE(blockiness(a), 0.0);
  EXPECT_GE(blur(a), 0.0);
}

TEST(Metrics, TenBit) {
  VideoFrame a = synthFrame(160, 120, PixelFormat::YUV420P10, 10);
  VideoFrame b = addNoise(a, 20, 7);
  double m = mse(a, b, 0);
  EXPECT_GT(m, 0.0);
  EXPECT_NEAR(psnr(a, b, 0), 10.0 * std::log10(1023.0 * 1023.0 / m), 1e-9);
  EXPECT_LT(ssim(a, b, 0), 1.0);
  EXPECT_GT(ssim(a, b, 0), 0.5);
  EXPECT_GT(nqi(a, b, 0), 0.0);
  EXPECT_GT(vqm(a, b, 0), 0.0);
  // the same noise relative to the range gives a similar SSIM at 8 bit
  VideoFrame a8 = synthFrame(160, 120, PixelFormat::YUV420P, 8);
  VideoFrame b8 = addNoise(a8, 5, 7);
  EXPECT_NEAR(ssim(a, b, 0), ssim(a8, b8, 0), 0.05);
  // P010 and NV12 inputs are accepted as well
  VideoFrame p010 = synthFrame(64, 48, PixelFormat::P010, 10);
  EXPECT_TRUE(std::isinf(psnr(p010, p010, 0)));
  VideoFrame nv12 = synthFrame(64, 48, PixelFormat::NV12, 8);
  EXPECT_NEAR(ssim(nv12, nv12, 1), 1.0, 1e-9);
}

TEST(Metrics, RefVsDistMatchesFfmpeg) {
  std::string ref = testFile(kRef), dist = testFile(kDist);
  SKIP_IF_MISSING(ref);
  SKIP_IF_MISSING(dist);
  yuv::YuvReader rr, rd;
  ASSERT_TRUE(rr.open(ref, fmt320()).ok());
  ASSERT_TRUE(rd.open(dist, fmt320()).ok());
  ASSERT_EQ(rr.frameCount(), 50);
  ASSERT_EQ(rd.frameCount(), 50);
  VideoFrame a, b;
  ASSERT_TRUE(rr.readFrame(0, &a).ok());
  ASSERT_TRUE(rd.readFrame(0, &b).ok());
  // ffmpeg -lavfi psnr, frame 1: mse_y:27.79 psnr_y:33.69 psnr_u:35.02 psnr_v:34.36 psnr_avg:34.00
  EXPECT_NEAR(mse(a, b, 0), 27.79, 0.01);
  EXPECT_NEAR(psnr(a, b, 0), 33.69, 0.1);
  EXPECT_NEAR(psnr(a, b, 1), 35.02, 0.1);
  EXPECT_NEAR(psnr(a, b, 2), 34.36, 0.1);
  FrameMetrics fm;
  ASSERT_TRUE(computeFrameMetrics(a, b, MetricSet::AllLocal, &fm).ok());
  EXPECT_NEAR(fm.psnrAvg, 34.00, 0.1);
  // ffmpeg -lavfi ssim, frame 1: Y:0.949499 U:0.965879 V:0.983170 (8x8 windows, no downsampling)
  EXPECT_NEAR(fm.ssim[0], 0.949499, 0.01);
  EXPECT_NEAR(fm.ssim[1], 0.965879, 0.01);
  EXPECT_NEAR(fm.ssim[2], 0.983170, 0.01);
  EXPECT_GT(fm.psnr[0], 25.0);
  EXPECT_LT(fm.psnr[0], 45.0);
  EXPECT_FALSE(fm.identical);
  EXPECT_GT(fm.vqm, 0.0);
  EXPECT_LT(fm.nqi, 1.0);
  EXPECT_GT(fm.nqi, 0.0);
  EXPECT_LT(fm.msSsim, 1.0);
  EXPECT_GT(fm.msSsim, 0.9);

  // whole sequence: ffmpeg PSNR y:32.519166 u:33.007979 v:32.122432 average:32.526988 (PSNR of mean MSE)
  //                 ffmpeg SSIM Y:0.945324 U:0.958582 V:0.972700 All:0.952096 (mean of per-frame SSIM)
  SequenceMetrics seq;
  std::vector<FrameMetrics> all;
  for (int64_t i = 0; i < 50; ++i) {
    ASSERT_TRUE(rr.readFrame(i, &a).ok());
    ASSERT_TRUE(rd.readFrame(i, &b).ok());
    ASSERT_TRUE(computeFrameMetrics(a, b, MetricSet::Psnr | MetricSet::Ssim | MetricSet::Mse | MetricSet::Vqm | MetricSet::Nqi, &fm).ok());
    seq.add(fm);
    all.push_back(fm);
  }
  seq.finish();
  EXPECT_EQ(seq.count, 50);
  EXPECT_NEAR(seq.sequencePsnr[0], 32.519166, 0.1);
  EXPECT_NEAR(seq.sequencePsnr[1], 33.007979, 0.1);
  EXPECT_NEAR(seq.sequencePsnr[2], 32.122432, 0.1);
  EXPECT_NEAR(seq.sequencePsnrAvg, 32.526988, 0.1);
  EXPECT_NEAR(seq.ssim[0].mean(), 0.945324, 0.01);
  EXPECT_NEAR(seq.ssim[1].mean(), 0.958582, 0.01);
  EXPECT_NEAR(seq.ssim[2].mean(), 0.972700, 0.01);
  EXPECT_EQ(seq.worstFrames.size(), 10u);
  EXPECT_LE(seq.worstFrames.front().psnrAvg, seq.worstFrames.back().psnrAvg);
  EXPECT_NEAR(seq.worstFrames.front().psnrAvg, seq.psnrAvg.min(), 1e-9);
  std::printf("[ measured ] sequence PSNR Y/U/V/avg = %.4f / %.4f / %.4f / %.4f dB, mean per-frame PSNR avg = %.4f\n", seq.sequencePsnr[0], seq.sequencePsnr[1], seq.sequencePsnr[2], seq.sequencePsnrAvg, seq.psnrAvg.mean());
  std::printf("[ measured ] mean SSIM Y/U/V = %.6f / %.6f / %.6f, VQM mean = %.4f, NQI mean = %.6f\n", seq.ssim[0].mean(), seq.ssim[1].mean(), seq.ssim[2].mean(), seq.vqm.mean(), seq.nqi.mean());

  // CSV export: header + 50 rows
  std::string csvPath = joinPath(tempDirectory(), "mats_quality_test.csv");
  ASSERT_TRUE(exportCsv(all, csvPath, MetricSet::Psnr | MetricSet::Ssim | MetricSet::Vqm).ok());
  std::string text;
  ASSERT_TRUE(readTextFile(csvPath, &text).ok());
  std::vector<std::string> lines = split(text, '\n');
  int nonEmpty = 0;
  for (const auto& l : lines) if (!trim(l).empty()) ++nonEmpty;
  EXPECT_EQ(nonEmpty, 51);
  EXPECT_EQ(trim(lines[0]), "index,time,psnr_y,psnr_u,psnr_v,psnr_avg,ssim_y,ssim_u,ssim_v,ssim_avg,vqm,identical");
  std::remove(csvPath.c_str());
  Json j = toJson(all, MetricSet::Psnr);
  EXPECT_EQ(j.size(), 50u);
  EXPECT_NEAR(j[0]["psnr"][0].asDouble(), 33.69, 0.1);
  Json sj = seq.toJson(MetricSet::All);
  EXPECT_NEAR(sj["psnr"]["sequence"]["y"].asDouble(), 32.519166, 0.1);
}

TEST(QualityComparer, RunAndAutoAlign) {
  std::string ref = testFile(kRef), dist = testFile(kDist);
  SKIP_IF_MISSING(ref);
  SKIP_IF_MISSING(dist);
  {
    yuv::YuvFrameSource a, b;
    ASSERT_TRUE(a.open(ref, fmt320()).ok());
    ASSERT_TRUE(b.open(dist, fmt320()).ok());
    QualityComparer cmp;
    ComparerOptions o;
    o.metrics = MetricSet::Psnr | MetricSet::Ssim | MetricSet::Mse;
    int calls = 0;
    int64_t lastTotal = 0;
    Status s = cmp.run(a, b, o, [&](int64_t idx, int64_t total, const FrameMetrics& fm) {
      ++calls;
      lastTotal = total;
      EXPECT_EQ(fm.index, idx);
    });
    ASSERT_TRUE(s.ok()) << s.message();
    EXPECT_EQ(calls, 50);
    EXPECT_EQ(lastTotal, 50);
    EXPECT_EQ(cmp.results().size(), 50u);
    EXPECT_NEAR(cmp.sequence().sequencePsnr[0], 32.519166, 0.1);
    EXPECT_NEAR(cmp.results()[0].timeSec, 0.0, 1e-9);
    EXPECT_NEAR(cmp.results()[1].timeSec, 0.04, 1e-9);
  }
  {
    // distorted shifted by +2 frames (ref frame 0 == dist frame 2 content-wise, using the reference file for both)
    yuv::YuvFrameSource a, b;
    ASSERT_TRUE(a.open(ref, fmt320()).ok());
    ASSERT_TRUE(b.open(ref, fmt320()).ok());
    ASSERT_TRUE(b.seekFrame(2));  // distorted starts 2 frames late -> its frame k matches ref frame k+2 -> offset -2
    QualityComparer cmp;
    ComparerOptions o;
    o.autoAlign = true;
    o.alignSearchRange = 4;
    o.alignFrames = 3;
    o.maxFrames = 10;
    ASSERT_TRUE(cmp.run(a, b, o).ok());
    EXPECT_EQ(cmp.appliedOffset(), -2);
    EXPECT_EQ(cmp.results().size(), 10u);
    for (const FrameMetrics& fm : cmp.results()) EXPECT_TRUE(fm.identical);
  }
  {
    // reference starts late: offset +2 (skip 2 distorted frames)
    yuv::YuvFrameSource a, b;
    ASSERT_TRUE(a.open(ref, fmt320()).ok());
    ASSERT_TRUE(b.open(ref, fmt320()).ok());
    ASSERT_TRUE(a.seekFrame(2));
    QualityComparer cmp;
    ComparerOptions o;
    o.autoAlign = true;
    o.alignSearchRange = 3;
    o.maxFrames = 5;
    ASSERT_TRUE(cmp.run(a, b, o).ok());
    EXPECT_EQ(cmp.appliedOffset(), 2);
    for (const FrameMetrics& fm : cmp.results()) EXPECT_TRUE(fm.identical);
    // cancel flag
    yuv::YuvFrameSource c, d;
    ASSERT_TRUE(c.open(ref, fmt320()).ok());
    ASSERT_TRUE(d.open(dist, fmt320()).ok());
    std::atomic<bool> cancel(false);
    QualityComparer cmp2;
    ComparerOptions o2;
    o2.roiX = 16;
    o2.roiY = 16;
    o2.roiW = 64;
    o2.roiH = 64;
    Status s = cmp2.run(c, d, o2, [&](int64_t idx, int64_t, const FrameMetrics&) { if (idx == 4) cancel = true; }, &cancel);
    EXPECT_TRUE(s.ok());
    EXPECT_TRUE(cmp2.cancelled());
    EXPECT_EQ(cmp2.results().size(), 5u);
  }
}

TEST(Vmaf, Availability) {
  bool avail = VmafScorer::isAvailable();
  std::printf("[ info     ] VMAF: %s (built-in libvmaf: %s)\n", VmafScorer::availabilityInfo().c_str(), VmafScorer::builtInLibvmaf() ? "yes" : "no");
  std::string ref = testFile(kRef), dist = testFile(kDist);
  if (!avail) {
    VmafScorer sc;
    Status s = sc.open(VmafOptions());
    EXPECT_FALSE(s.ok());
    EXPECT_FALSE(s.message().empty());
    GTEST_SKIP() << "VMAF backend not available: " << s.message();
  }
  SKIP_IF_MISSING(ref);
  SKIP_IF_MISSING(dist);
  yuv::YuvReader rr, rd;
  ASSERT_TRUE(rr.open(ref, fmt320()).ok());
  ASSERT_TRUE(rd.open(dist, fmt320()).ok());
  VmafScorer sc;
  Status s = sc.open(VmafOptions());
  ASSERT_TRUE(s.ok()) << s.message();
  for (int64_t i = 0; i < 10; ++i) {
    VideoFrame a, b;
    ASSERT_TRUE(rr.readFrame(i, &a).ok());
    ASSERT_TRUE(rd.readFrame(i, &b).ok());
    ASSERT_TRUE(sc.pushPair(a, b, i).ok());
  }
  s = sc.finish();
  ASSERT_TRUE(s.ok()) << s.message();
  double pooled = sc.pooledMean();
  std::printf("[ measured ] VMAF pooled mean %.3f (backend %s)\n", pooled, sc.backendInfo().c_str());
  EXPECT_GT(pooled, 20.0);
  EXPECT_LE(pooled, 100.0);
  EXPECT_GT(sc.scoreAt(0), 0.0);
  EXPECT_EQ(sc.allScores().size(), 10u);
}

namespace {
// Vertical step edges every 32 px; optionally with a decaying oscillation (Gibbs-like ringing) next to each edge,
// or 8x8 block offsets (blocking).
VideoFrame edgeFrame(bool ring, bool blocky) {
  VideoFrame f;
  f.allocate(128, 96, PixelFormat::YUV420P);
  for (int y = 0; y < 96; ++y)
    for (int x = 0; x < 128; ++x) {
      const int cell = (x + 3) % 32;  // edges off the 8x8 block grid
      int v = cell < 16 ? 60 : 190;
      if (ring) {
        const int dEdge = std::min(std::abs(cell - 16), std::min(cell, 32 - cell));
        if (dEdge >= 1 && dEdge <= 3) v += ((x + y) % 2 ? 1 : -1) * (24 / dEdge);
      }
      if (blocky) v += (((x / 8) + (y / 8)) % 2) ? 12 : -12;
      f.setSample(0, x, y, std::max(0, std::min(255, v)));
    }
  for (int y = 0; y < 48; ++y)
    for (int x = 0; x < 64; ++x) {
      f.setSample(1, x, y, 128);
      f.setSample(2, x, y, 128);
    }
  return f;
}
}  // namespace

TEST(Metrics, NoReferenceScores) {
  const VideoFrame clean = edgeFrame(false, false);
  const VideoFrame ringy = edgeFrame(true, false);
  const VideoFrame blocky = edgeFrame(false, true);
  EXPECT_NEAR(ringing(clean), 0.0, 1e-9);
  EXPECT_GT(ringing(ringy), ringing(clean) + 0.01);
  NoRefScores sc = noReferenceScores(clean);
  NoRefScores sr = noReferenceScores(ringy);
  NoRefScores sb = noReferenceScores(blocky);
  ASSERT_TRUE(sc.valid && sr.valid && sb.valid);
  EXPECT_GT(sr.ringingPct, sc.ringingPct + 10.0);
  EXPECT_GT(sb.blockingPct, sc.blockingPct + 10.0);
  for (const NoRefScores* s : {&sc, &sr, &sb}) {
    EXPECT_GE(s->blockingPct, 0.0);
    EXPECT_LE(s->blockingPct, 100.0);
    EXPECT_GE(s->blurringPct, 0.0);
    EXPECT_LE(s->blurringPct, 100.0);
    EXPECT_GE(s->ringingPct, 0.0);
    EXPECT_LE(s->ringingPct, 100.0);
  }
  // a flat picture has no edges: no ringing, scores still valid
  VideoFrame flat;
  flat.allocate(64, 48, PixelFormat::YUV420P);
  for (int y = 0; y < 48; ++y)
    for (int x = 0; x < 64; ++x) flat.setSample(0, x, y, 100);
  EXPECT_DOUBLE_EQ(ringing(flat), 0.0);
}

#include "mats/quality/ContentFeatures.h"

TEST(ContentFeatures, LumaSiTi) {
  auto flat = [](int luma, PixelFormat fmt) {
    VideoFrame f;
    f.allocate(64, 48, fmt);
    for (int y = 0; y < 48; ++y)
      for (int x = 0; x < 64; ++x) f.setSample(0, x, y, luma);
    return f;
  };
  ContentAnalyzer ca;
  ContentFeatures cf;
  // flat grey: SI 0, no TI for the first frame
  ASSERT_TRUE(ca.process(flat(100, PixelFormat::YUV420P), &cf));
  EXPECT_NEAR(cf.meanLuma, 100.0, 1e-9);
  EXPECT_NEAR(cf.si, 0.0, 1e-9);
  EXPECT_FALSE(cf.hasPrevious);
  // uniform +20 step: TI std-dev 0 (constant difference), movement 20
  ASSERT_TRUE(ca.process(flat(120, PixelFormat::YUV420P), &cf));
  EXPECT_TRUE(cf.hasPrevious);
  EXPECT_NEAR(cf.ti, 0.0, 1e-9);
  EXPECT_NEAR(cf.meanAbsDiff, 20.0, 1e-9);
  // textured picture has SI > 0; a moving texture has TI > 0
  VideoFrame a = synthFrame(128, 96, PixelFormat::YUV420P, 8);
  VideoFrame b = addNoise(a, 30, 3);
  ContentAnalyzer cb;
  ASSERT_TRUE(cb.process(a, &cf));
  EXPECT_GT(cf.si, 1.0);
  ASSERT_TRUE(cb.process(b, &cf));
  EXPECT_GT(cf.ti, 1.0);
  EXPECT_EQ(cb.frames(), 2);
  EXPECT_GE(cb.siMax(), cb.siAvg());
  // 10-bit values are reported on the 8-bit scale
  ContentAnalyzer c10;
  ASSERT_TRUE(c10.process(flat(400, PixelFormat::YUV420P10), &cf));
  EXPECT_NEAR(cf.meanLuma, 400.0 * 255.0 / 1023.0, 1e-6);
  // resolution change resets the temporal reference
  ASSERT_TRUE(ca.process(flat(50, PixelFormat::YUV420P), &cf));
  ASSERT_TRUE(ca.process(a, &cf));
  EXPECT_FALSE(cf.hasPrevious);
}

TEST(ContentFeatures, QpPsnrEstimate) {
  const double p22 = estimatePsnrFromQp("h264", 22);
  const double p28 = estimatePsnrFromQp("hevc", 28);
  const double p37 = estimatePsnrFromQp("vvc", 37);
  EXPECT_GT(p22, p28);
  EXPECT_GT(p28, p37);
  // +6 QP doubles Qstep -> -6.02 dB
  EXPECT_NEAR(p22 - p28, 20.0 * std::log10(2.0), 1e-9);
  // plausible range for typical broadcast QPs
  EXPECT_GT(p28, 35.0);
  EXPECT_LT(p28, 50.0);
  // 10-bit QP offset of 12 maps to the same estimate
  EXPECT_NEAR(estimatePsnrFromQp("hevc", 40, 10), p28, 1e-9);
  EXPECT_TRUE(std::isnan(estimatePsnrFromQp("mpeg2", 10)));
}

TEST(SequenceMetrics, ApsnrWithPsnrOnly) {
  VideoFrame a = synthFrame(64, 48, PixelFormat::YUV420P, 8);
  VideoFrame b = addNoise(a, 10, 5);
  VideoFrame c = addNoise(a, 20, 6);
  SequenceMetrics seq;
  for (const VideoFrame* d : {&b, &c}) {
    FrameMetrics fm;
    ASSERT_TRUE(computeFrameMetrics(a, *d, MetricSet::Psnr, &fm).ok());
    seq.add(fm);
  }
  seq.finish();
  ASSERT_TRUE(std::isfinite(seq.sequencePsnrAvg));
  const double expect = psnrFromMse((mse(a, b, 0) + mse(a, c, 0)) / 2.0, 8);
  EXPECT_NEAR(seq.sequencePsnr[0], expect, 1e-9);
}
