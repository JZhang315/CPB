// Per-frame content features for multi-stream comparison charts ("Luminance", "Movement", SI/TI) and a
// bitstream-only PSNR estimate. Qt-free.
#pragma once
#include <memory>
#include <string>

#include "mats/core/Frame.h"
#include "mats/core/Json.h"

namespace mats {
namespace quality {

// Spatial / temporal perceptual information per ITU-T P.910 (2008, 7.6/7.7) on the luma plane, in 8-bit units
// (higher bit depths are scaled to 8 bit so values are comparable across formats).
//   SI = std-dev over the Sobel gradient magnitude of the frame (border pixels excluded)
//   TI = std-dev over the pixel-wise difference to the previous frame
// Sequence SI/TI are the maxima over time (as defined by P.910); averages are reported too.
struct ContentFeatures {
  int64_t frameIndex = -1;
  double meanLuma = 0;      // average luma, 8-bit scale ("Luminance")
  double si = 0;            // spatial information
  double ti = 0;            // temporal information (0 for the first frame)
  double meanAbsDiff = 0;   // mean |Y(n) - Y(n-1)|, 8-bit scale ("Movement")
  bool hasPrevious = false;
  Json toJson() const;
};

class ContentAnalyzer {
 public:
  ContentAnalyzer();
  ~ContentAnalyzer();
  ContentAnalyzer(const ContentAnalyzer&) = delete;
  ContentAnalyzer& operator=(const ContentAnalyzer&) = delete;

  // Analyse the next frame (display order). Returns false for an invalid frame. Resolution changes reset the
  // temporal reference.
  bool process(const VideoFrame& frame, ContentFeatures* out);
  void reset();

  int64_t frames() const { return frames_; }
  double siMax() const { return siMax_; }
  double tiMax() const { return tiMax_; }
  double siAvg() const { return frames_ ? siSum_ / double(frames_) : 0.0; }
  double tiAvg() const { return tiFrames_ ? tiSum_ / double(tiFrames_) : 0.0; }
  double meanLumaAvg() const { return frames_ ? lumaSum_ / double(frames_) : 0.0; }
  Json summaryJson() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  int64_t frames_ = 0, tiFrames_ = 0;
  double siMax_ = 0, tiMax_ = 0, siSum_ = 0, tiSum_ = 0, lumaSum_ = 0;
};

// Bitstream-only PSNR estimate ("ePSNR") from the average quantiser of a picture, for codecs with the
// H.264-style QP scale (H.264, HEVC, VVC: Qstep = 2^((QP-4)/6), scaled by 2^(bitDepth-8)).
// Model: uniform quantisation noise of the transform coefficients, MSE = Qstep^2 / 12 * k, with k = 0.5
// accounting empirically for dead-zone rounding and skipped/zero blocks (calibrated loosely on x264/x265
// medium presets). This is a rough trend indicator (+/- several dB per picture), NOT a measurement; use the
// full-reference metrics whenever the source is available. Returns NaN for unsupported codecs.
// `codec` is a lower-case short name: "h264", "hevc", "vvc".
double estimatePsnrFromQp(const std::string& codec, double avgQp, int bitDepth = 8);

}  // namespace quality
}  // namespace mats
