#include <gtest/gtest.h>

#include <cmath>

#include "mats/core/Event.h"
#include "mats/core/FileUtil.h"
#include "mats/qc/AudioErrorDetector.h"
#include "mats/qc/BlackFrameDetector.h"
#include "mats/qc/FreezeFrameDetector.h"
#include "mats/qc/SilenceDetector.h"
#include "mats/qc/VideoErrorDetector.h"
#include "mats/qc/WavFile.h"
#include "test_util.h"

using namespace mats;
using namespace mats::qc;
using namespace qctest;

// ------------------------------------------------------------------ WAV
TEST(WavFile, ReadsPcm16Stereo) {
  const std::string path = testData("audio_sine_m23lufs.wav");
  QCTEST_REQUIRE_FILE(path);
  WavReader r;
  ASSERT_TRUE(r.open(path).ok());
  EXPECT_EQ(r.info().sampleRate, 48000);
  EXPECT_EQ(r.info().channels, 2);
  EXPECT_EQ(r.info().bitsPerSample, 16);
  EXPECT_FALSE(r.info().isFloat);
  EXPECT_NEAR(r.info().durationSec(), 10.0, 0.01);
  AudioFrame f;
  int64_t total = 0;
  float peak = 0.0f;
  while (r.read(4096, &f)) {
    EXPECT_EQ(f.channels, 2);
    EXPECT_EQ(f.sampleRate, 48000);
    EXPECT_NEAR(f.timeSec, double(total) / 48000.0, 1e-9);
    total += f.nbSamples;
    for (float v : f.samples) peak = std::max(peak, std::fabs(v));
    // channels are identical in this file
    for (int i = 0; i < f.nbSamples; ++i) EXPECT_FLOAT_EQ(f.sample(0, i), f.sample(1, i));
  }
  EXPECT_EQ(total, r.info().frameCount);
  // ffmpeg ebur128: sample/true peak -41.1 dBFS
  EXPECT_NEAR(20.0 * std::log10(peak), -41.1, 0.15);
}

TEST(WavFile, WriteReadRoundTrip) {
  AudioFrame a = sineFrame(440.0, 0.5, 0.25, 44100, 2);
  const std::string path = joinPath(tempDirectory(), "mats_qc_roundtrip.wav");
  ASSERT_TRUE(writeWavFile(path, a).ok());
  AudioFrame b;
  WavInfo info;
  ASSERT_TRUE(readWavFile(path, &b, &info).ok());
  EXPECT_EQ(info.sampleRate, 44100);
  EXPECT_EQ(info.channels, 2);
  EXPECT_EQ(b.nbSamples, a.nbSamples);
  double maxErr = 0.0;
  for (size_t i = 0; i < a.samples.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(a.samples[i] - b.samples[i])));
  EXPECT_LT(maxErr, 1.0 / 32000.0);
  // float variant
  ASSERT_TRUE(writeWavFile(path, a, true).ok());
  ASSERT_TRUE(readWavFile(path, &b, &info).ok());
  EXPECT_TRUE(info.isFloat);
  EXPECT_EQ(info.bitsPerSample, 32);
  EXPECT_FLOAT_EQ(a.samples[100], b.samples[100]);
  std::remove(path.c_str());
}

TEST(WavFile, RejectsGarbage) {
  const std::string path = joinPath(tempDirectory(), "mats_qc_garbage.wav");
  ASSERT_TRUE(writeTextFile(path, "this is not a wav file at all......").ok());
  WavReader r;
  EXPECT_FALSE(r.open(path).ok());
  EXPECT_FALSE(r.open("/nonexistent/dir/file.wav").ok());
  std::remove(path.c_str());
}

