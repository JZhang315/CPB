#include <gtest/gtest.h>

#include <cmath>

#include "mats/codec/HrdBuffer.h"
#include "mats/codec/Mpeg2VideoParser.h"
#include "mats/codec/StreamStats.h"
#include "mats/codec/VideoEsAnalyzer.h"
#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"

using namespace mats;
using namespace mats::codec;

namespace {

std::string testFile(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
bool loadFile(const char* name, std::vector<uint8_t>* out) { return readFile(testFile(name), out).ok() && !out->empty(); }

std::vector<CpbPictureInput> constantPictures(int n, int64_t bits) {
  std::vector<CpbPictureInput> v;
  for (int i = 0; i < n; ++i) {
    CpbPictureInput p;
    p.decodeIndex = i;
    p.bits = bits;
    v.push_back(p);
  }
  return v;
}

void runAnalyzer(VideoEsAnalyzer& a, const std::vector<uint8_t>& es) {
  for (size_t pos = 0; pos < es.size(); pos += 8192) a.feed(es.data() + pos, std::min<size_t>(8192, es.size() - pos));
  a.flush();
}

}  // namespace

// ------------------------------------------------------------------------------------------------ CPB

TEST(Cpb, CbrSteadyState) {
  CpbConfig c;
  c.bitRateBps = 1e6;
  c.bufferSizeBits = 1e6;
  c.initialDelaySec = 0.5;
  c.frameRate = 25;
  c.arrival = CpbArrival::Cbr;
  CpbSimulation s = simulateCpb(constantPictures(100, 40000), c);
  ASSERT_EQ(s.samples.size(), 100u);
  // steady state while the stream is still arriving (all bits have arrived at t = 4 s, removal n at 0.5 + 0.04 n)
  for (size_t i = 0; i < 80; ++i) {
    const CpbSample& x = s.samples[i];
    EXPECT_NEAR(x.fullnessBeforeBits, 500000.0, 1e-3);
    EXPECT_NEAR(x.fullnessAfterBits, 460000.0, 1e-3);
    EXPECT_FALSE(x.underflow);
    EXPECT_FALSE(x.overflow);
  }
  EXPECT_NEAR(s.samples[10].removalSec, 0.5 + 10 * 0.04, 1e-9);
  EXPECT_EQ(s.underflowCount, 0);
  EXPECT_EQ(s.overflowCount, 0);
  Json j = s.toJson(true);
  EXPECT_EQ(j["samples"].size(), 100u);
}

TEST(Cpb, UnderflowAndOverflowEvents) {
  CpbConfig c;
  c.bitRateBps = 1e6;
  c.bufferSizeBits = 1e6;
  c.initialDelaySec = 0.2;
  c.frameRate = 25;
  std::vector<CpbPictureInput> pics = constantPictures(20, 40000);
  pics[5].bits = 900000;  // cannot arrive in time
  EventRecorder rec;
  CpbSimulation s = simulateCpb(pics, c, &rec, "test");
  EXPECT_TRUE(s.samples[5].underflow);
  EXPECT_FALSE(s.samples[4].underflow);
  EXPECT_LT(s.samples[5].fullnessAfterBits, 0.0);
  EXPECT_GE(s.underflowCount, 1);
  EXPECT_GE(rec.countByCode("cpb_underflow"), 1u);
  EXPECT_EQ(rec.events().front().category, "HRD");
  // overflow: 400 kbit of small pictures arriving at 1 Mbit/s into a 200 kbit buffer, removal starting at 0.19 s:
  // before removal n = min(190000 + 40000 n, 400000) - 10000 n  ->  > 200000 for n = 1..19
  CpbConfig o = c;
  o.bufferSizeBits = 200000;
  o.initialDelaySec = 0.19;
  CpbSimulation so = simulateCpb(constantPictures(40, 10000), o);
  EXPECT_FALSE(so.samples[0].overflow);
  EXPECT_TRUE(so.samples[1].overflow);
  EXPECT_EQ(so.overflowCount, 19);
  EXPECT_FALSE(so.samples[20].overflow);
  ASSERT_FALSE(so.events.empty());
  EXPECT_EQ(so.events.back().code, "cpb_overflow");
}

TEST(Cpb, SeiTimingMatchesConstantRate) {
  // buffering period: initial_cpb_removal_delay 0.5 s; pic timing: 2 ticks of 20 ms per frame
  std::vector<CpbPictureInput> pics = constantPictures(50, 40000);
  for (size_t i = 0; i < pics.size(); ++i) {
    pics[i].hasCpbRemovalDelay = true;
    pics[i].cpbRemovalDelay = uint32_t(2 * (i % 25));
    if (i % 25 == 0) {
      pics[i].hasBufferingPeriod = true;
      pics[i].initialCpbRemovalDelay = 45000;
    }
  }
  pics[25].cpbRemovalDelay = 50;  // relative to the previous buffering period (picture 0)
  CpbConfig c;
  c.source = CpbTimingSource::Hrd;
  c.arrival = CpbArrival::Cbr;
  c.bitRateBps = 1e6;
  c.bufferSizeBits = 1e6;
  c.clockTickSec = 0.02;
  c.frameRate = 25;
  CpbSimulation s = simulateCpb(pics, c);
  ASSERT_EQ(s.samples.size(), 50u);
  for (size_t i = 0; i < pics.size(); ++i) EXPECT_NEAR(s.samples[i].removalSec, 0.5 + 0.04 * double(i), 1e-9) << i;
  EXPECT_EQ(s.underflowCount, 0);
  EXPECT_NEAR(s.config.initialDelaySec, 0.5, 1e-9);
  // VBR: arrival of an AU does not start before t_r - initial_cpb_removal_delay
  c.arrival = CpbArrival::HrdVbr;
  CpbSimulation v = simulateCpb(pics, c);
  for (size_t i = 1; i < 25; ++i) EXPECT_GE(v.samples[i].arrivalStartSec + 1e-9, v.samples[i].removalSec - 0.5);
  EXPECT_EQ(v.underflowCount, 0);
}

TEST(Cpb, VbvFillUntilFull) {
  CpbConfig c;
  c.source = CpbTimingSource::Vbv;
  c.arrival = CpbArrival::FillUntilFull;
  c.bitRateBps = 2e6;
  c.bufferSizeBits = 500000;
  c.frameRate = 25;
  CpbSimulation s = simulateCpb(constantPictures(30, 40000), c);
  EXPECT_NEAR(s.config.initialDelaySec, 0.25, 1e-9);
  for (const auto& x : s.samples) {
    EXPECT_LE(x.fullnessBeforeBits, 500000.0 + 1e-6);
    EXPECT_NEAR(x.fullnessBeforeBits, 500000.0, 1e-6);  // refilled to full between pictures
    EXPECT_FALSE(x.underflow);
    EXPECT_FALSE(x.overflow);
  }
}

TEST(Cpb, EstimatedFromStreams) {
  const char* files[] = {"es_h264.264", "es_hevc.265", "es_mpeg2.m2v", "es_av1.ivf"};
  int ran = 0;
  for (const char* f : files) {
    std::vector<uint8_t> es;
    if (!loadFile(f, &es)) continue;
    ++ran;
    VideoEsAnalyzer a;
    runAnalyzer(a, es);
    CpbConfig cfg = a.cpbConfig();
    ASSERT_EQ(a.cpbInputs().size(), size_t(a.pictureCount())) << f;
    CpbSimulation s = a.simulateCpb();
    ASSERT_EQ(s.samples.size(), size_t(a.pictureCount())) << f;
    EXPECT_GT(s.config.bitRateBps, 0) << f;
    EXPECT_GT(s.config.bufferSizeBits, 0) << f;
    EXPECT_FALSE(s.config.description.empty()) << f;
    for (size_t i = 0; i < s.samples.size(); ++i) {
      const CpbSample& x = s.samples[i];
      EXPECT_NEAR(x.fullnessBeforeBits - x.fullnessAfterBits, double(x.bits), 1e-6);
      if (i > 0) {
        EXPECT_GE(x.removalSec, s.samples[i - 1].removalSec);
      }
    }
    if (std::string(f) == "es_mpeg2.m2v") {
      // VBV parameters come from the sequence header
      EXPECT_EQ(cfg.source, CpbTimingSource::Vbv);
      EXPECT_EQ(cfg.bufferSizeBits, double(a.mpeg2()->vbvBufferSizeBits()));
      EXPECT_GT(cfg.bufferSizeBits, 0);
    } else {
      // test streams carry no HRD parameters -> estimated configuration
      EXPECT_EQ(cfg.source, CpbTimingSource::Estimated) << f;
    }
  }
  if (ran == 0) GTEST_SKIP() << "no test streams";
}

// ------------------------------------------------------------------------------------------------ stats

TEST(StreamStats, SyntheticPattern) {
  StreamStatsAccumulator acc;
  acc.setFrameRate(25);
  acc.setPictureFormat(352, 288, 8, 1);
  std::vector<int64_t> bits;
  for (int i = 0; i < 100; ++i) {
    PictureInfo p;
    p.decodeIndex = i;
    char t = (i % 20 == 0) ? 'I' : ((i % 4 == 1) ? 'P' : 'B');  // 5 I, 25 P, 70 B
    p.type = t == 'I' ? mats::PictureType::I : (t == 'P' ? mats::PictureType::P : mats::PictureType::B);
    p.sizeBytes = t == 'I' ? 10000 + i : (t == 'P' ? 4000 : 1000);
    p.qp = t == 'I' ? 30 : (t == 'P' ? 32 : 35);
    bits.push_back(p.sizeBytes * 8);
    acc.add(p);
  }
  StreamStats s = acc.result();
  EXPECT_EQ(s.pictureCount, 100);
  EXPECT_EQ(s.rawPictureBytes, 352 * 288 * 3 / 2);
  EXPECT_EQ(s.i.count, 5);
  EXPECT_EQ(s.i.count + s.p.count + s.b.count, 100);
  EXPECT_DOUBLE_EQ(s.p.sizeAvg, 4000.0);
  EXPECT_NEAR(s.p.encodeRatio, 152064.0 / 4000.0, 1e-9);
  EXPECT_DOUBLE_EQ(s.b.avgBitsPerFrame, 8000.0);
  EXPECT_DOUBLE_EQ(s.qpMin, 30);
  EXPECT_DOUBLE_EQ(s.qpMax, 35);
  EXPECT_DOUBLE_EQ(s.b.qpAvg, 35);
  EXPECT_EQ(s.bitsMaxIndex, 80);  // largest I picture
  EXPECT_EQ(s.bitsMax, (10000 + 80) * 8);
  EXPECT_EQ(s.bitsMin, 8000);
  EXPECT_NEAR(s.i.bitsShare + s.p.bitsShare + s.b.bitsShare, 1.0, 1e-12);
  EXPECT_NEAR(s.durationSec, 4.0, 1e-9);
  // instant bitrate: brute force over full 1 s windows (25 pictures)
  double mx = 0, mn = 1e18;
  for (size_t i = 24; i < bits.size(); ++i) {
    double sum = 0;
    for (size_t k = i - 24; k <= i; ++k) sum += double(bits[k]);
    mx = std::max(mx, sum);
    mn = std::min(mn, sum);
  }
  EXPECT_NEAR(s.instantBitrateMaxBps, mx, 1e-6);
  EXPECT_NEAR(s.instantBitrateMinBps, mn, 1e-6);
  ASSERT_EQ(s.series.size(), 100u);
  EXPECT_TRUE(s.series[24].windowFull);
  EXPECT_FALSE(s.series[23].windowFull);
  Json j = s.toJson(true);
  EXPECT_EQ(j["frame_types"]["I"]["count"].asInt(), 5);
  EXPECT_EQ(j["series"].size(), 100u);
}

TEST(StreamStats, H264QpMatchesReference) {
  std::vector<uint8_t> es;
  if (!loadFile("es_h264.264", &es)) GTEST_SKIP() << "es_h264.264 missing";
  VideoEsAnalyzer a;
  runAnalyzer(a, es);
  // reference: pic_init_qp_minus26 + slice_qp_delta from ffmpeg -bsf:v trace_headers (one slice per picture)
  const int expected[16] = {26, 27, 33, 33, 26, 32, 33, 26, 31, 32, 26, 31, 32, 26, 32, 25};
  ASSERT_GE(a.pictures().size(), 16u);
  for (int i = 0; i < 16; ++i) EXPECT_DOUBLE_EQ(a.pictures()[size_t(i)].qp, expected[i]) << i;
  StreamStats s = a.streamStats();
  EXPECT_EQ(s.pictureCount, a.pictureCount());
  EXPECT_EQ(s.i.count + s.p.count + s.b.count + s.other.count, s.pictureCount);
  EXPECT_EQ(s.width, 640);
  EXPECT_EQ(s.height, 360);
  EXPECT_EQ(s.rawPictureBytes, 640 * 360 * 3 / 2);
  EXPECT_GT(s.i.encodeRatio, 0);
  EXPECT_GT(s.b.encodeRatio, s.i.encodeRatio);  // B pictures compress more
  EXPECT_GE(s.qpMin, 0);
  EXPECT_LE(s.qpMax, 51);
  EXPECT_LE(s.qpMin, s.qpAvg);
  EXPECT_LE(s.qpAvg, s.qpMax);
  EXPECT_EQ(s.series.size(), size_t(s.pictureCount));
  EXPECT_GE(s.series[30].displayIndex, 0);
  // GopStats agree on the largest picture
  GopStats g = a.gopStats();
  EXPECT_EQ(s.bitsMaxIndex, g.largestPictureIndex);
  EXPECT_EQ(s.bitsMax, g.largestPictureSize * 8);
  EXPECT_GT(s.instantBitrateMaxBps, s.instantBitrateMinBps);
}

TEST(StreamStats, Mpeg2QuantiserScaleAndAv1BaseQ) {
  std::vector<uint8_t> es;
  if (loadFile("es_mpeg2.m2v", &es)) {
    VideoEsAnalyzer a;
    runAnalyzer(a, es);
    ASSERT_GT(a.pictureCount(), 10);
    for (const auto& p : a.pictures()) {
      EXPECT_GT(p.qp, 0.0);  // quantiser_scale (mapped through q_scale_type)
      EXPECT_LE(p.qp, 112.0);
    }
    StreamStats s = a.streamStats(false);
    EXPECT_TRUE(s.series.empty());
    EXPECT_GT(s.qpMax, 0);
  }
  if (loadFile("es_av1.ivf", &es)) {
    VideoEsAnalyzer a;
    runAnalyzer(a, es);
    const Av1Parser* p = a.av1();
    ASSERT_NE(p, nullptr);
    int checked = 0;
    for (const auto& pic : a.pictures()) {
      if (pic.flags & kPicShowExisting) continue;
      EXPECT_GE(pic.qp, 0.0);
      EXPECT_LE(pic.qp, 255.0);
      ++checked;
    }
    EXPECT_GT(checked, 10);
    StreamStats s = a.streamStats();
    EXPECT_GT(s.i.count, 0);
    EXPECT_EQ(s.chromaFormatIdc, 1);
  }
}
