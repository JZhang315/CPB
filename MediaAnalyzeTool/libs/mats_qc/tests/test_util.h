// Shared helpers for mats_qc tests: synthetic frames and a synthetic FrameSource.
#pragma once
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "mats/core/FileUtil.h"
#include "mats/core/Frame.h"
#include "mats/core/FrameSource.h"

namespace qctest {

inline std::string testData(const char* name) { return std::string(MATS_TESTDATA_DIR) + "/" + name; }
inline std::string profilesDir() { return std::string(MATS_TESTDATA_DIR) + "/../profiles"; }

#define QCTEST_REQUIRE_FILE(path)                                   \
  do {                                                              \
    if (!mats::fileExists(path)) GTEST_SKIP() << "missing test asset " << (path); \
  } while (0)

constexpr double kPi = 3.14159265358979323846;

// Uniform picture with the given luma (native units of the format) and neutral chroma.
inline mats::VideoFrame flatFrame(int w, int h, int luma, double t = -1.0, mats::PixelFormat fmt = mats::PixelFormat::YUV420P) {
  mats::VideoFrame f;
  f.allocate(w, h, fmt);
  const int planes = f.planeCount();
  const int mid = 1 << (f.bitDepth() - 1);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) f.setSample(0, x, y, luma);
  if (planes > 1 && mats::pixelFormatInfo(fmt).hasChroma) {
    for (int y = 0; y < h; y += 2)
      for (int x = 0; x < w; x += 2) {
        f.setSample(1, x, y, mid);
        f.setSample(2, x, y, mid);
      }
  }
  f.timeSec = t;
  return f;
}

// Pseudo random picture (deterministic for a given seed), luma within [lo, hi].
inline mats::VideoFrame noiseFrame(int w, int h, uint32_t seed, double t = -1.0, int lo = 40, int hi = 220) {
  mats::VideoFrame f;
  f.allocate(w, h, mats::PixelFormat::YUV420P);
  uint32_t s = seed * 2654435761u + 12345u;
  for (int y = 0; y < h; ++y) {
    uint8_t* row = f.row(0, y);
    for (int x = 0; x < w; ++x) {
      s = s * 1664525u + 1013904223u;
      row[x] = uint8_t(lo + int((s >> 16) % uint32_t(hi - lo + 1)));
    }
  }
  for (int p = 1; p < 3; ++p)
    for (int y = 0; y < f.planeHeight(p); ++y) {
      uint8_t* row = f.row(p, y);
      for (int x = 0; x < f.planeWidth(p); ++x) row[x] = 128;
    }
  f.timeSec = t;
  return f;
}

// Sine tone, amplitude relative to full scale (1.0 = 0 dBFS), identical on all channels unless perChannelGain given.
inline mats::AudioFrame sineFrame(double freqHz, double amplitude, double durationSec, int sampleRate, int channels, double startSec = 0.0,
                                  const std::vector<double>& perChannelGain = {}, double phase = 0.0) {
  mats::AudioFrame a;
  a.sampleRate = sampleRate;
  a.channels = channels;
  a.nbSamples = int(std::llround(durationSec * sampleRate));
  a.timeSec = startSec;
  a.pts = int64_t(std::llround(startSec * 90000.0));
  a.streamIndex = 1;
  a.samples.resize(size_t(a.nbSamples) * size_t(channels));
  const int64_t startSample = int64_t(std::llround(startSec * sampleRate));
  for (int i = 0; i < a.nbSamples; ++i) {
    const double v = amplitude * std::sin(2.0 * kPi * freqHz * double(startSample + i) / sampleRate + phase);
    for (int c = 0; c < channels; ++c) {
      const double g = c < int(perChannelGain.size()) ? perChannelGain[size_t(c)] : 1.0;
      a.samples[size_t(i) * size_t(channels) + size_t(c)] = float(v * g);
    }
  }
  return a;
}

inline double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

// Synthetic media source: 25 fps noise video with optional black / frozen ranges and a stereo tone with
// optional silent ranges. Frames are delivered interleaved in presentation order.
class SyntheticSource : public mats::FrameSource {
 public:
  struct Config {
    double durationSec = 8.0;
    double fps = 25.0;
    int width = 320, height = 240;
    int sampleRate = 48000, channels = 2, audioFrameSamples = 1024;
    double toneAmplitude = 0.1;  // -20 dBFS
    double toneFreq = 1000.0;
    std::vector<std::pair<double, double>> blackRanges;
    std::vector<std::pair<double, double>> freezeRanges;
    std::vector<std::pair<double, double>> silenceRanges;
    bool withVideo = true, withAudio = true;
    double audioOffsetSec = 0.0;  // audio start offset relative to video
    int64_t decodeErrors = 0;
    std::string container = "mov,mp4,m4a,3gp,3g2,mj2";
    std::string videoCodec = "h264", audioCodec = "aac";
    std::string path = "/tmp/synthetic_test.mp4";
  };