// ------------------------------------------------------------------ Black
TEST(BlackFrameDetector, OneSegmentWithCorrectDuration) {
  EventRecorder rec;
  BlackFrameDetector det;
  det.setEventSink(&rec, "test");
  const double fps = 25.0;
  // 0-2 s noise, 2-4 s black (luma 0 then 10), 4-6 s noise
  for (int i = 0; i < 150; ++i) {
    const double t = i / fps;
    VideoFrame f;
    if (t >= 2.0 && t < 4.0) f = flatFrame(320, 240, (i % 2) ? 10 : 0, t);
    else f = noiseFrame(320, 240, uint32_t(i), t);
    const bool black = det.process(f);
    EXPECT_EQ(black, t >= 2.0 && t < 4.0) << "frame " << i;
  }
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].startSec, 2.0, 0.001);
  EXPECT_NEAR(det.segments()[0].endSec, 4.0, 0.001);
  EXPECT_NEAR(det.segments()[0].durationSec(), 2.0, 0.001);
  EXPECT_GE(det.segments()[0].measure, 0.98);
  EXPECT_EQ(det.blackFrames(), 50);
  EXPECT_EQ(rec.countByCode("black_frame_start"), 1u);
  EXPECT_EQ(rec.countByCode("black_frame_end"), 1u);
  for (const auto& e : rec.events()) EXPECT_EQ(e.category, "Video");
  Json j = det.toJson();
  EXPECT_EQ(j["segments"].size(), 1u);
}

TEST(BlackFrameDetector, ShortRunIgnoredAndOpenRunClosedOnFinish) {
  BlackFrameDetector det;
  const double fps = 25.0;
  for (int i = 0; i < 100; ++i) {
    const double t = i / fps;
    // 5 black frames (0.2 s) at 1 s: ignored; black from 3 s to the end: closed on finish
    if ((t >= 1.0 && t < 1.2) || t >= 3.0) det.process(flatFrame(64, 48, 5, t));
    else det.process(noiseFrame(64, 48, uint32_t(i), t));
  }
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].startSec, 3.0, 0.001);
  EXPECT_NEAR(det.segments()[0].endSec, 4.0, 0.05);
}

TEST(BlackFrameDetector, TenBitAndNoTimestamps) {
  BlackFrameDetector::Options o;
  o.fallbackFrameRate = 50.0;
  BlackFrameDetector det(o);
  // 10-bit luma 40 == 10 in 8-bit scale -> black; no timeSec: frame counter at 50 fps
  for (int i = 0; i < 100; ++i) det.process(flatFrame(64, 48, 40, -1.0, PixelFormat::YUV420P10));
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].durationSec(), 2.0, 0.001);
  // 10-bit broadcast black (Y=64 == 16 in 8-bit) -> black with the default threshold (0.10 of full scale)
  BlackFrameDetector det3(o);
  for (int i = 0; i < 50; ++i) det3.process(flatFrame(64, 48, 64, -1.0, PixelFormat::YUV420P10));
  det3.finish();
  EXPECT_EQ(det3.segments().size(), 1u);
  // luma 160 (10-bit) ~ 40 (8-bit) -> dark grey, not black
  BlackFrameDetector det2(o);
  for (int i = 0; i < 100; ++i) det2.process(flatFrame(64, 48, 160, -1.0, PixelFormat::YUV420P10));
  det2.finish();
  EXPECT_TRUE(det2.segments().empty());
}

// ------------------------------------------------------------------ Freeze
TEST(FreezeFrameDetector, FrozenSegment) {
  EventRecorder rec;
  FreezeFrameDetector det;
  det.setEventSink(&rec, "test");
  const double fps = 25.0;
  const VideoFrame frozen = noiseFrame(320, 240, 4242u);
  for (int i = 0; i < 150; ++i) {
    const double t = i / fps;
    VideoFrame f;
    if (t >= 2.0 && t < 4.0) {
      f = frozen;
      f.timeSec = t;
    } else {
      f = noiseFrame(320, 240, uint32_t(i), t);
    }
    det.process(f);
  }
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].startSec, 2.0, 0.001);
  EXPECT_NEAR(det.segments()[0].endSec, 4.0, 0.001);
  EXPECT_EQ(rec.countByCode("freeze_frame_start"), 1u);
  EXPECT_EQ(rec.countByCode("freeze_frame_end"), 1u);
}

