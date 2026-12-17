#include <gtest/gtest.h>

#include <cmath>

#include "mats/qc/LoudnessMeter.h"
#include "mats/qc/WavFile.h"
#include "test_util.h"

using namespace mats;
using namespace mats::qc;
using namespace qctest;

namespace {
// Analytical loudness of a stereo (or any equally weighted set of) sine tones with amplitude A on each listed channel.
double analyticalLufs(double amplitude, const std::vector<double>& weights, double freq, double fs) {
  double sum = 0.0;
  for (double w : weights) sum += w * 0.5 * amplitude * amplitude;
  const double kGainDb = LoudnessMeter::kWeightingGainDb(freq, fs);
  return 10.0 * std::log10(sum) + kGainDb - 0.691;
}

void feed(LoudnessMeter& m, const AudioFrame& all, int chunk = 1024) {
  AudioFrame f;
  f.sampleRate = all.sampleRate;
  f.channels = all.channels;
  f.channelLayout = all.channelLayout;
  for (int pos = 0; pos < all.nbSamples; pos += chunk) {
    const int n = std::min(chunk, all.nbSamples - pos);
    f.nbSamples = n;
    f.timeSec = double(pos) / all.sampleRate;
    f.samples.assign(all.samples.begin() + size_t(pos) * size_t(all.channels), all.samples.begin() + size_t(pos + n) * size_t(all.channels));
    m.process(f);
  }
}
}  // namespace

TEST(LoudnessMeter, CoefficientsMatchPublished48k) {
  LoudnessMeter::BiquadCoeffs c1 = LoudnessMeter::preFilterCoeffs(48000.0);
  EXPECT_NEAR(c1.b0, 1.53512485958697, 1e-5);
  EXPECT_NEAR(c1.b1, -2.69169618940638, 1e-5);
  EXPECT_NEAR(c1.b2, 1.19839281085285, 1e-5);
  EXPECT_NEAR(c1.a1, -1.69065929318241, 1e-5);
  EXPECT_NEAR(c1.a2, 0.73248077421585, 1e-5);
  LoudnessMeter::BiquadCoeffs c2 = LoudnessMeter::rlbFilterCoeffs(48000.0);
  EXPECT_NEAR(c2.b0, 1.0, 1e-9);
  EXPECT_NEAR(c2.b1, -2.0, 1e-9);
  EXPECT_NEAR(c2.b2, 1.0, 1e-9);
  EXPECT_NEAR(c2.a1, -1.99004745483398, 1e-5);
  EXPECT_NEAR(c2.a2, 0.99007225036621, 1e-5);
  // the -0.691 offset is defined so that a 997 Hz tone reads its RMS level: K gain = +0.691 dB
  EXPECT_NEAR(LoudnessMeter::kWeightingGainDb(997.0, 48000.0), 0.691, 0.005);
  // the re-derived filters at 44.1 kHz follow the same analogue prototype: same gain at 997 Hz
  EXPECT_NEAR(LoudnessMeter::kWeightingGainDb(997.0, 44100.0), 0.691, 0.02);
  EXPECT_NEAR(LoudnessMeter::kWeightingGainDb(997.0, 96000.0), 0.691, 0.02);
  EXPECT_NEAR(LoudnessMeter::kWeightingGainDb(10000.0, 96000.0), LoudnessMeter::kWeightingGainDb(10000.0, 48000.0), 0.1);
}

TEST(LoudnessMeter, FullScale997HzMonoIsMinus3LKFS) {
  // BS.1770-4: a 0 dBFS 997 Hz sine on one channel reads -3.01 LKFS
  LoudnessMeter m;
  feed(m, sineFrame(997.0, 1.0, 5.0, 48000, 1));
  EXPECT_NEAR(m.integrated(), -3.01, 0.05);
  EXPECT_NEAR(m.momentary(), -3.01, 0.05);
  EXPECT_NEAR(m.shortTerm(), -3.01, 0.05);
  EXPECT_NEAR(m.truePeak(), 0.0, 0.1);
  EXPECT_NEAR(m.samplePeak(), 0.0, 0.01);
}

