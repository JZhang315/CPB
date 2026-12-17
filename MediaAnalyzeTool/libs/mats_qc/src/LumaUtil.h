// Internal helpers shared by the video detectors (not part of the public API).
#pragma once
#include <cstdint>
#include <vector>

#include "mats/core/Frame.h"

namespace mats {
namespace qc {
namespace detail {

// Sub-sampled luma plane extracted from any supported VideoFrame pixel format.
// Values are kept at the native bit depth (maxValue = 2^bitDepth - 1); RGB formats are converted
// to BT.601 luma at 8-bit full range.
struct LumaPlane {
  int width = 0;      // samples per row after sub-sampling
  int height = 0;
  int stride = 1;     // sub-sampling step used (source pixels per sample)
  int bitDepth = 8;
  int maxValue = 255;
  std::vector<uint16_t> data;

  uint16_t at(int x, int y) const { return data[size_t(y) * size_t(width) + size_t(x)]; }
  bool valid() const { return width > 0 && height > 0 && data.size() == size_t(width) * size_t(height); }
  double normalize(double v) const { return maxValue > 0 ? v / double(maxValue) : 0.0; }
};

// Extracts luma on a grid with step `stride` (>= 1). Returns false for unsupported/invalid frames.
bool extractLuma(const VideoFrame& frame, int stride, LumaPlane* out);

// Fraction of samples strictly below `threshold` (native units) plus mean luma.
struct LumaStats {
  double mean = 0.0;         // native units
  double stddev = 0.0;
  double darkFraction = 0.0; // samples < darkThreshold
  double minValue = 0.0;
  double maxValue = 0.0;
};
LumaStats lumaStats(const LumaPlane& p, double darkThreshold);

// Derives a presentation time for a frame: timeSec if known, else frameIndex/fps, else counter/fps.
class FrameClock {
 public:
  explicit FrameClock(double fallbackFps = 25.0) : fps_(fallbackFps > 0 ? fallbackFps : 25.0) {}
  void setFallbackFrameRate(double fps) {
    if (fps > 0) fps_ = fps;
  }
  double fallbackFrameRate() const { return fps_; }
  // Returns the time of this frame and updates the internal estimate of the frame duration.
  double timeOf(const VideoFrame& f);
  // Estimated frame duration (median-ish of recent deltas, or 1/fps).
  double frameDuration() const { return frameDuration_ > 0 ? frameDuration_ : 1.0 / fps_; }
  double lastTime() const { return lastTime_; }
  int64_t count() const { return count_; }
  void reset() {
    count_ = 0;
    lastTime_ = -1.0;
    frameDuration_ = 0.0;
  }

 private:
  double fps_;
  int64_t count_ = 0;
  double lastTime_ = -1.0;
  double frameDuration_ = 0.0;
};

}  // namespace detail
}  // namespace qc
}  // namespace mats