  explicit SyntheticSource(const Config& cfg) : cfg_(cfg) {
    desc_.path = cfg.path;
    desc_.container = cfg.container;
    desc_.durationSec = cfg.durationSec;
    desc_.bitrate = 2500000;
    if (cfg.withVideo) {
      mats::StreamDescriptor v;
      v.index = 0;
      v.kind = mats::StreamDescriptor::Kind::Video;
      v.codec = cfg.videoCodec;
      v.profile = "High";
      v.level = 40;
      v.width = cfg.width;
      v.height = cfg.height;
      v.frameRate = cfg.fps;
      v.pixelFormat = mats::PixelFormat::YUV420P;
      v.bitDepth = 8;
      v.bitrate = 2000000;
      v.durationSec = cfg.durationSec;
      desc_.streams.push_back(v);
    }
    if (cfg.withAudio) {
      mats::StreamDescriptor a;
      a.index = 1;
      a.kind = mats::StreamDescriptor::Kind::Audio;
      a.codec = cfg.audioCodec;
      a.sampleRate = cfg.sampleRate;
      a.channels = cfg.channels;
      a.channelLayout = cfg.channels == 2 ? "stereo" : "";
      a.bitrate = 128000;
      a.durationSec = cfg.durationSec;
      desc_.streams.push_back(a);
    }
  }

  const mats::MediaDescriptor& descriptor() const override { return desc_; }

  bool nextVideo(mats::VideoFrame* frame) override {
    const double t = double(videoIndex_) / cfg_.fps;
    if (!cfg_.withVideo || t >= cfg_.durationSec - 1e-9) return false;
    bool black = false, frozen = false;
    for (auto& r : cfg_.blackRanges) black = black || (t >= r.first - 1e-9 && t < r.second - 1e-9);
    for (auto& r : cfg_.freezeRanges) frozen = frozen || (t >= r.first - 1e-9 && t < r.second - 1e-9);
    if (black) *frame = flatFrame(cfg_.width, cfg_.height, 16, t)  /* limited-range black */;
    else if (frozen) *frame = noiseFrame(cfg_.width, cfg_.height, 777u, t);
    else *frame = noiseFrame(cfg_.width, cfg_.height, uint32_t(videoIndex_ + 1), t);
    frame->frameIndex = frame->displayIndex = videoIndex_;
    frame->pts = int64_t(std::llround(t * 90000.0));
    ++videoIndex_;
    return true;
  }

  bool nextAudio(mats::AudioFrame* frame) override {
    const double t = double(audioSample_) / cfg_.sampleRate;
    if (!cfg_.withAudio || t >= cfg_.durationSec - 1e-9) return false;
    const int n = int(std::min<int64_t>(cfg_.audioFrameSamples, int64_t(std::llround(cfg_.durationSec * cfg_.sampleRate)) - audioSample_));
    *frame = sineFrame(cfg_.toneFreq, cfg_.toneAmplitude, double(n) / cfg_.sampleRate, cfg_.sampleRate, cfg_.channels, t);
    frame->nbSamples = n;
    frame->samples.resize(size_t(n) * size_t(cfg_.channels));
    for (int i = 0; i < n; ++i) {
      const double st = t + double(i) / cfg_.sampleRate;
      bool silent = false;
      for (auto& r : cfg_.silenceRanges) silent = silent || (st >= r.first && st < r.second);
      if (silent)
        for (int c = 0; c < cfg_.channels; ++c) frame->samples[size_t(i) * size_t(cfg_.channels) + size_t(c)] = 0.0f;
    }
    frame->timeSec = t + cfg_.audioOffsetSec;
    frame->pts = int64_t(std::llround(frame->timeSec * 90000.0));
    frame->streamIndex = 1;
    audioSample_ += n;
    return true;
  }

  mats::StreamDescriptor::Kind next(mats::VideoFrame* video, mats::AudioFrame* audio) override {
    const double tv = cfg_.withVideo ? double(videoIndex_) / cfg_.fps : 1e18;
    const double ta = cfg_.withAudio ? double(audioSample_) / cfg_.sampleRate : 1e18;
    if (tv <= ta) {
      if (nextVideo(video)) return mats::StreamDescriptor::Kind::Video;
      if (nextAudio(audio)) return mats::StreamDescriptor::Kind::Audio;
      return mats::StreamDescriptor::Kind::Unknown;
    }
    if (nextAudio(audio)) return mats::StreamDescriptor::Kind::Audio;
    if (nextVideo(video)) return mats::StreamDescriptor::Kind::Video;
    return mats::StreamDescriptor::Kind::Unknown;
  }
  int64_t decodeErrors() const override { return cfg_.decodeErrors; }
  double progress() const override { return std::min(1.0, double(videoIndex_) / (cfg_.fps * cfg_.durationSec)); }

 private:
  Config cfg_;
  mats::MediaDescriptor desc_;
  int64_t videoIndex_ = 0;
  int64_t audioSample_ = 0;
};

}  // namespace qctest