TEST(LoudnessMeter, StereoSineMatchesAnalyticalValue) {
  const double amp = dbToLin(-18.0);
  LoudnessMeter m;
  feed(m, sineFrame(1000.0, amp, 10.0, 48000, 2));
  const double expected = analyticalLufs(amp, {1.0, 1.0}, 1000.0, 48000.0);
  EXPECT_NEAR(expected, -18.0, 0.05);  // sanity: 2 channels at -18 dBFS peak -> -21 dBFS RMS each, +3 dB sum, +0.7 K, -0.691
  EXPECT_NEAR(m.integrated(), expected, 0.1);
  EXPECT_NEAR(m.maxMomentary(), expected, 0.1);
  EXPECT_NEAR(m.maxShortTerm(), expected, 0.1);
  EXPECT_NEAR(m.loudnessRange(), 0.0, 0.1);
  EXPECT_NEAR(m.truePeak(), -18.0, 0.1);
  EXPECT_NEAR(m.samplePeak(), -18.0, 0.05);
  // 100 ms hop: 10 s gives 97 momentary values (first after 400 ms) and 71 short-term values (first after 3 s)
  EXPECT_EQ(m.gatingBlockCount(), 97u);
  EXPECT_EQ(m.momentarySeries().size(), 97u);
  EXPECT_EQ(m.shortTermSeries().size(), 71u);
  EXPECT_NEAR(m.momentarySeries().samples().front().t, 0.4, 1e-6);
  EXPECT_NEAR(m.shortTermSeries().samples().front().t, 3.0, 1e-6);
  Json j = m.toJson();
  EXPECT_NEAR(j["integratedLufs"].asDouble(), expected, 0.1);
  EXPECT_EQ(j["channels"].asInt(), 2);
  EXPECT_EQ(j["truePeakPerChannelDbtp"].size(), 2u);
}

TEST(LoudnessMeter, SineTestFileMatchesFfmpegEbur128) {
  const std::string path = testData("audio_sine_m23lufs.wav");
  QCTEST_REQUIRE_FILE(path);
  WavReader r;
  ASSERT_TRUE(r.open(path).ok());
  LoudnessMeter m;
  AudioFrame f;
  while (r.read(1024, &f)) m.process(f);
  // ffmpeg: I = -41.1 LUFS, LRA 0.0 LU, true peak -41.1 dBFS
  EXPECT_NEAR(m.integrated(), -41.1, 0.2);
  EXPECT_NEAR(m.loudnessRange(), 0.0, 0.2);
  EXPECT_NEAR(m.maxMomentary(), -41.1, 0.3);
  EXPECT_NEAR(m.maxShortTerm(), -41.1, 0.3);
  EXPECT_NEAR(m.truePeak(), -41.1, 0.2);
  EXPECT_NEAR(m.samplePeak(), -41.1, 0.15);
  EXPECT_NEAR(m.processedSec(), 10.0, 0.01);
  EXPECT_EQ(m.channelWeights().size(), 2u);
  EXPECT_DOUBLE_EQ(m.channelWeights()[0], 1.0);
}

TEST(LoudnessMeter, SilenceGapFileGatingMatchesFfmpeg) {
  const std::string path = testData("audio_silence_gap.wav");
  QCTEST_REQUIRE_FILE(path);
  WavReader r;
  ASSERT_TRUE(r.open(path).ok());
  LoudnessMeter m;
  AudioFrame f;
  while (r.read(4096, &f)) m.process(f);
  // ffmpeg: I = -41.3 LUFS (gated blocks at the gap edges pull it down slightly), LRA 9.7 LU
  EXPECT_NEAR(m.integrated(), -41.3, 0.3);
  EXPECT_NEAR(m.loudnessRange(), 9.7, 1.0);
  EXPECT_NEAR(m.maxShortTerm(), -41.1, 0.3);
  EXPECT_NEAR(m.relativeThreshold(), -51.4, 0.5);
}