TEST(FreezeFrameDetector, BlackAndFreezePatternLikeTestFile) {
  // qc_black_freeze.mp4 pattern: 0-2 normal, 2-4 black, 4-6 frozen, 6-8 normal
  BlackFrameDetector black;
  FreezeFrameDetector freeze;
  const double fps = 25.0;
  const VideoFrame frozen = noiseFrame(320, 240, 99u);
  for (int i = 0; i < 200; ++i) {
    const double t = i / fps;
    VideoFrame f;
    if (t >= 2.0 && t < 4.0) f = flatFrame(320, 240, 0, t);
    else if (t >= 4.0 && t < 6.0) {
      f = frozen;
      f.timeSec = t;
    } else f = noiseFrame(320, 240, uint32_t(i), t);
    black.process(f);
    freeze.process(f);
  }
  black.finish();
  freeze.finish();
  ASSERT_EQ(black.segments().size(), 1u);
  EXPECT_NEAR(black.segments()[0].startSec, 2.0, 0.001);
  EXPECT_NEAR(black.segments()[0].durationSec(), 2.0, 0.001);
  ASSERT_EQ(freeze.segments().size(), 1u);
  EXPECT_NEAR(freeze.segments()[0].startSec, 4.0, 0.001);
  EXPECT_NEAR(freeze.segments()[0].durationSec(), 2.0, 0.001);
}

TEST(FreezeFrameDetector, ToleratesCodingNoiseAndIgnoresResolutionChange) {
  FreezeFrameDetector det;
  const double fps = 25.0;
  // frozen content with small per-pixel noise (+-1) must still count as frozen thanks to block averaging
  VideoFrame base = noiseFrame(320, 240, 5u);
  uint32_t s = 1;
  for (int i = 0; i < 100; ++i) {
    VideoFrame f = base;
    f.timeSec = i / fps;
    for (int y = 0; y < f.height; ++y) {
      uint8_t* row = f.row(0, y);
      for (int x = 0; x < f.width; ++x) {
        s = s * 1664525u + 1013904223u;
        int d = int((s >> 16) % 3u) - 1;
        row[x] = uint8_t(std::min(255, std::max(0, int(row[x]) + d)));
      }
    }
    det.process(f);
  }
  det.finish();
  ASSERT_EQ(det.segments().size(), 1u);
  EXPECT_NEAR(det.segments()[0].durationSec(), 4.0, 0.001);

  FreezeFrameDetector det2;
  for (int i = 0; i < 100; ++i) {
    VideoFrame f = flatFrame((i % 2) ? 320 : 640, (i % 2) ? 240 : 480, 128, i / fps);
    det2.process(f);
    EXPECT_LT(det2.lastMad(), 0.0);  // never comparable
  }
  det2.finish();
  EXPECT_TRUE(det2.segments().empty());
}

// ------------------------------------------------------------------ Silence
TEST(SilenceDetector, FindsGapInTestFile) {
  const std::string path = testData("audio_silence_gap.wav");
  QCTEST_REQUIRE_FILE(path);
  for (int mode = 0; mode < 2; ++mode) {
    SilenceDetector::Options o;
    o.digitalSilence = (mode == 1);
    EventRecorder rec;
    SilenceDetector det(o);
    det.setEventSink(&rec, "test");
    WavReader r;
    ASSERT_TRUE(r.open(path).ok());
    AudioFrame f;
    while (r.read(1024, &f)) det.process(f);
    det.finish();
    ASSERT_EQ(det.segments().size(), 1u) << "mode " << mode;
    EXPECT_NEAR(det.segments()[0].startSec, 3.0, 0.15);
    EXPECT_NEAR(det.segments()[0].endSec, 6.0, 0.15);
    EXPECT_EQ(rec.countByCode("silence_start"), 1u);
    EXPECT_EQ(rec.countByCode("silence_end"), 1u);
    EXPECT_NEAR(det.processedSec(), 9.0, 0.01);
  }
}

