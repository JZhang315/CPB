#include "LumaUtil.h"

#include <algorithm>
#include <cmath>

namespace mats {
namespace qc {
namespace detail {

bool extractLuma(const VideoFrame& frame, int stride, LumaPlane* out) {
  if (!out || !frame.valid() || stride < 1) return false;
  const PixelFormatInfo& info = pixelFormatInfo(frame.format);
  if (info.planes <= 0 || frame.planes[0].empty()) return false;
  const int w = (frame.width + stride - 1) / stride;
  const int h = (frame.height + stride - 1) / stride;
  if (w <= 0 || h <= 0) return false;
  out->width = w;
  out->height = h;
  out->stride = stride;
  out->bitDepth = info.bitDepth > 0 ? info.bitDepth : 8;
  out->maxValue = (1 << out->bitDepth) - 1;
  out->data.resize(size_t(w) * size_t(h));

  const size_t plane0Size = frame.planes[0].size();
  const size_t rowBytes = size_t(frame.stride[0]);
  uint16_t* dst = out->data.data();

  if (info.isRgb) {
    const int comps = (frame.format == PixelFormat::RGBA || frame.format == PixelFormat::BGRA) ? 4 : 3;
    const bool bgr = (frame.format == PixelFormat::BGR24 || frame.format == PixelFormat::BGRA);
    for (int y = 0; y < h; ++y) {
      const size_t sy = size_t(y) * size_t(stride);
      if ((sy + 1) * rowBytes > plane0Size) return false;
      const uint8_t* row = frame.planes[0].data() + sy * rowBytes;
      for (int x = 0; x < w; ++x) {
        const uint8_t* px = row + size_t(x) * size_t(stride) * size_t(comps);
        int r = bgr ? px[2] : px[0];
        int g = px[1];
        int b = bgr ? px[0] : px[2];
        // BT.601 luma, full range
        int yv = (299 * r + 587 * g + 114 * b + 500) / 1000;
        dst[size_t(y) * size_t(w) + size_t(x)] = uint16_t(std::min(255, std::max(0, yv)));
      }
    }
    out->bitDepth = 8;
    out->maxValue = 255;
    return true;
  }
  if (info.packed) {  // YUYV / UYVY
    const int yOffset = (frame.format == PixelFormat::UYVY422) ? 1 : 0;
    for (int y = 0; y < h; ++y) {
      const size_t sy = size_t(y) * size_t(stride);
      if ((sy + 1) * rowBytes > plane0Size) return false;
      const uint8_t* row = frame.planes[0].data() + sy * rowBytes;
      for (int x = 0; x < w; ++x) dst[size_t(y) * size_t(w) + size_t(x)] = row[size_t(x) * size_t(stride) * 2 + size_t(yOffset)];
    }
    return true;
  }
  // planar / semi-planar: plane 0 is luma in all cases
  if (info.bytesPerSample == 1) {
    for (int y = 0; y < h; ++y) {
      const size_t sy = size_t(y) * size_t(stride);
      if (sy * rowBytes + size_t(frame.width) > plane0Size) return false;
      const uint8_t* row = frame.planes[0].data() + sy * rowBytes;
      uint16_t* d = dst + size_t(y) * size_t(w);
      if (stride == 1) {
        for (int x = 0; x < w; ++x) d[x] = row[x];
      } else {
        for (int x = 0; x < w; ++x) d[x] = row[size_t(x) * size_t(stride)];
      }
    }
    return true;
  }
  // 16-bit storage
  const int shift = (frame.format == PixelFormat::P010) ? 6 : 0;
  for (int y = 0; y < h; ++y) {
    const size_t sy = size_t(y) * size_t(stride);
    if (sy * rowBytes + size_t(frame.width) * 2 > plane0Size) return false;
    const uint8_t* row = frame.planes[0].data() + sy * rowBytes;
    uint16_t* d = dst + size_t(y) * size_t(w);
    for (int x = 0; x < w; ++x) {
      const uint8_t* p = row + size_t(x) * size_t(stride) * 2;
      d[x] = uint16_t((p[0] | (p[1] << 8)) >> shift);
    }
  }
  return true;
}

LumaStats lumaStats(const LumaPlane& p, double darkThreshold) {
  LumaStats s;
  if (!p.valid()) return s;
  const size_t n = p.data.size();
  double sum = 0.0, sumSq = 0.0;
  size_t dark = 0;
  uint16_t mn = 0xFFFF, mx = 0;
  for (size_t i = 0; i < n; ++i) {
    const uint16_t v = p.data[i];
    sum += v;
    sumSq += double(v) * double(v);
    if (double(v) < darkThreshold) ++dark;
    if (v < mn) mn = v;
    if (v > mx) mx = v;
  }
  s.mean = sum / double(n);
  double var = sumSq / double(n) - s.mean * s.mean;
  s.stddev = var > 0 ? std::sqrt(var) : 0.0;
  s.darkFraction = double(dark) / double(n);
  s.minValue = mn;
  s.maxValue = mx;
  return s;
}

double FrameClock::timeOf(const VideoFrame& f) {
  double t;
  if (f.timeSec >= 0.0) {
    t = f.timeSec;
  } else if (f.displayIndex >= 0) {
    t = double(f.displayIndex) / fps_;
  } else if (f.frameIndex >= 0) {
    t = double(f.frameIndex) / fps_;
  } else {
    t = double(count_) / fps_;
  }
  if (lastTime_ >= 0.0) {
    double d = t - lastTime_;
    if (d > 0.0 && d < 1.0) {
      // smooth estimate, robust against single outliers
      if (frameDuration_ <= 0.0) frameDuration_ = d;
      else if (d < frameDuration_ * 3.0) frameDuration_ = frameDuration_ * 0.9 + d * 0.1;
    }
  }
  lastTime_ = t;
  ++count_;
  return t;
}

}  // namespace detail
}  // namespace qc
}  // namespace mats