TEST(LoudnessMeter, TruePeakOversampling) {
  // full scale sine: true peak 0 dBTP
  {
    LoudnessMeter m;
    feed(m, sineFrame(1000.0, 1.0, 2.0, 48000, 2));
    EXPECT_NEAR(m.truePeak(), 0.0, 0.1);
    EXPECT_NEAR(m.truePeakPerChannel()[0], 0.0, 0.1);
    EXPECT_NEAR(m.truePeakLinear(0), 1.0, 0.012);
  }
  // fs/4 sine sampled at +-45 degrees: sample peak is -3.01 dBFS but the waveform peaks at 0 dBTP between samples
  {
    LoudnessMeter m;
    feed(m, sineFrame(12000.0, 1.0, 2.0, 48000, 1, 0.0, {}, kPi / 4.0));
    EXPECT_NEAR(m.samplePeak(), -3.01, 0.05);
    EXPECT_NEAR(m.truePeak(), 0.0, 0.15);
  }
  // sample peak only when disabled
  {
    LoudnessMeter::Options o;
    o.truePeakEnabled = false;
    LoudnessMeter m(o);
    feed(m, sineFrame(12000.0, 1.0, 2.0, 48000, 1, 0.0, {}, kPi / 4.0));
    EXPECT_NEAR(m.truePeak(), -3.01, 0.05);
  }
  // the interpolation FIR: DC gain per phase ~1
  std::vector<double> h = LoudnessMeter::designInterpolationFir(4, 12);
  ASSERT_EQ(h.size(), 48u);
  for (int p = 0; p < 4; ++p) {
    double s = 0.0;
    for (int k = 0; k < 12; ++k) s += h[size_t(p + 4 * k)];
    EXPECT_NEAR(s, 1.0, 0.002);
  }
}

TEST(LoudnessMeter, ResampledFilterMatches48k) {
  const double amp = dbToLin(-18.0);
  LoudnessMeter m48, m441, m96;
  feed(m48, sineFrame(1000.0, amp, 6.0, 48000, 2));
  feed(m441, sineFrame(1000.0, amp, 6.0, 44100, 2));
  feed(m96, sineFrame(1000.0, amp, 6.0, 96000, 2));
  EXPECT_NEAR(m441.integrated(), m48.integrated(), 0.1);
  EXPECT_NEAR(m96.integrated(), m48.integrated(), 0.1);
  EXPECT_NEAR(m441.truePeak(), m48.truePeak(), 0.1);
  // a 100 Hz tone exercises the RLB high-pass region
  LoudnessMeter l48, l441;
  feed(l48, sineFrame(100.0, amp, 6.0, 48000, 2));
  feed(l441, sineFrame(100.0, amp, 6.0, 44100, 2));
  EXPECT_NEAR(l441.integrated(), l48.integrated(), 0.1);
  EXPECT_LT(l48.integrated(), m48.integrated() - 0.3);  // K-weighting attenuates 100 Hz
}

TEST(LoudnessMeter, SurroundChannelWeights) {
  // inferred from channel count
  std::vector<double> w6 = LoudnessMeter::inferChannelWeights(6, 0);
  ASSERT_EQ(w6.size(), 6u);
  EXPECT_DOUBLE_EQ(w6[0], 1.0);
  EXPECT_DOUBLE_EQ(w6[2], 1.0);
  EXPECT_DOUBLE_EQ(w6[3], 0.0);  // LFE
  EXPECT_DOUBLE_EQ(w6[4], 1.41);
  EXPECT_DOUBLE_EQ(w6[5], 1.41);
  std::vector<double> w8 = LoudnessMeter::inferChannelWeights(8, 0);
  ASSERT_EQ(w8.size(), 8u);
  EXPECT_DOUBLE_EQ(w8[3], 0.0);
  EXPECT_DOUBLE_EQ(w8[4], 1.0);   // back
  EXPECT_DOUBLE_EQ(w8[6], 1.41);  // side
  // from FFmpeg masks: 5.1 (FL FR FC LFE BL BR) -> BL/BR are the ITU surrounds
  std::vector<double> m51 = LoudnessMeter::inferChannelWeights(6, 0x3F);
  EXPECT_DOUBLE_EQ(m51[3], 0.0);
  EXPECT_DOUBLE_EQ(m51[4], 1.41);
  // 5.1(side)
  std::vector<double> m51s = LoudnessMeter::inferChannelWeights(6, 0x60F);
  EXPECT_DOUBLE_EQ(m51s[4], 1.41);
  // 7.1 (FL FR FC LFE BL BR SL SR): back 1.0, side 1.41
  std::vector<double> m71 = LoudnessMeter::inferChannelWeights(8, 0x63F);
  EXPECT_DOUBLE_EQ(m71[4], 1.0);
  EXPECT_DOUBLE_EQ(m71[6], 1.41);
  // mono
  EXPECT_DOUBLE_EQ(LoudnessMeter::inferChannelWeights(1, 0)[0], 1.0);

  // end-to-end: tone only on Ls/Rs is 10*log10(1.41) = +1.49 LU louder than the same tone on L/R
  const double amp = dbToLin(-20.0);
  LoudnessMeter front, surround, lfeOnly;
  feed(front, sineFrame(1000.0, amp, 4.0, 48000, 6, 0.0, {1, 1, 0, 0, 0, 0}));
  feed(surround, sineFrame(1000.0, amp, 4.0, 48000, 6, 0.0, {0, 0, 0, 0, 1, 1}));
  feed(lfeOnly, sineFrame(1000.0, amp, 4.0, 48000, 6, 0.0, {0, 0, 0, 1, 0, 0}));
  EXPECT_NEAR(surround.integrated() - front.integrated(), 10.0 * std::log10(1.41), 0.05);
  EXPECT_NEAR(front.integrated(), analyticalLufs(amp, {1.0, 1.0}, 1000.0, 48000.0), 0.1);
  EXPECT_FALSE(std::isfinite(lfeOnly.integrated()));  // LFE does not contribute
  EXPECT_NEAR(lfeOnly.truePeak(), -20.0, 0.1);         // but its peak is still measured
}

