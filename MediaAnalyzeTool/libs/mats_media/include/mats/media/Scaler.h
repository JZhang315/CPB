#pragma once
#include <cstdint>
#include <memory>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"

namespace mats {
namespace media {

enum class ScaleAlgo { FastBilinear = 0, Bilinear, Bicubic, Lanczos, Area, Point };

// libswscale wrapper with a cached context. Not thread safe (one instance per thread).
class Scaler {
 public:
  Scaler();
  ~Scaler();
  Scaler(const Scaler&) = delete;
  Scaler& operator=(const Scaler&) = delete;

  // Converts/scales to outFmt and outW x outH (0 = keep the input size). Metadata is copied from the input.
  Status convert(const VideoFrame& in, PixelFormat outFmt, int outW, int outH, VideoFrame* out, ScaleAlgo algo = ScaleAlgo::Bicubic);
  // BGRA 8-bit for display (colour matrix/range from the frame's colorSpace/colorRange, defaults BT.601 for
  // SD, BT.709 above, limited range). stride = w*4.
  Status toBgra8(const VideoFrame& in, int w, int h, std::vector<uint8_t>* bgra, int* stride, ScaleAlgo algo = ScaleAlgo::Bilinear);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// One-shot helpers (allocate a context per call).
Status scaleFrame(const VideoFrame& in, PixelFormat outFmt, int outW, int outH, VideoFrame* out, ScaleAlgo algo = ScaleAlgo::Bicubic);
Status frameToBgra8(const VideoFrame& in, int w, int h, std::vector<uint8_t>* bgra, int* stride);

}  // namespace media
}  // namespace mats