TEST(SilenceDetector, ContinuousToneAndQuietToneThreshold) {
  SilenceDetector det;
  for (int i = 0; i < 40; ++i) det.process(sineFrame(1000.0, 0.01, 0.1, 48000, 2, i * 0.1));  // -43 dBFS peak
  det.finish();
  EXPECT_TRUE(det.segments().empty());
  // -70 dBFS tone is silence with the default -60 dBFS threshold
  SilenceDetector det2;
  for (int i = 0; i < 40; ++i) det2.process(sineFrame(1000.0, dbToLin(-70.0), 0.1, 48000, 2, i * 0.1));
  det2.finish();
  ASSERT_EQ(det2.segments().size(), 1u);
  EXPECT_NEAR(det2.segments()[0].durationSec(), 4.0, 0.11);
  // ...but not in digital-silence mode
  SilenceDetector::Options o;
  o.digitalSilence = true;
  SilenceDetector det3(o);
  for (int i = 0; i < 40; ++i) det3.process(sineFrame(1000.0, dbToLin(-70.0), 0.1, 48000, 2, i * 0.1));
  det3.finish();
  EXPECT_TRUE(det3.segments().empty());
}

// ------------------------------------------------------------------ Audio errors
TEST(AudioErrorDetector, ClippingFile) {
  const std::string path = testData("audio_clipping.wav");
  QCTEST_REQUIRE_FILE(path);
  EventRecorder rec;
  AudioErrorDetector det;
  det.setEventSink(&rec, "test");
  WavReader r;
  ASSERT_TRUE(r.open(path).ok());
  AudioFrame f;
  while (r.read(1024, &f)) det.process(f);
  det.finish();
  EXPECT_GT(det.clipping().runs, 1000);
  EXPECT_GE(det.clipping().maxRun, 3);
  EXPECT_GT(det.clipping().totalDurationSec, 0.5);
  EXPECT_GT(rec.countByCode("audio_clipping"), 0u);
  ASSERT_FALSE(det.clippingSegments().empty());
  EXPECT_NEAR(det.clippingSegments().front().startSec, 0.0, 0.11);
  EXPECT_NEAR(det.clippingSegments().back().endSec, 3.0, 0.11);
}

TEST(AudioErrorDetector, SyntheticConditions) {
  // DC offset
  {
    EventRecorder rec;
    AudioErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 30; ++i) {
      AudioFrame a = sineFrame(1000.0, 0.1, 0.1, 48000, 2, i * 0.1);
      for (float& v : a.samples) v += 0.1f;
      det.process(a);
    }
    det.finish();
    EXPECT_GT(rec.countByCode("audio_dc_offset"), 0u);
    EXPECT_NEAR(det.maxDcOffset(), 0.1, 0.01);
  }
  // phase inversion L = -R
  {
    EventRecorder rec;
    AudioErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 30; ++i) det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, i * 0.1, {1.0, -1.0}));
    det.finish();
    EXPECT_EQ(rec.countByCode("audio_phase_inverted"), 1u);
    EXPECT_LT(det.lastCorrelation(), -0.99);
    EXPECT_EQ(rec.countByCode("audio_mono"), 0u);
  }
  // channel imbalance (R 12 dB below L)
  {
    EventRecorder rec;
    AudioErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 30; ++i) det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, i * 0.1, {1.0, dbToLin(-12.0)}));
    det.finish();
    EXPECT_EQ(rec.countByCode("audio_channel_imbalance"), 1u);
    ASSERT_EQ(det.imbalanceSegments().size(), 1u);
    EXPECT_NEAR(det.imbalanceSegments()[0].measure, 12.0, 0.5);
  }
  // mono (identical channels) after the 10 s sustain
  {
    EventRecorder rec;
    AudioErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 120; ++i) det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, i * 0.1));
    det.finish();
    EXPECT_EQ(rec.countByCode("audio_mono"), 1u);
    EXPECT_EQ(rec.countByCode("audio_channel_imbalance"), 0u);
    EXPECT_EQ(rec.countByCode("audio_clipping"), 0u);
  }
  // dropout: 20 ms of zeros inside a tone
  {
    EventRecorder rec;
    AudioErrorDetector det;
    det.setEventSink(&rec, "t");
    AudioFrame a = sineFrame(1000.0, 0.3, 2.0, 48000, 2);
    for (int i = 48000; i < 48000 + 960; ++i) {
      a.samples[size_t(i) * 2] = 0.0f;
      a.samples[size_t(i) * 2 + 1] = 0.0f;
    }
    det.process(a);
    det.finish();
    ASSERT_EQ(det.dropouts().size(), 1u);
    EXPECT_NEAR(det.dropouts()[0].startSec, 1.0, 0.006);
    EXPECT_NEAR(det.dropouts()[0].durationSec(), 0.02, 0.006);
    EXPECT_EQ(rec.countByCode("audio_dropout"), 1u);
  }
  // timestamp gap and overlap
  {
    EventRecorder rec;
    AudioErrorDetector det;
    det.setEventSink(&rec, "t");
    det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, 0.0));
    det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, 0.1));
    det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, 0.25));  // 50 ms gap
    det.process(sineFrame(1000.0, 0.1, 0.1, 48000, 2, 0.33));  // 20 ms overlap
    det.finish();
    EXPECT_EQ(det.gapCount(), 1);
    EXPECT_EQ(det.overlapCount(), 1);
    EXPECT_NEAR(det.totalGapSec(), 0.05, 0.001);
    EXPECT_EQ(rec.countByCode("audio_gap"), 1u);
    EXPECT_EQ(rec.countByCode("audio_overlap"), 1u);
  }
}