TEST(LoudnessMeter, GatingDropsSilenceAndQuietParts) {
  // 4 s tone at -20 dBFS, 4 s digital silence, 4 s tone: integrated must equal the tone alone (silence gated)
  const double amp = dbToLin(-20.0);
  LoudnessMeter tone, gapped;
  feed(tone, sineFrame(1000.0, amp, 8.0, 48000, 2));
  AudioFrame a = sineFrame(1000.0, amp, 12.0, 48000, 2);
  for (int i = 4 * 48000; i < 8 * 48000; ++i) {
    a.samples[size_t(i) * 2] = 0.0f;
    a.samples[size_t(i) * 2 + 1] = 0.0f;
  }
  feed(gapped, a);
  EXPECT_NEAR(gapped.integrated(), tone.integrated(), 0.25);
  EXPECT_GT(gapped.loudnessRange(), 5.0);  // partial windows create a range
  // a -40 dB quieter passage is removed by the relative gate (-10 LU)
  AudioFrame b = sineFrame(1000.0, amp, 12.0, 48000, 2);
  for (int i = 4 * 48000; i < 8 * 48000; ++i) {
    b.samples[size_t(i) * 2] *= 0.01f;
    b.samples[size_t(i) * 2 + 1] *= 0.01f;
  }
  LoudnessMeter quiet;
  feed(quiet, b);
  EXPECT_NEAR(quiet.integrated(), tone.integrated(), 0.3);
  // reset clears everything
  quiet.reset();
  EXPECT_FALSE(std::isfinite(quiet.integrated()));
  EXPECT_EQ(quiet.gatingBlockCount(), 0u);
}

TEST(LoudnessNormalization, SuggestsGainAndLimiter) {
  LoudnessNormalization::Result r = LoudnessNormalization::suggest(-30.0, -8.0, -23.0, -1.0);
  EXPECT_TRUE(r.valid);
  EXPECT_NEAR(r.gainDb, 7.0, 1e-9);
  EXPECT_FALSE(r.limiterNeeded);
  EXPECT_NEAR(r.resultingLufs, -23.0, 1e-9);
  EXPECT_NEAR(r.resultingTruePeakDbtp, -1.0, 1e-9);
  r = LoudnessNormalization::suggest(-30.0, -5.0, -23.0, -1.0);
  EXPECT_TRUE(r.limiterNeeded);
  EXPECT_NEAR(r.gainDb, 4.0, 1e-9);
  EXPECT_NEAR(r.gainToTargetDb, 7.0, 1e-9);
  EXPECT_NEAR(r.resultingLufs, -26.0, 1e-9);
  r = LoudnessNormalization::suggest(-std::numeric_limits<double>::infinity(), -5.0, -23.0, -1.0);
  EXPECT_FALSE(r.valid);
}
