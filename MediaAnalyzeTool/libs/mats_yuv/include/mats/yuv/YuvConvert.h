#pragma once
#include <cstdint>
#include <vector>

#include "mats/core/Frame.h"
#include "mats/core/Status.h"

namespace mats {
namespace yuv {

enum class ColorMatrix { Auto = 0, BT601, BT709, BT2020NCL };
enum class ColorRange { Auto = 0, Limited, Full };
// Which component to display. Color = full conversion; YOnly/UOnly/VOnly show the raw component as gray
// (chroma upsampled); ROnly/GOnly/BOnly show one RGB component as gray after conversion.
enum class ComponentView { Color = 0, YOnly, UOnly, VOnly, ROnly, GOnly, BOnly };
enum class ChromaUpsampling { Nearest = 0, Bilinear };
// How >8-bit samples are reduced to 8 bit: Shift = v >> (depth-8) (fast, what most viewers do);
// Scale = round(v * 255 / maxValue) (exact end points).
enum class DepthReduction { Shift = 0, Scale };

struct ConvertOptions {
  ColorMatrix matrix = ColorMatrix::Auto;   // Auto: frame.colorSpace (ISO code) else BT.709 for >= 720 lines, BT.601 below
  ColorRange range = ColorRange::Auto;      // Auto: frame.colorRange else limited
  ComponentView view = ComponentView::Color;
  ChromaUpsampling chroma = ChromaUpsampling::Nearest;
  DepthReduction depth = DepthReduction::Shift;
  double brightness = 0.0;  // added to luma (8-bit units) before the matrix
  double contrast = 1.0;    // luma gain around mid gray (128) before the matrix
};

// Resolves Auto matrix/range for a frame (used by toBgra8 and pixelValues).
ColorMatrix resolveMatrix(const VideoFrame& frame, ColorMatrix requested);
ColorRange resolveRange(const VideoFrame& frame, ColorRange requested);
// ISO 23001-8 matrix code -> ColorMatrix (1 = BT709, 5/6 = BT601, 9/10 = BT2020). Returns Auto if unknown.
ColorMatrix matrixFromIsoCode(int code);

// Converts any supported VideoFrame to 8-bit BGRA (little-endian 0xAARRGGBB per pixel, alpha = 255).
// *stride receives width*4. Integer fixed point implementation with lookup tables.
Status toBgra8(const VideoFrame& frame, std::vector<uint8_t>* bgra, int* stride, const ConvertOptions& options = ConvertOptions());

// Converts between pixel formats without resizing. Supported: any YUV/gray format (planar, semi-planar,
// packed, 8-16 bit) to any YUV/gray format (chroma 4:2:2 -> 4:2:0 by vertical averaging, 4:4:4 -> 4:2:x by
// averaging, upsampling by replication, bit depth change by rounding shift); any format -> RGB24/BGR24/RGBA/BGRA
// (matrix/range from the frame); RGB -> YUV (BT.601/709 limited depending on size).
Status convertFormat(const VideoFrame& in, PixelFormat out, VideoFrame* dst, const ConvertOptions& options = ConvertOptions());

// Copies a rectangle. x/y are rounded down and w/h rounded up to the chroma subsampling grid; the rectangle is
// clipped to the frame. Timing/metadata fields are copied from the input.
Status cropFrame(const VideoFrame& in, int x, int y, int w, int h, VideoFrame* dst);

// Simple software resizers (no FFmpeg). Work on every format (packed formats are converted to planar first
// and back where possible).
Status scaleFrameNearest(const VideoFrame& in, int outW, int outH, VideoFrame* dst);
Status scaleFrameBilinear(const VideoFrame& in, int outW, int outH, VideoFrame* dst);

// Copies all timing/metadata fields (not pixel data / dimensions / format) from src to dst.
void copyFrameMetadata(const VideoFrame& src, VideoFrame* dst);

}  // namespace yuv
}  // namespace mats
