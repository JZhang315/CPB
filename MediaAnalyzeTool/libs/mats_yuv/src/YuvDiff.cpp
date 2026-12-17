#include "mats/yuv/YuvDiff.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "mats/core/StringUtil.h"

namespace mats {
namespace yuv {

namespace {

Status checkPair(const VideoFrame& a, const VideoFrame& b) {
  if (!a.valid() || !b.valid()) return Status::Error("diff: invalid frame");
  if (a.width != b.width || a.height != b.height || a.format != b.format)
    return Status::Error("diff: frames differ in size or format (" + a.describe() + " vs " + b.describe() + ")");
  return Status::Ok();
}

// Number of logical planes (Y,U,V) of a format.
int logicalPlanes(PixelFormat f) {
  const PixelFormatInfo& info = pixelFormatInfo(f);
  if (info.isRgb) return (f == PixelFormat::RGBA || f == PixelFormat::BGRA) ? 4 : 3;
  return info.hasChroma ? 3 : 1;
}

int logicalPlaneWidth(const VideoFrame& f, int plane) {
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  if (plane == 0 || info.isRgb) return f.width;
  return (f.width + (1 << info.chromaShiftX) - 1) >> info.chromaShiftX;
}
int logicalPlaneHeight(const VideoFrame& f, int plane) {
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  if (plane == 0 || info.isRgb) return f.height;
  return (f.height + (1 << info.chromaShiftY) - 1) >> info.chromaShiftY;
}

// Direct access to a planar/semi-planar plane row for speed; falls back to sample() for packed formats.
struct PlaneAccess {
  const VideoFrame& f;
  int plane;
  bool fast;
  int memPlane = 0, step = 1, offset = 0, bps = 1, shift = 0;
  PlaneAccess(const VideoFrame& frame, int pl) : f(frame), plane(pl) {
    const PixelFormatInfo& info = pixelFormatInfo(frame.format);
    fast = !info.packed;
    bps = info.bytesPerSample;
    if (pl > 0 && info.semiPlanar) {
      memPlane = 1;
      step = 2;
      bool swap = frame.format == PixelFormat::NV21;
      offset = ((pl == 1) != swap) ? 0 : 1;
    } else {
      memPlane = pl;
    }
    if (frame.format == PixelFormat::P010) shift = 6;
  }
  inline int at(int x, int y) const {
    if (!fast) return f.sample(plane, x, y);
    const uint8_t* r = f.row(memPlane, y);
    if (bps == 1) return r[x * step + offset];
    return reinterpret_cast<const uint16_t*>(r)[x * step + offset] >> shift;
  }
};

struct PlaneWrite {
  VideoFrame& f;
  int plane;
  int memPlane = 0, step = 1, offset = 0, bps = 1, shift = 0;
  PlaneWrite(VideoFrame& frame, int pl) : f(frame), plane(pl) {
    const PixelFormatInfo& info = pixelFormatInfo(frame.format);
    bps = info.bytesPerSample;
    if (pl > 0 && info.semiPlanar) {
      memPlane = 1;
      step = 2;
      bool swap = frame.format == PixelFormat::NV21;
      offset = ((pl == 1) != swap) ? 0 : 1;
    } else {
      memPlane = pl;
    }
    if (frame.format == PixelFormat::P010) shift = 6;
  }
  inline void set(int x, int y, int v) {
    uint8_t* r = f.row(memPlane, y);
    if (bps == 1) r[x * step + offset] = uint8_t(v);
    else reinterpret_cast<uint16_t*>(r)[x * step + offset] = uint16_t(v << shift);
  }
};

// Blue -> cyan -> green -> yellow -> red ramp for t in [0,1].
void heatColor(double t, uint8_t* bgr) {
  t = std::min(1.0, std::max(0.0, t));
  double r, g, b;
  if (t < 0.25) { r = 0; g = t * 4; b = 1; }
  else if (t < 0.5) { r = 0; g = 1; b = 1 - (t - 0.25) * 4; }
  else if (t < 0.75) { r = (t - 0.5) * 4; g = 1; b = 0; }
  else { r = 1; g = 1 - (t - 0.75) * 4; b = 0; }
  bgr[0] = uint8_t(std::lround(b * 255));
  bgr[1] = uint8_t(std::lround(g * 255));
  bgr[2] = uint8_t(std::lround(r * 255));
}

}  // namespace

Status diffFrames(const VideoFrame& a, const VideoFrame& b, const DiffOptions& options, VideoFrame* out) {
  if (!out) return Status::Error("diffFrames: null output");
  Status s = checkPair(a, b);
  if (!s.ok()) return s;
  const PixelFormatInfo& info = pixelFormatInfo(a.format);
  VideoFrame result;
  result.allocate(a.width, a.height, a.format);
  copyFrameMetadata(a, &result);
  const int depth = info.bitDepth;
  const int maxv = (1 << depth) - 1;
  const int mid = 1 << (depth - 1);
  const bool signedMode = options.mode == DiffMode::SignedCentered;
  const double amp = options.amplification;
  if (info.packed) {
    // generic sample path, writes through setSample() are unsupported for packed -> produce planar equivalent
    PixelFormat planarFmt = info.isRgb ? a.format : PixelFormat::YUV422P;
    if (info.isRgb) {
      // treat the packed RGB plane as bytes
      int comps = (a.format == PixelFormat::RGBA || a.format == PixelFormat::BGRA) ? 4 : 3;
      for (int y = 0; y < a.height; ++y) {
        const uint8_t* ra = a.row(0, y);
        const uint8_t* rb = b.row(0, y);
        uint8_t* rd = result.row(0, y);
        for (int x = 0; x < a.width * comps; ++x) {
          int c = x % comps;
          if (comps == 4 && c == 3) { rd[x] = 255; continue; }
          if (options.plane >= 0 && c != options.plane) { rd[x] = signedMode ? uint8_t(mid) : 0; continue; }
          int d = int(ra[x]) - int(rb[x]);
          int v = signedMode ? int(std::lround(mid + d * amp)) : int(std::lround(std::abs(d) * amp));
          rd[x] = uint8_t(std::min(maxv, std::max(0, v)));
        }
      }
      *out = std::move(result);
      return Status::Ok();
    }
    VideoFrame pa, pb;
    s = convertFormat(a, planarFmt, &pa);
    if (!s.ok()) return s;
    s = convertFormat(b, planarFmt, &pb);
    if (!s.ok()) return s;
    return diffFrames(pa, pb, options, out);
  }
  int nplanes = logicalPlanes(a.format);
  for (int p = 0; p < nplanes; ++p) {
    PlaneAccess pa(a, p), pb(b, p);
    PlaneWrite pw(result, p);
    int pw_ = logicalPlaneWidth(a, p), ph = logicalPlaneHeight(a, p);
    bool selected = options.plane < 0 || options.plane == p;
    for (int y = 0; y < ph; ++y) {
      for (int x = 0; x < pw_; ++x) {
        int v;
        if (!selected) {
          v = p == 0 ? 0 : mid;
        } else {
          int d = pa.at(x, y) - pb.at(x, y);
          if (signedMode) v = int(std::lround(mid + d * amp));
          else v = int(std::lround(std::abs(d) * amp));
          v = std::min(maxv, std::max(0, v));
        }
        pw.set(x, y, v);
      }
    }
  }
  *out = std::move(result);
  return Status::Ok();
}

Status diffToBgra8(const VideoFrame& a, const VideoFrame& b, const DiffOptions& options, std::vector<uint8_t>* bgra, int* stride) {
  if (!bgra) return Status::Error("diffToBgra8: null output");
  Status s = checkPair(a, b);
  if (!s.ok()) return s;
  const PixelFormatInfo& info = pixelFormatInfo(a.format);
  if (info.packed && !info.isRgb) {
    VideoFrame pa, pb;
    s = convertFormat(a, PixelFormat::YUV422P, &pa);
    if (!s.ok()) return s;
    s = convertFormat(b, PixelFormat::YUV422P, &pb);
    if (!s.ok()) return s;
    return diffToBgra8(pa, pb, options, bgra, stride);
  }
  const int w = a.width, h = a.height;
  bgra->resize(size_t(w) * size_t(h) * 4);
  if (stride) *stride = w * 4;
  int plane = options.plane < 0 ? 0 : options.plane;
  if (plane >= logicalPlanes(a.format)) plane = 0;
  const int depth = info.bitDepth;
  const int maxv = (1 << depth) - 1;
  const double to8 = 255.0 / double(maxv);
  const double amp = options.amplification;
  int shiftX = 0, shiftY = 0;
  if (plane > 0 && !info.isRgb) {
    shiftX = info.chromaShiftX;
    shiftY = info.chromaShiftY;
  }
  if (info.isRgb) {
    int comps = (a.format == PixelFormat::RGBA || a.format == PixelFormat::BGRA) ? 4 : 3;
    int sel = options.plane;  // -1 = all channels (max of abs diff)
    for (int y = 0; y < h; ++y) {
      const uint8_t* ra = a.row(0, y);
      const uint8_t* rb = b.row(0, y);
      uint8_t* d = bgra->data() + size_t(y) * size_t(w) * 4;
      for (int x = 0; x < w; ++x) {
        int diff = 0;
        if (sel >= 0 && sel < comps) diff = int(ra[x * comps + sel]) - int(rb[x * comps + sel]);
        else for (int c = 0; c < std::min(comps, 3); ++c) diff = std::abs(int(ra[x * comps + c]) - int(rb[x * comps + c])) > std::abs(diff) ? int(ra[x * comps + c]) - int(rb[x * comps + c]) : diff;
        uint8_t* px = d + x * 4;
        if (options.mode == DiffMode::Heatmap) heatColor(std::abs(diff) * amp / 255.0, px);
        else {
          int v = options.mode == DiffMode::SignedCentered ? int(std::lround(128 + diff * amp)) : int(std::lround(std::abs(diff) * amp));
          px[0] = px[1] = px[2] = uint8_t(std::min(255, std::max(0, v)));
        }
        px[3] = 255;
      }
    }
    return Status::Ok();
  }
  PlaneAccess pa(a, plane), pb(b, plane);
  int pw = logicalPlaneWidth(a, plane), ph = logicalPlaneHeight(a, plane);
  for (int y = 0; y < h; ++y) {
    int sy = std::min(y >> shiftY, ph - 1);
    uint8_t* d = bgra->data() + size_t(y) * size_t(w) * 4;
    for (int x = 0; x < w; ++x) {
      int sx = std::min(x >> shiftX, pw - 1);
      int diff = pa.at(sx, sy) - pb.at(sx, sy);
      uint8_t* px = d + x * 4;
      if (options.mode == DiffMode::Heatmap) {
        heatColor(std::abs(diff) * to8 * amp / 255.0, px);
      } else if (options.mode == DiffMode::SignedCentered) {
        int v = int(std::lround(128.0 + diff * to8 * amp));
        px[0] = px[1] = px[2] = uint8_t(std::min(255, std::max(0, v)));
      } else {
        int v = int(std::lround(std::abs(diff) * to8 * amp));
        px[0] = px[1] = px[2] = uint8_t(std::min(255, v));
      }
      px[3] = 255;
    }
  }
  return Status::Ok();
}

Status computeDiffStats(const VideoFrame& a, const VideoFrame& b, DiffStats* out) {
  if (!out) return Status::Error("computeDiffStats: null output");
  Status s = checkPair(a, b);
  if (!s.ok()) return s;
  const PixelFormatInfo& info = pixelFormatInfo(a.format);
  if (info.packed && !info.isRgb) {
    VideoFrame pa, pb;
    s = convertFormat(a, PixelFormat::YUV422P, &pa);
    if (!s.ok()) return s;
    s = convertFormat(b, PixelFormat::YUV422P, &pb);
    if (!s.ok()) return s;
    return computeDiffStats(pa, pb, out);
  }
  DiffStats st;
  const int depth = info.bitDepth;
  const int maxv = (1 << depth) - 1;
  const int bins = std::min(1024, maxv + 1);
  int nplanes = std::min(3, logicalPlanes(a.format));
  st.planes = nplanes;
  for (int p = 0; p < nplanes; ++p) {
    PlaneDiffStats& ps = st.plane[p];
    ps.histogram = Histogram(0.0, double(maxv + 1), bins);
    ps.minAbs = maxv + 1;
    int pw = logicalPlaneWidth(a, p), ph = logicalPlaneHeight(a, p);
    int64_t sumAbs = 0, sumSigned = 0;
    if (info.isRgb) {
      int comps = (a.format == PixelFormat::RGBA || a.format == PixelFormat::BGRA) ? 4 : 3;
      for (int y = 0; y < ph; ++y) {
        const uint8_t* ra = a.row(0, y);
        const uint8_t* rb = b.row(0, y);
        for (int x = 0; x < pw; ++x) {
          int d = int(ra[x * comps + p]) - int(rb[x * comps + p]);
          int ad = std::abs(d);
          sumAbs += ad;
          sumSigned += d;
          if (ad) ++ps.differingSamples;
          if (ad < ps.minAbs) ps.minAbs = ad;
          if (ad > ps.maxAbs) { ps.maxAbs = ad; ps.maxX = x; ps.maxY = y; }
          ps.histogram.add(double(ad));
        }
      }
    } else {
      PlaneAccess pa(a, p), pb(b, p);
      for (int y = 0; y < ph; ++y) {
        for (int x = 0; x < pw; ++x) {
          int d = pa.at(x, y) - pb.at(x, y);
          int ad = std::abs(d);
          sumAbs += ad;
          sumSigned += d;
          if (ad) ++ps.differingSamples;
          if (ad < ps.minAbs) ps.minAbs = ad;
          if (ad > ps.maxAbs) { ps.maxAbs = ad; ps.maxX = x; ps.maxY = y; }
          ps.histogram.add(double(ad));
        }
      }
    }
    ps.totalSamples = int64_t(pw) * int64_t(ph);
    if (ps.totalSamples > 0) {
      ps.meanAbs = double(sumAbs) / double(ps.totalSamples);
      ps.meanSigned = double(sumSigned) / double(ps.totalSamples);
    }
    if (ps.minAbs > maxv) ps.minAbs = 0;
    if (ps.differingSamples) st.identical = false;
  }
  *out = st;
  return Status::Ok();
}

PixelValues pixelValues(const VideoFrame& frame, int x, int y, const ConvertOptions& options) {
  PixelValues pv;
  pv.x = x;
  pv.y = y;
  if (!frame.valid() || x < 0 || y < 0 || x >= frame.width || y >= frame.height) return pv;
  const PixelFormatInfo& info = pixelFormatInfo(frame.format);
  pv.bitDepth = info.bitDepth;
  pv.hasChroma = info.hasChroma || info.isRgb;
  pv.isRgb = info.isRgb;
  if (info.isRgb) {
    int comps, ri, gi, bi, ai;
    comps = (frame.format == PixelFormat::RGBA || frame.format == PixelFormat::BGRA) ? 4 : 3;
    ri = (frame.format == PixelFormat::RGB24 || frame.format == PixelFormat::RGBA) ? 0 : 2;
    gi = 1;
    bi = 2 - ri;
    ai = comps == 4 ? 3 : -1;
    (void)ai;
    const uint8_t* r = frame.row(0, y);
    pv.r = r[x * comps + ri];
    pv.g = r[x * comps + gi];
    pv.b = r[x * comps + bi];
    pv.yv = (77 * pv.r + 150 * pv.g + 29 * pv.b + 128) >> 8;
    pv.u = ((-43 * pv.r - 85 * pv.g + 128 * pv.b + 128) >> 8) + 128;
    pv.v = ((128 * pv.r - 107 * pv.g - 21 * pv.b + 128) >> 8) + 128;
  } else {
    pv.yv = frame.sample(0, x, y);
    if (info.hasChroma) {
      pv.u = frame.sample(1, x, y);
      pv.v = frame.sample(2, x, y);
    }
    // 8-bit RGB via the conversion engine on a 1x1 crop of the chroma block containing the pixel
    VideoFrame one;
    int bx = info.hasChroma ? (x & ~((1 << info.chromaShiftX) - 1)) : x;
    int by = info.hasChroma ? (y & ~((1 << info.chromaShiftY) - 1)) : y;
    int bw = info.hasChroma ? (1 << info.chromaShiftX) : 1;
    int bh = info.hasChroma ? (1 << info.chromaShiftY) : 1;
    if (cropFrame(frame, bx, by, bw, bh, &one).ok()) {
      std::vector<uint8_t> bgra;
      int stride = 0;
      ConvertOptions o = options;
      o.view = ComponentView::Color;
      o.chroma = ChromaUpsampling::Nearest;
      if (toBgra8(one, &bgra, &stride, o).ok()) {
        int ox = x - bx, oy = y - by;
        const uint8_t* px = bgra.data() + size_t(oy) * size_t(stride) + size_t(ox) * 4;
        pv.b = px[0];
        pv.g = px[1];
        pv.r = px[2];
      }
    }
  }
  pv.hex = strf("#%02X%02X%02X", pv.r, pv.g, pv.b);
  return pv;
}

}  // namespace yuv
}  // namespace mats