// ------------------------------------------------------------------ Video errors
TEST(VideoErrorDetector, TimingAndFormatChanges) {
  EventRecorder rec;
  VideoErrorDetector::Options o;
  o.frameRate = 25.0;
  VideoErrorDetector det(o);
  det.setEventSink(&rec, "t");
  for (int i = 0; i < 50; ++i) {
    if (i == 20 || i == 21) continue;  // two dropped frames
    VideoFrame f = noiseFrame(160, 120, uint32_t(i), i / 25.0);
    det.process(f);
  }
  det.process(noiseFrame(160, 120, 50u, 49 / 25.0));  // duplicate timestamp
  det.process(noiseFrame(320, 240, 51u, 50 / 25.0));  // resolution change
  VideoFrame f10 = flatFrame(320, 240, 512, 51 / 25.0, PixelFormat::YUV420P10);  // pixel format change
  f10.sarNum = 4;
  f10.sarDen = 3;  // SAR change
  f10.interlaced = true;
  det.process(f10);
  det.process(noiseFrame(320, 240, 52u, 100.0));  // discontinuity (jump > 10 s)
  det.noteDecodeErrors(3);
  det.noteDecodeErrors(3);
  det.noteDecodeErrors(5);
  det.finish();
  EXPECT_EQ(det.droppedFrames(), 2);
  EXPECT_EQ(det.duplicateFrames(), 1);
  EXPECT_EQ(det.discontinuities(), 1);
  EXPECT_EQ(det.resolutionChanges(), 1);
  EXPECT_EQ(det.pixelFormatChanges(), 2);  // to 10-bit and back
  EXPECT_EQ(det.sarChanges(), 2);  // to 4:3 and back
  EXPECT_EQ(det.scanTypeChanges(), 2);
  EXPECT_EQ(det.decodeErrors(), 5);
  EXPECT_EQ(rec.countByCode("video_frame_drop"), 1u);
  EXPECT_EQ(rec.countByCode("video_frame_duplicate"), 1u);
  EXPECT_EQ(rec.countByCode("video_pts_discontinuity"), 1u);
  EXPECT_EQ(rec.countByCode("video_resolution_change"), 1u);
  EXPECT_EQ(rec.countByCode("video_pixel_format_change"), 2u);
  EXPECT_EQ(rec.countByCode("video_sar_change"), 2u);
  EXPECT_EQ(rec.countByCode("video_decode_error"), 2u);
  EXPECT_GT(det.sceneCuts(), 0);
}

