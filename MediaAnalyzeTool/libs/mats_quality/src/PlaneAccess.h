// Private helpers shared by the metric kernels: plane access for every PixelFormat, float planes, threading.
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <thread>
#include <vector>

#include "mats/core/Frame.h"

namespace mats {
namespace quality {
namespace detail {

// Strided view of one logical plane (Y/U/V or R/G/B component) of a VideoFrame. Works for planar,
// semi-planar and packed formats (step/offset in samples, 1 or 2 bytes per sample, P010 right shift).
struct PlaneRef {
  const uint8_t* data = nullptr;
  int stride = 0;   // bytes per row
  int w = 0, h = 0; // samples
  int bps = 1;      // bytes per sample
  int step = 1;     // samples between consecutive values of this component
  int offset = 0;   // sample offset of the first value in a row
  int shift = 0;    // right shift applied to 16-bit samples (P010: 6)
  int bitDepth = 8;
  bool valid() const { return data != nullptr && w > 0 && h > 0; }
  inline int at(int x, int y) const {
    const uint8_t* r = data + size_t(y) * size_t(stride);
    if (bps == 1) return r[x * step + offset];
    return reinterpret_cast<const uint16_t*>(r)[x * step + offset] >> shift;
  }
};

inline bool planeRef(const VideoFrame& f, int plane, PlaneRef* out) {
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  PlaneRef r;
  r.bps = info.bytesPerSample;
  r.bitDepth = info.bitDepth;
  if (info.packed) {
    if (f.planes[0].empty()) return false;
    r.data = f.planes[0].data();
    r.stride = f.stride[0];
    r.h = f.height;
    if (info.isRgb) {
      int comps = (f.format == PixelFormat::RGBA || f.format == PixelFormat::BGRA) ? 4 : 3;
      if (plane < 0 || plane >= 3) return false;
      r.w = f.width;
      r.step = comps;
      r.offset = plane;
    } else {
      bool yuyv = f.format == PixelFormat::YUYV422;
      if (plane == 0) {
        r.w = f.width;
        r.step = 2;
        r.offset = yuyv ? 0 : 1;
      } else if (plane == 1 || plane == 2) {
        r.w = (f.width + 1) >> 1;
        r.step = 4;
        r.offset = yuyv ? (plane == 1 ? 1 : 3) : (plane == 1 ? 0 : 2);
      } else {
        return false;
      }
    }
    *out = r;
    return true;
  }
  if (plane == 0) {
    if (f.planes[0].empty()) return false;
    r.data = f.planes[0].data();
    r.stride = f.stride[0];
    r.w = f.width;
    r.h = f.height;
  } else if ((plane == 1 || plane == 2) && info.hasChroma) {
    int mem = info.semiPlanar ? 1 : plane;
    if (f.planes[size_t(mem)].empty()) return false;
    r.data = f.planes[size_t(mem)].data();
    r.stride = f.stride[size_t(mem)];
    r.w = (f.width + (1 << info.chromaShiftX) - 1) >> info.chromaShiftX;
    r.h = (f.height + (1 << info.chromaShiftY) - 1) >> info.chromaShiftY;
    if (info.semiPlanar) {
      r.step = 2;
      bool swap = f.format == PixelFormat::NV21;
      r.offset = ((plane == 1) != swap) ? 0 : 1;
    }
  } else {
    return false;
  }
  if (f.format == PixelFormat::P010) r.shift = 6;
  *out = r;
  return true;
}

struct FloatPlane {
  int w = 0, h = 0;
  std::vector<float> v;
  float* row(int y) { return v.data() + size_t(y) * size_t(w); }
  const float* row(int y) const { return v.data() + size_t(y) * size_t(w); }
};

inline void toFloat(const PlaneRef& p, FloatPlane* out, float scale = 1.0f) {
  out->w = p.w;
  out->h = p.h;
  out->v.resize(size_t(p.w) * size_t(p.h));
  for (int y = 0; y < p.h; ++y) {
    float* d = out->row(y);
    const uint8_t* r = p.data + size_t(y) * size_t(p.stride);
    if (p.bps == 1) {
      for (int x = 0; x < p.w; ++x) d[x] = float(r[x * p.step + p.offset]) * scale;
    } else {
      const uint16_t* r16 = reinterpret_cast<const uint16_t*>(r);
      for (int x = 0; x < p.w; ++x) d[x] = float(r16[x * p.step + p.offset] >> p.shift) * scale;
    }
  }
}

inline int resolveThreads(int requested, int rows, int minRowsPerThread = 64) {
  int n = requested;
  if (n <= 0) {
    unsigned hc = std::thread::hardware_concurrency();
    n = hc == 0 ? 4 : int(std::min(hc, 16u));
  }
  int maxByRows = std::max(1, rows / std::max(1, minRowsPerThread));
  return std::max(1, std::min(n, maxByRows));
}

// Runs fn(begin, end) over [0, count) split into `threads` contiguous bands (fn runs on the calling thread
// when threads == 1).
inline void parallelBands(int count, int threads, const std::function<void(int, int, int)>& fn) {
  if (count <= 0) return;
  threads = std::max(1, std::min(threads, count));
  if (threads == 1) {
    fn(0, 0, count);
    return;
  }
  std::vector<std::thread> pool;
  pool.reserve(size_t(threads));
  for (int t = 0; t < threads; ++t) {
    int b = int(int64_t(count) * t / threads);
    int e = int(int64_t(count) * (t + 1) / threads);
    pool.emplace_back([=, &fn] { fn(t, b, e); });
  }
  for (auto& th : pool) th.join();
}

}  // namespace detail
}  // namespace quality
}  // namespace mats
