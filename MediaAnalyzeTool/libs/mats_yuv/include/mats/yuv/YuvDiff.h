#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Stats.h"
#include "mats/core/Status.h"
#include "mats/yuv/YuvConvert.h"

namespace mats {
namespace yuv {

enum class DiffMode {
  Absolute = 0,      // |a-b| * amplification (0 = identical)
  SignedCentered,    // mid gray + (a-b) * amplification
  Heatmap,           // |a-b| * amplification mapped through a blue->cyan->green->yellow->red colour ramp (BGRA output only)
};

struct DiffOptions {
  int plane = -1;             // -1 = all planes (for the VideoFrame output) / luma (for BGRA output); 0,1,2 = Y,U,V
  double amplification = 1.0;
  DiffMode mode = DiffMode::Absolute;
};

// Produces a frame of the same format as the inputs containing the per-sample difference (Absolute or
// SignedCentered mode; Heatmap falls back to Absolute). When options.plane >= 0 the other planes are set to
// neutral (0 for luma, mid value for chroma). Inputs must have identical size and format; packed formats are
// supported via the generic sample path.
Status diffFrames(const VideoFrame& a, const VideoFrame& b, const DiffOptions& options, VideoFrame* out);

// Visualisation at luma resolution (chroma planes are upsampled by replication): BGRA 8-bit image.
Status diffToBgra8(const VideoFrame& a, const VideoFrame& b, const DiffOptions& options, std::vector<uint8_t>* bgra, int* stride);

struct PlaneDiffStats {
  int minAbs = 0;
  int maxAbs = 0;
  double meanAbs = 0.0;
  double meanSigned = 0.0;
  int64_t differingSamples = 0;
  int64_t totalSamples = 0;
  int maxX = 0, maxY = 0;     // location (in plane sample coordinates) of the largest absolute difference
  Histogram histogram{0.0, 256.0, 256};  // absolute difference histogram, range [0, maxValue+1)
};

struct DiffStats {
  int planes = 0;
  PlaneDiffStats plane[3];
  bool identical = true;
};

// Computes per plane difference statistics (histogram bins: 256 for 8-bit, 1024 for 10-bit, ...; capped at 1024).
Status computeDiffStats(const VideoFrame& a, const VideoFrame& b, DiffStats* out);

// Values of one pixel for the pixel inspector.
struct PixelValues {
  int x = 0, y = 0;
  int bitDepth = 8;
  bool hasChroma = true;
  bool isRgb = false;
  int yv = 0, u = 0, v = 0;     // native bit depth (for RGB frames: computed via the chosen matrix, 8-bit)
  int r = 0, g = 0, b = 0;      // 8-bit (via the chosen matrix for YUV frames)
  std::string hex;              // "#RRGGBB"
};
PixelValues pixelValues(const VideoFrame& frame, int x, int y, const ConvertOptions& options = ConvertOptions());

}  // namespace yuv
}  // namespace mats