TEST(VideoErrorDetector, IllegalLevelsLetterboxFlashCombing) {
  // illegal levels: super-white picture
  {
    EventRecorder rec;
    VideoErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 25; ++i) det.process(flatFrame(160, 120, 250, i / 25.0));
    det.finish();
    EXPECT_EQ(det.illegalLevelFrames(), 25);
    EXPECT_GT(det.maxIllegalFraction(), 0.99);
    EXPECT_EQ(rec.countByCode("video_illegal_levels"), 1u);
    ASSERT_EQ(det.illegalLevelSegments().size(), 1u);
    EXPECT_NEAR(det.illegalLevelSegments()[0].durationSec(), 1.0, 0.05);
    // full range content is not checked
    VideoErrorDetector det2;
    for (int i = 0; i < 25; ++i) {
      VideoFrame f = flatFrame(160, 120, 250, i / 25.0);
      f.colorRange = 2;
      det2.process(f);
    }
    det2.finish();
    EXPECT_TRUE(det2.illegalLevelSegments().empty());
  }
  // letterbox: 1920x1080 with 140 px bars top and bottom
  {
    EventRecorder rec;
    VideoErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 50; ++i) {
      VideoFrame f = noiseFrame(1920, 1080, uint32_t(i), i / 25.0);
      for (int y = 0; y < 1080; ++y)
        if (y < 140 || y >= 1080 - 140) std::fill(f.row(0, y), f.row(0, y) + 1920, uint8_t(16));
      det.process(f);
    }
    det.finish();
    EXPECT_EQ(rec.countByCode("video_letterbox"), 1u);
    EXPECT_EQ(rec.countByCode("video_pillarbox"), 0u);
    EXPECT_TRUE(det.activePicture().valid);
    EXPECT_NEAR(det.activePicture().barTop, 140, 2);
    EXPECT_NEAR(det.activePicture().barBottom, 140, 2);
    EXPECT_NEAR(det.activePicture().height, 800, 4);
    EXPECT_EQ(det.activePicture().width, 1920);
    ASSERT_EQ(det.letterboxSegments().size(), 1u);
  }
  // flash: alternating black / white frames
  {
    EventRecorder rec;
    VideoErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 50; ++i) det.process(flatFrame(160, 120, (i % 2) ? 235 : 16, i / 25.0));
    det.finish();
    EXPECT_GE(det.flashWarnings(), 1);
    EXPECT_GE(rec.countByCode("video_flash_warning"), 1u);
    // steady picture: no flash
    VideoErrorDetector det2;
    for (int i = 0; i < 50; ++i) det2.process(flatFrame(160, 120, 128, i / 25.0));
    det2.finish();
    EXPECT_EQ(det2.flashWarnings(), 0);
  }
  // combing: alternate lines bright / dark
  {
    EventRecorder rec;
    VideoErrorDetector det;
    det.setEventSink(&rec, "t");
    for (int i = 0; i < 10; ++i) {
      VideoFrame f = flatFrame(160, 120, 128, i / 25.0);
      for (int y = 0; y < 120; ++y) std::fill(f.row(0, y), f.row(0, y) + 160, uint8_t((y % 2) ? 180 : 80));
      det.process(f);
    }
    det.finish();
    EXPECT_GT(det.lastCombingFraction(), 0.5);
    EXPECT_EQ(rec.countByCode("video_combing"), 1u);
    VideoErrorDetector det2;
    for (int i = 0; i < 10; ++i) det2.process(noiseFrame(160, 120, uint32_t(i), i / 25.0, 100, 110));
    det2.finish();
    EXPECT_LT(det2.lastCombingFraction(), 0.05);
  }
  // per second statistics
  {
    VideoErrorDetector det;
    for (int i = 0; i < 75; ++i) det.process(flatFrame(64, 48, 100, i / 25.0));
    det.finish();
    ASSERT_EQ(det.meanLumaSeries().size(), 3u);
    EXPECT_NEAR(det.meanLumaSeries().samples()[0].v, 100.0, 0.01);
    EXPECT_NEAR(det.contrastSeries().samples()[0].v, 0.0, 0.01);
  }
}
