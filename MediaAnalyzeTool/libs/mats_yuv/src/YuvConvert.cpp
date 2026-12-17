#include "mats/yuv/YuvConvert.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "mats/core/StringUtil.h"

namespace mats {
namespace yuv {

// ------------------------------------------------------------------------------------------------- helpers

namespace {

inline uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v)); }
inline int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Coeffs {
  double kr, kb;
};

Coeffs coeffsFor(ColorMatrix m) {
  switch (m) {
    case ColorMatrix::BT601: return {0.299, 0.114};
    case ColorMatrix::BT2020NCL: return {0.2627, 0.0593};
    case ColorMatrix::BT709:
    default: return {0.2126, 0.0722};
  }
}

int isoCodeFor(ColorMatrix m) {
  switch (m) {
    case ColorMatrix::BT601: return 6;
    case ColorMatrix::BT2020NCL: return 9;
    case ColorMatrix::BT709: return 1;
    default: return 2;
  }
}

bool rgbComps(PixelFormat f, int* comps, int* ri, int* gi, int* bi, int* ai) {
  switch (f) {
    case PixelFormat::RGB24: *comps = 3; *ri = 0; *gi = 1; *bi = 2; *ai = -1; return true;
    case PixelFormat::BGR24: *comps = 3; *ri = 2; *gi = 1; *bi = 0; *ai = -1; return true;
    case PixelFormat::RGBA: *comps = 4; *ri = 0; *gi = 1; *bi = 2; *ai = 3; return true;
    case PixelFormat::BGRA: *comps = 4; *ri = 2; *gi = 1; *bi = 0; *ai = 3; return true;
    default: return false;
  }
}

// Fixed point (16.16) YUV->RGB lookup tables for 8-bit input.
struct YuvToRgbLut {
  int32_t y[256];
  int32_t rv[256], gu[256], gv[256], bu[256];
  uint8_t ylin[256];  // luma after brightness/contrast (for component views)
};

void buildLut(ColorMatrix matrix, ColorRange range, const ConvertOptions& opt, YuvToRgbLut* lut) {
  Coeffs c = coeffsFor(matrix);
  double kg = 1.0 - c.kr - c.kb;
  bool limited = (range != ColorRange::Full);
  double yGain = limited ? 255.0 / 219.0 : 1.0;
  double cGain = limited ? 255.0 / 224.0 : 1.0;
  double yOff = limited ? 16.0 : 0.0;
  double rv = 2.0 * (1.0 - c.kr) * cGain;
  double bu = 2.0 * (1.0 - c.kb) * cGain;
  double gu = -2.0 * c.kb * (1.0 - c.kb) / kg * cGain;
  double gv = -2.0 * c.kr * (1.0 - c.kr) / kg * cGain;
  for (int i = 0; i < 256; ++i) {
    double yv = (double(i) - 128.0) * opt.contrast + 128.0 + opt.brightness;
    yv = std::min(255.0, std::max(0.0, yv));
    lut->ylin[i] = uint8_t(std::lround(yv));
    lut->y[i] = int32_t(std::lround((yv - yOff) * yGain * 65536.0)) + 32768;
    double d = double(i) - 128.0;
    lut->rv[i] = int32_t(std::lround(d * rv * 65536.0));
    lut->gu[i] = int32_t(std::lround(d * gu * 65536.0));
    lut->gv[i] = int32_t(std::lround(d * gv * 65536.0));
    lut->bu[i] = int32_t(std::lround(d * bu * 65536.0));
  }
}

inline int reduce16(int v, int depth, DepthReduction mode) {
  if (depth <= 8) return v;
  if (mode == DepthReduction::Shift) return v >> (depth - 8);
  int maxv = (1 << depth) - 1;
  return (v * 255 + maxv / 2) / maxv;
}

// Fetches one row of plane `plane` (0 = Y, 1 = U, 2 = V) at plane resolution as 8-bit samples.
// count = number of samples to produce (plane width). Handles planar/semi-planar/packed formats.
void fetchRow8(const VideoFrame& f, int plane, int y, uint8_t* out, int count, DepthReduction mode) {
  const PixelFormatInfo& info = pixelFormatInfo(f.format);
  if (info.packed) {
    const uint8_t* r = f.row(0, y);
    if (f.format == PixelFormat::YUYV422) {
      if (plane == 0) {
        for (int x = 0; x < count; ++x) out[x] = r[x * 2];
      } else {
        int off = plane == 1 ? 1 : 3;
        for (int x = 0; x < count; ++x) out[x] = r[x * 4 + off];
      }
    } else if (f.format == PixelFormat::UYVY422) {
      if (plane == 0) {
        for (int x = 0; x < count; ++x) out[x] = r[x * 2 + 1];
      } else {
        int off = plane == 1 ? 0 : 2;
        for (int x = 0; x < count; ++x) out[x] = r[x * 4 + off];
      }
    } else {
      std::memset(out, 0, size_t(count));  // RGB handled elsewhere
    }
    return;
  }
  int memPlane = plane;
  int step = 1;
  int offset = 0;
  if (plane > 0 && info.semiPlanar) {
    memPlane = 1;
    step = 2;
    bool swap = (f.format == PixelFormat::NV21);
    offset = ((plane == 1) != swap) ? 0 : 1;
  }
  if (memPlane >= info.planes || f.planes[memPlane].empty()) {
    std::memset(out, 0, size_t(count));
    return;
  }
  const uint8_t* r = f.row(memPlane, y);
  if (info.bytesPerSample == 1) {
    if (step == 1) {
      std::memcpy(out, r, size_t(count));
    } else {
      for (int x = 0; x < count; ++x) out[x] = r[x * 2 + offset];
    }
    return;
  }
  // 16-bit storage
  const uint16_t* r16 = reinterpret_cast<const uint16_t*>(r);
  int depth = info.bitDepth;
  if (f.format == PixelFormat::P010) {
    // 10 bits in the high bits: top byte is already the 8-bit value
    for (int x = 0; x < count; ++x) {
      int v = r16[x * step + offset] >> 6;
      out[x] = uint8_t(reduce16(v, 10, mode));
    }
    return;
  }
  int maxv = (1 << depth) - 1;
  for (int x = 0; x < count; ++x) {
    int v = r16[x * step + offset];
    if (v > maxv) v = maxv;
    out[x] = uint8_t(reduce16(v, depth, mode));
  }
}

// Horizontal chroma upsampling cw -> w.
void upsampleRow(const uint8_t* c, int cw, uint8_t* out, int w, int shiftX, ChromaUpsampling mode) {
  if (shiftX == 0) {
    std::memcpy(out, c, size_t(std::min(w, cw)));
    for (int x = cw; x < w; ++x) out[x] = c[cw - 1];
    return;
  }
  if (mode == ChromaUpsampling::Nearest || cw < 2) {
    for (int x = 0; x < w; ++x) out[x] = c[std::min(x >> shiftX, cw - 1)];
    return;
  }
  // bilinear with centred chroma siting (chroma sample i covers luma 2i..2i+1)
  for (int x = 0; x < w; ++x) {
    int i = std::min(x >> 1, cw - 1);
    int j = (x & 1) ? std::min(i + 1, cw - 1) : std::max(i - 1, 0);
    out[x] = uint8_t((3 * c[i] + c[j] + 2) >> 2);
  }
}

struct RowFetcher {
  const VideoFrame& f;
  const PixelFormatInfo& info;
  int w, h, cw, ch;
  std::vector<uint8_t> yRow, cRowU0, cRowU1, cRowV0, cRowV1, uRow, vRow, tmp0, tmp1;
  int cachedCy0 = -1, cachedCy1 = -1;
  DepthReduction mode;
  ChromaUpsampling chroma;

  RowFetcher(const VideoFrame& frame, const ConvertOptions& opt)
      : f(frame), info(pixelFormatInfo(frame.format)), w(frame.width), h(frame.height), mode(opt.depth), chroma(opt.chroma) {
    cw = info.hasChroma ? ((w + (1 << info.chromaShiftX) - 1) >> info.chromaShiftX) : 0;
    ch = info.hasChroma ? ((h + (1 << info.chromaShiftY) - 1) >> info.chromaShiftY) : 0;
    yRow.resize(size_t(w));
    if (info.hasChroma) {
      cRowU0.resize(size_t(cw));
      cRowU1.resize(size_t(cw));
      cRowV0.resize(size_t(cw));
      cRowV1.resize(size_t(cw));
      tmp0.resize(size_t(cw));
      tmp1.resize(size_t(cw));
      uRow.resize(size_t(w));
      vRow.resize(size_t(w));
    }
  }

  // Produces luma (and chroma at luma resolution) for row y.
  void fetch(int y) {
    fetchRow8(f, 0, y, yRow.data(), w, mode);
    if (!info.hasChroma) return;
    int shiftY = info.chromaShiftY;
    if (shiftY == 0 || chroma == ChromaUpsampling::Nearest || ch < 2) {
      int cy = std::min(y >> shiftY, ch - 1);
      if (cy != cachedCy0) {
        fetchRow8(f, 1, cy, cRowU0.data(), cw, mode);
        fetchRow8(f, 2, cy, cRowV0.data(), cw, mode);
        cachedCy0 = cy;
      }
      upsampleRow(cRowU0.data(), cw, uRow.data(), w, info.chromaShiftX, chroma);
      upsampleRow(cRowV0.data(), cw, vRow.data(), w, info.chromaShiftX, chroma);
      return;
    }
    // vertical bilinear (4:2:0): luma row y uses chroma rows i=y>>1 and its neighbour with 3:1 weights
    int i = std::min(y >> 1, ch - 1);
    int j = (y & 1) ? std::min(i + 1, ch - 1) : std::max(i - 1, 0);
    if (cachedCy0 != i) {
      fetchRow8(f, 1, i, cRowU0.data(), cw, mode);
      fetchRow8(f, 2, i, cRowV0.data(), cw, mode);
      cachedCy0 = i;
    }
    if (cachedCy1 != j) {
      fetchRow8(f, 1, j, cRowU1.data(), cw, mode);
      fetchRow8(f, 2, j, cRowV1.data(), cw, mode);
      cachedCy1 = j;
    }
    for (int x = 0; x < cw; ++x) {
      tmp0[size_t(x)] = uint8_t((3 * cRowU0[size_t(x)] + cRowU1[size_t(x)] + 2) >> 2);
      tmp1[size_t(x)] = uint8_t((3 * cRowV0[size_t(x)] + cRowV1[size_t(x)] + 2) >> 2);
    }
    upsampleRow(tmp0.data(), cw, uRow.data(), w, info.chromaShiftX, chroma);
    upsampleRow(tmp1.data(), cw, vRow.data(), w, info.chromaShiftX, chroma);
  }
};

}  // namespace

// ------------------------------------------------------------------------------------------------- public helpers

ColorMatrix matrixFromIsoCode(int code) {
  switch (code) {
    case 1: return ColorMatrix::BT709;
    case 5:
    case 6: return ColorMatrix::BT601;
    case 9:
    case 10: return ColorMatrix::BT2020NCL;
    default: return ColorMatrix::Auto;
  }
}

ColorMatrix resolveMatrix(const VideoFrame& frame, ColorMatrix requested) {
  if (requested != ColorMatrix::Auto) return requested;
  ColorMatrix m = matrixFromIsoCode(frame.colorSpace);
  if (m != ColorMatrix::Auto) return m;
  return frame.height >= 720 ? ColorMatrix::BT709 : ColorMatrix::BT601;
}

ColorRange resolveRange(const VideoFrame& frame, ColorRange requested) {
  if (requested != ColorRange::Auto) return requested;
  if (frame.colorRange == 2) return ColorRange::Full;
  if (frame.colorRange == 1) return ColorRange::Limited;
  const PixelFormatInfo& info = pixelFormatInfo(frame.format);
  if (info.isRgb || !info.hasChroma) return ColorRange::Full;
  return ColorRange::Limited;
}

void copyFrameMetadata(const VideoFrame& src, VideoFrame* dst) {
  dst->pts = src.pts;
  dst->dts = src.dts;
  dst->timeSec = src.timeSec;
  dst->frameIndex = src.frameIndex;
  dst->displayIndex = src.displayIndex;
  dst->pictType = src.pictType;
  dst->keyFrame = src.keyFrame;
  dst->interlaced = src.interlaced;
  dst->topFieldFirst = src.topFieldFirst;
  dst->repeatPict = src.repeatPict;
  dst->pktSize = src.pktSize;
  dst->pktPos = src.pktPos;
  dst->codedPictureNumber = src.codedPictureNumber;
  dst->colorPrimaries = src.colorPrimaries;
  dst->colorTrc = src.colorTrc;
  dst->colorSpace = src.colorSpace;
  dst->colorRange = src.colorRange;
  dst->sarNum = src.sarNum;
  dst->sarDen = src.sarDen;
  dst->analysis = src.analysis;
}

// ------------------------------------------------------------------------------------------------- toBgra8

Status toBgra8(const VideoFrame& frame, std::vector<uint8_t>* bgra, int* stride, const ConvertOptions& options) {
  if (!bgra) return Status::Error("toBgra8: null output");
  if (!frame.valid()) return Status::Error("toBgra8: invalid frame");
  const PixelFormatInfo& info = pixelFormatInfo(frame.format);
  const int w = frame.width, h = frame.height;
  const int outStride = w * 4;
  bgra->resize(size_t(outStride) * size_t(h));
  if (stride) *stride = outStride;
  const ComponentView view = options.view;

  if (info.isRgb) {
    int comps = 4, ri = 2, gi = 1, bi = 0, ai = 3;
    rgbComps(frame.format, &comps, &ri, &gi, &bi, &ai);
    YuvToRgbLut lut;
    buildLut(ColorMatrix::BT709, ColorRange::Full, options, &lut);  // ylin used for brightness/contrast
    for (int y = 0; y < h; ++y) {
      const uint8_t* src = frame.row(0, y);
      uint8_t* dst = bgra->data() + size_t(y) * size_t(outStride);
      for (int x = 0; x < w; ++x) {
        int r = src[x * comps + ri], g = src[x * comps + gi], b = src[x * comps + bi];
        if (options.contrast != 1.0 || options.brightness != 0.0) {
          r = lut.ylin[r];
          g = lut.ylin[g];
          b = lut.ylin[b];
        }
        uint8_t* d = dst + x * 4;
        switch (view) {
          case ComponentView::Color: d[0] = uint8_t(b); d[1] = uint8_t(g); d[2] = uint8_t(r); break;
          case ComponentView::ROnly: d[0] = d[1] = d[2] = uint8_t(r); break;
          case ComponentView::GOnly: d[0] = d[1] = d[2] = uint8_t(g); break;
          case ComponentView::BOnly: d[0] = d[1] = d[2] = uint8_t(b); break;
          default: {  // Y/U/V views of an RGB frame: BT.601 full range
            int yy = (77 * r + 150 * g + 29 * b + 128) >> 8;
            int uu = ((-43 * r - 85 * g + 128 * b + 128) >> 8) + 128;
            int vv = ((128 * r - 107 * g - 21 * b + 128) >> 8) + 128;
            int val = view == ComponentView::YOnly ? yy : (view == ComponentView::UOnly ? uu : vv);
            d[0] = d[1] = d[2] = clamp8(val);
            break;
          }
        }
        d[3] = 255;
      }
    }
    return Status::Ok();
  }

  ColorMatrix matrix = resolveMatrix(frame, options.matrix);
  ColorRange range = resolveRange(frame, options.range);
  YuvToRgbLut lut;
  buildLut(matrix, range, options, &lut);
  RowFetcher fetch(frame, options);
  const bool hasChroma = info.hasChroma;

  for (int y = 0; y < h; ++y) {
    fetch.fetch(y);
    const uint8_t* Y = fetch.yRow.data();
    const uint8_t* U = hasChroma ? fetch.uRow.data() : nullptr;
    const uint8_t* V = hasChroma ? fetch.vRow.data() : nullptr;
    uint8_t* dst = bgra->data() + size_t(y) * size_t(outStride);
    switch (view) {
      case ComponentView::YOnly:
        for (int x = 0; x < w; ++x) {
          uint8_t v = lut.ylin[Y[x]];
          dst[x * 4] = dst[x * 4 + 1] = dst[x * 4 + 2] = v;
          dst[x * 4 + 3] = 255;
        }
        break;
      case ComponentView::UOnly:
      case ComponentView::VOnly: {
        const uint8_t* C = view == ComponentView::UOnly ? U : V;
        for (int x = 0; x < w; ++x) {
          uint8_t v = C ? C[x] : uint8_t(128);
          dst[x * 4] = dst[x * 4 + 1] = dst[x * 4 + 2] = v;
          dst[x * 4 + 3] = 255;
        }
        break;
      }
      default: {
        for (int x = 0; x < w; ++x) {
          int32_t yy = lut.y[Y[x]];
          int r, g, b;
          if (hasChroma) {
            int u = U[x], v = V[x];
            r = (yy + lut.rv[v]) >> 16;
            g = (yy + lut.gu[u] + lut.gv[v]) >> 16;
            b = (yy + lut.bu[u]) >> 16;
          } else {
            r = g = b = yy >> 16;
          }
          uint8_t* d = dst + x * 4;
          if (view == ComponentView::Color) {
            d[0] = clamp8(b);
            d[1] = clamp8(g);
            d[2] = clamp8(r);
          } else {
            uint8_t v = clamp8(view == ComponentView::ROnly ? r : (view == ComponentView::GOnly ? g : b));
            d[0] = d[1] = d[2] = v;
          }
          d[3] = 255;
        }
        break;
      }
    }
  }
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------------- convertFormat

namespace {

// Planar 16-bit intermediate at native depth.
struct Planar {
  int w = 0, h = 0;
  int cw = 0, ch = 0;
  int shiftX = 0, shiftY = 0;
  int depth = 8;
  bool hasChroma = false;
  std::vector<uint16_t> y, u, v;
  int isoMatrix = 2;  // colour space code when produced from RGB
  int isoRange = 0;
};

Status toPlanar(const VideoFrame& in, Planar* p, const ConvertOptions& opt) {
  const PixelFormatInfo& info = pixelFormatInfo(in.format);
  p->w = in.width;
  p->h = in.height;
  p->depth = info.bitDepth;
  p->isoMatrix = in.colorSpace;
  p->isoRange = in.colorRange;
  if (info.isRgb) {
    // RGB -> YUV 4:4:4 8-bit limited range
    ColorMatrix m = opt.matrix != ColorMatrix::Auto ? opt.matrix : (in.height >= 720 ? ColorMatrix::BT709 : ColorMatrix::BT601);
    Coeffs c = coeffsFor(m);
    double kg = 1.0 - c.kr - c.kb;
    int comps = 4, ri = 2, gi = 1, bi = 0, ai = 3;
    rgbComps(in.format, &comps, &ri, &gi, &bi, &ai);
    p->hasChroma = true;
    p->shiftX = p->shiftY = 0;
    p->cw = p->w;
    p->ch = p->h;
    p->depth = 8;
    p->isoMatrix = isoCodeFor(m);
    p->isoRange = 1;
    p->y.resize(size_t(p->w) * size_t(p->h));
    p->u.resize(p->y.size());
    p->v.resize(p->y.size());
    // fixed point 1.16
    const int32_t ky = int32_t(std::lround(c.kr * 219.0 / 255.0 * 65536.0));
    const int32_t kgy = int32_t(std::lround(kg * 219.0 / 255.0 * 65536.0));
    const int32_t kby = int32_t(std::lround(c.kb * 219.0 / 255.0 * 65536.0));
    const double cbScale = 224.0 / 255.0 / (2.0 * (1.0 - c.kb));
    const double crScale = 224.0 / 255.0 / (2.0 * (1.0 - c.kr));
    const int32_t cbR = int32_t(std::lround(-c.kr * cbScale * 65536.0));
    const int32_t cbG = int32_t(std::lround(-kg * cbScale * 65536.0));
    const int32_t cbB = int32_t(std::lround((1.0 - c.kb) * cbScale * 65536.0));
    const int32_t crR = int32_t(std::lround((1.0 - c.kr) * crScale * 65536.0));
    const int32_t crG = int32_t(std::lround(-kg * crScale * 65536.0));
    const int32_t crB = int32_t(std::lround(-c.kb * crScale * 65536.0));
    for (int yy = 0; yy < p->h; ++yy) {
      const uint8_t* src = in.row(0, yy);
      size_t base = size_t(yy) * size_t(p->w);
      for (int x = 0; x < p->w; ++x) {
        int r = src[x * comps + ri], g = src[x * comps + gi], b = src[x * comps + bi];
        int Y = ((ky * r + kgy * g + kby * b + 32768) >> 16) + 16;
        int U = ((cbR * r + cbG * g + cbB * b + 32768) >> 16) + 128;
        int V = ((crR * r + crG * g + crB * b + 32768) >> 16) + 128;
        p->y[base + size_t(x)] = uint16_t(clampInt(Y, 0, 255));
        p->u[base + size_t(x)] = uint16_t(clampInt(U, 0, 255));
        p->v[base + size_t(x)] = uint16_t(clampInt(V, 0, 255));
      }
    }
    return Status::Ok();
  }
  p->hasChroma = info.hasChroma;
  p->shiftX = info.chromaShiftX;
  p->shiftY = info.chromaShiftY;
  p->cw = info.hasChroma ? ((p->w + (1 << p->shiftX) - 1) >> p->shiftX) : 0;
  p->ch = info.hasChroma ? ((p->h + (1 << p->shiftY) - 1) >> p->shiftY) : 0;
  p->y.resize(size_t(p->w) * size_t(p->h));
  if (p->hasChroma) {
    p->u.resize(size_t(p->cw) * size_t(p->ch));
    p->v.resize(p->u.size());
  }
  if (info.packed) {
    for (int yy = 0; yy < p->h; ++yy) {
      const uint8_t* r = in.row(0, yy);
      uint16_t* Y = &p->y[size_t(yy) * size_t(p->w)];
      uint16_t* U = &p->u[size_t(yy) * size_t(p->cw)];
      uint16_t* V = &p->v[size_t(yy) * size_t(p->cw)];
      int yOff = in.format == PixelFormat::YUYV422 ? 0 : 1;
      int uOff = in.format == PixelFormat::YUYV422 ? 1 : 0;
      int vOff = in.format == PixelFormat::YUYV422 ? 3 : 2;
      for (int x = 0; x < p->w; ++x) Y[x] = r[x * 2 + yOff];
      for (int x = 0; x < p->cw; ++x) {
        U[x] = r[x * 4 + uOff];
        V[x] = r[x * 4 + vOff];
      }
    }
    return Status::Ok();
  }
  // planar / semi-planar
  for (int yy = 0; yy < p->h; ++yy) {
    const uint8_t* r = in.row(0, yy);
    uint16_t* Y = &p->y[size_t(yy) * size_t(p->w)];
    if (info.bytesPerSample == 1) {
      for (int x = 0; x < p->w; ++x) Y[x] = r[x];
    } else {
      const uint16_t* r16 = reinterpret_cast<const uint16_t*>(r);
      if (in.format == PixelFormat::P010) for (int x = 0; x < p->w; ++x) Y[x] = uint16_t(r16[x] >> 6);
      else for (int x = 0; x < p->w; ++x) Y[x] = r16[x];
    }
  }
  if (p->hasChroma) {
    for (int cy = 0; cy < p->ch; ++cy) {
      uint16_t* U = &p->u[size_t(cy) * size_t(p->cw)];
      uint16_t* V = &p->v[size_t(cy) * size_t(p->cw)];
      if (info.semiPlanar) {
        const uint8_t* r = in.row(1, cy);
        bool swap = in.format == PixelFormat::NV21;
        if (info.bytesPerSample == 1) {
          for (int x = 0; x < p->cw; ++x) {
            U[x] = r[x * 2 + (swap ? 1 : 0)];
            V[x] = r[x * 2 + (swap ? 0 : 1)];
          }
        } else {
          const uint16_t* r16 = reinterpret_cast<const uint16_t*>(r);
          int sh = in.format == PixelFormat::P010 ? 6 : 0;
          for (int x = 0; x < p->cw; ++x) {
            U[x] = uint16_t(r16[x * 2] >> sh);
            V[x] = uint16_t(r16[x * 2 + 1] >> sh);
          }
        }
      } else {
        const uint8_t* ru = in.row(1, cy);
        const uint8_t* rv = in.row(2, cy);
        if (info.bytesPerSample == 1) {
          for (int x = 0; x < p->cw; ++x) {
            U[x] = ru[x];
            V[x] = rv[x];
          }
        } else {
          const uint16_t* u16 = reinterpret_cast<const uint16_t*>(ru);
          const uint16_t* v16 = reinterpret_cast<const uint16_t*>(rv);
          for (int x = 0; x < p->cw; ++x) {
            U[x] = u16[x];
            V[x] = v16[x];
          }
        }
      }
    }
  }
  return Status::Ok();
}

// Changes one chroma plane's horizontal subsampling.
std::vector<uint16_t> resampleH(const std::vector<uint16_t>& src, int cw, int ch, int w, int oldShift, int newShift, int* newCw) {
  int ncw = (w + (1 << newShift) - 1) >> newShift;
  *newCw = ncw;
  std::vector<uint16_t> out(size_t(ncw) * size_t(ch));
  for (int y = 0; y < ch; ++y) {
    const uint16_t* s = &src[size_t(y) * size_t(cw)];
    uint16_t* d = &out[size_t(y) * size_t(ncw)];
    if (newShift > oldShift) {  // downsample by averaging pairs
      for (int x = 0; x < ncw; ++x) {
        int a = std::min(2 * x, cw - 1), b = std::min(2 * x + 1, cw - 1);
        d[x] = uint16_t((s[a] + s[b] + 1) >> 1);
      }
    } else {  // upsample by replication
      for (int x = 0; x < ncw; ++x) d[x] = s[std::min(x >> (oldShift - newShift), cw - 1)];
    }
  }
  return out;
}

std::vector<uint16_t> resampleV(const std::vector<uint16_t>& src, int cw, int ch, int h, int oldShift, int newShift, int* newCh) {
  int nch = (h + (1 << newShift) - 1) >> newShift;
  *newCh = nch;
  std::vector<uint16_t> out(size_t(cw) * size_t(nch));
  for (int y = 0; y < nch; ++y) {
    uint16_t* d = &out[size_t(y) * size_t(cw)];
    if (newShift > oldShift) {
      int a = std::min(2 * y, ch - 1), b = std::min(2 * y + 1, ch - 1);
      const uint16_t* s0 = &src[size_t(a) * size_t(cw)];
      const uint16_t* s1 = &src[size_t(b) * size_t(cw)];
      for (int x = 0; x < cw; ++x) d[x] = uint16_t((s0[x] + s1[x] + 1) >> 1);
    } else {
      const uint16_t* s = &src[size_t(std::min(y >> (oldShift - newShift), ch - 1)) * size_t(cw)];
      std::memcpy(d, s, size_t(cw) * 2);
    }
  }
  return out;
}

void resampleChroma(Planar* p, int newShiftX, int newShiftY) {
  if (!p->hasChroma) return;
  if (p->shiftX != newShiftX) {
    int ncw = 0;
    p->u = resampleH(p->u, p->cw, p->ch, p->w, p->shiftX, newShiftX, &ncw);
    p->v = resampleH(p->v, p->cw, p->ch, p->w, p->shiftX, newShiftX, &ncw);
    p->cw = ncw;
    p->shiftX = newShiftX;
  }
  if (p->shiftY != newShiftY) {
    int nch = 0;
    p->u = resampleV(p->u, p->cw, p->ch, p->h, p->shiftY, newShiftY, &nch);
    p->v = resampleV(p->v, p->cw, p->ch, p->h, p->shiftY, newShiftY, &nch);
    p->ch = nch;
    p->shiftY = newShiftY;
  }
}

void changeDepthVec(std::vector<uint16_t>& v, int from, int to, DepthReduction mode) {
  if (from == to) return;
  if (to > from) {
    int s = to - from;
    for (auto& x : v) x = uint16_t(x << s);
    return;
  }
  int s = from - to;
  int maxOut = (1 << to) - 1;
  if (mode == DepthReduction::Scale) {
    int maxIn = (1 << from) - 1;
    for (auto& x : v) x = uint16_t((int(x) * maxOut + maxIn / 2) / maxIn);
  } else {
    int round = 1 << (s - 1);
    for (auto& x : v) x = uint16_t(std::min(maxOut, (int(x) + round) >> s));
  }
}

void changeDepth(Planar* p, int to, DepthReduction mode) {
  if (p->depth == to) return;
  changeDepthVec(p->y, p->depth, to, mode);
  changeDepthVec(p->u, p->depth, to, mode);
  changeDepthVec(p->v, p->depth, to, mode);
  p->depth = to;
}

void addNeutralChroma(Planar* p, int shiftX, int shiftY) {
  p->hasChroma = true;
  p->shiftX = shiftX;
  p->shiftY = shiftY;
  p->cw = (p->w + (1 << shiftX) - 1) >> shiftX;
  p->ch = (p->h + (1 << shiftY) - 1) >> shiftY;
  uint16_t mid = uint16_t(1 << (p->depth - 1));
  p->u.assign(size_t(p->cw) * size_t(p->ch), mid);
  p->v.assign(size_t(p->cw) * size_t(p->ch), mid);
}

Status fromPlanar(const Planar& p, PixelFormat out, VideoFrame* dst) {
  const PixelFormatInfo& info = pixelFormatInfo(out);
  dst->allocate(p.w, p.h, out);
  if (info.packed) {
    if (!(out == PixelFormat::YUYV422 || out == PixelFormat::UYVY422)) return Status::Error("fromPlanar: unsupported packed output");
    if (p.depth != 8 || p.shiftX != 1 || p.shiftY != 0 || !p.hasChroma) return Status::Error("fromPlanar: packed 4:2:2 needs 8-bit 4:2:2 input");
    int yOff = out == PixelFormat::YUYV422 ? 0 : 1;
    int uOff = out == PixelFormat::YUYV422 ? 1 : 0;
    int vOff = out == PixelFormat::YUYV422 ? 3 : 2;
    for (int y = 0; y < p.h; ++y) {
      uint8_t* r = dst->row(0, y);
      const uint16_t* Y = &p.y[size_t(y) * size_t(p.w)];
      const uint16_t* U = &p.u[size_t(y) * size_t(p.cw)];
      const uint16_t* V = &p.v[size_t(y) * size_t(p.cw)];
      for (int x = 0; x < p.w; ++x) r[x * 2 + yOff] = uint8_t(Y[x]);
      for (int x = 0; x < p.cw; ++x) {
        r[x * 4 + uOff] = uint8_t(U[x]);
        r[x * 4 + vOff] = uint8_t(V[x]);
      }
    }
    return Status::Ok();
  }
  // luma
  for (int y = 0; y < p.h; ++y) {
    uint8_t* r = dst->row(0, y);
    const uint16_t* Y = &p.y[size_t(y) * size_t(p.w)];
    if (info.bytesPerSample == 1) {
      for (int x = 0; x < p.w; ++x) r[x] = uint8_t(Y[x]);
    } else {
      uint16_t* r16 = reinterpret_cast<uint16_t*>(r);
      if (out == PixelFormat::P010) for (int x = 0; x < p.w; ++x) r16[x] = uint16_t(Y[x] << 6);
      else std::memcpy(r16, Y, size_t(p.w) * 2);
    }
  }
  if (!info.hasChroma) return Status::Ok();
  if (!p.hasChroma || p.shiftX != info.chromaShiftX || p.shiftY != info.chromaShiftY) return Status::Error("fromPlanar: chroma layout mismatch");
  for (int cy = 0; cy < p.ch; ++cy) {
    const uint16_t* U = &p.u[size_t(cy) * size_t(p.cw)];
    const uint16_t* V = &p.v[size_t(cy) * size_t(p.cw)];
    if (info.semiPlanar) {
      uint8_t* r = dst->row(1, cy);
      bool swap = out == PixelFormat::NV21;
      if (info.bytesPerSample == 1) {
        for (int x = 0; x < p.cw; ++x) {
          r[x * 2 + (swap ? 1 : 0)] = uint8_t(U[x]);
          r[x * 2 + (swap ? 0 : 1)] = uint8_t(V[x]);
        }
      } else {
        uint16_t* r16 = reinterpret_cast<uint16_t*>(r);
        int sh = out == PixelFormat::P010 ? 6 : 0;
        for (int x = 0; x < p.cw; ++x) {
          r16[x * 2] = uint16_t(U[x] << sh);
          r16[x * 2 + 1] = uint16_t(V[x] << sh);
        }
      }
    } else {
      uint8_t* ru = dst->row(1, cy);
      uint8_t* rv = dst->row(2, cy);
      if (info.bytesPerSample == 1) {
        for (int x = 0; x < p.cw; ++x) {
          ru[x] = uint8_t(U[x]);
          rv[x] = uint8_t(V[x]);
        }
      } else {
        std::memcpy(ru, U, size_t(p.cw) * 2);
        std::memcpy(rv, V, size_t(p.cw) * 2);
      }
    }
  }
  return Status::Ok();
}

Status bgraToRgbFormat(const std::vector<uint8_t>& bgra, int w, int h, PixelFormat out, VideoFrame* dst) {
  int comps = 4, ri = 2, gi = 1, bi = 0, ai = 3;
  if (!rgbComps(out, &comps, &ri, &gi, &bi, &ai)) return Status::Error("not an RGB format");
  dst->allocate(w, h, out);
  for (int y = 0; y < h; ++y) {
    const uint8_t* s = bgra.data() + size_t(y) * size_t(w) * 4;
    uint8_t* d = dst->row(0, y);
    for (int x = 0; x < w; ++x) {
      d[x * comps + bi] = s[x * 4];
      d[x * comps + gi] = s[x * 4 + 1];
      d[x * comps + ri] = s[x * 4 + 2];
      if (ai >= 0) d[x * comps + ai] = 255;
    }
  }
  return Status::Ok();
}

}  // namespace

Status convertFormat(const VideoFrame& in, PixelFormat out, VideoFrame* dst, const ConvertOptions& options) {
  if (!dst) return Status::Error("convertFormat: null output");
  if (!in.valid()) return Status::Error("convertFormat: invalid input frame");
  if (out == PixelFormat::Unknown) return Status::Error("convertFormat: unknown target format");
  const PixelFormatInfo& oi = pixelFormatInfo(out);
  const PixelFormatInfo& ii = pixelFormatInfo(in.format);
  VideoFrame result;
  if (in.format == out) {
    result = in;
    *dst = std::move(result);
    return Status::Ok();
  }
  if (oi.isRgb) {
    std::vector<uint8_t> bgra;
    int stride = 0;
    ConvertOptions o = options;
    o.view = ComponentView::Color;
    Status s = toBgra8(in, &bgra, &stride, o);
    if (!s.ok()) return s;
    s = bgraToRgbFormat(bgra, in.width, in.height, out, &result);
    if (!s.ok()) return s;
    copyFrameMetadata(in, &result);
    result.colorRange = 2;
    *dst = std::move(result);
    return Status::Ok();
  }
  Planar p;
  Status s = toPlanar(in, &p, options);
  if (!s.ok()) return s;
  changeDepth(&p, oi.bitDepth, options.depth);
  if (oi.hasChroma) {
    if (!p.hasChroma) addNeutralChroma(&p, oi.chromaShiftX, oi.chromaShiftY);
    else resampleChroma(&p, oi.chromaShiftX, oi.chromaShiftY);
  }
  s = fromPlanar(p, out, &result);
  if (!s.ok()) return s;
  copyFrameMetadata(in, &result);
  if (ii.isRgb) {
    result.colorSpace = p.isoMatrix;
    result.colorRange = p.isoRange;
  }
  *dst = std::move(result);
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------------- cropFrame

Status cropFrame(const VideoFrame& in, int x, int y, int w, int h, VideoFrame* dst) {
  if (!dst) return Status::Error("cropFrame: null output");
  if (!in.valid()) return Status::Error("cropFrame: invalid input");
  const PixelFormatInfo& info = pixelFormatInfo(in.format);
  int ax = info.hasChroma ? ((1 << info.chromaShiftX) - 1) : 0;
  int ay = info.hasChroma ? ((1 << info.chromaShiftY) - 1) : 0;
  if (info.packed && info.hasChroma) ax = 1;
  x = clampInt(x, 0, in.width) & ~ax;
  y = clampInt(y, 0, in.height) & ~ay;
  if (w <= 0) w = in.width - x;
  if (h <= 0) h = in.height - y;
  w = std::min(w, in.width - x);
  h = std::min(h, in.height - y);
  if (w <= 0 || h <= 0) return Status::Error("cropFrame: empty rectangle");
  VideoFrame result;
  result.allocate(w, h, in.format);
  copyFrameMetadata(in, &result);
  if (info.packed) {
    int comps = info.isRgb ? ((in.format == PixelFormat::RGBA || in.format == PixelFormat::BGRA) ? 4 : 3) : 2;
    int bpp = comps * info.bytesPerSample;
    for (int r = 0; r < h; ++r) std::memcpy(result.row(0, r), in.row(0, y + r) + size_t(x) * size_t(bpp), size_t(w) * size_t(bpp));
    *dst = std::move(result);
    return Status::Ok();
  }
  for (int r = 0; r < h; ++r) std::memcpy(result.row(0, r), in.row(0, y + r) + size_t(x) * size_t(info.bytesPerSample), size_t(w) * size_t(info.bytesPerSample));
  if (info.hasChroma) {
    int cx = x >> info.chromaShiftX, cy = y >> info.chromaShiftY;
    int cw = result.planeWidth(1);  // samples (x2 for semi-planar)
    int chh = result.planeHeight(1);
    int sampleOff = info.semiPlanar ? cx * 2 : cx;
    for (int pl = 1; pl < info.planes; ++pl) {
      for (int r = 0; r < chh; ++r)
        std::memcpy(result.row(pl, r), in.row(pl, cy + r) + size_t(sampleOff) * size_t(info.bytesPerSample), size_t(cw) * size_t(info.bytesPerSample));
    }
  }
  *dst = std::move(result);
  return Status::Ok();
}

// ------------------------------------------------------------------------------------------------- scaling

namespace {

template <typename T>
void scalePlaneNearest(const uint8_t* src, int srcStride, int sw, int sh, uint8_t* dst, int dstStride, int dw, int dh, int comps) {
  std::vector<int> xmap(static_cast<size_t>(dw));
  for (int x = 0; x < dw; ++x) xmap[size_t(x)] = std::min(sw - 1, int((int64_t(x) * sw) / dw));
  for (int y = 0; y < dh; ++y) {
    int sy = std::min(sh - 1, int((int64_t(y) * sh) / dh));
    const T* s = reinterpret_cast<const T*>(src + size_t(sy) * size_t(srcStride));
    T* d = reinterpret_cast<T*>(dst + size_t(y) * size_t(dstStride));
    for (int x = 0; x < dw; ++x) {
      int sx = xmap[size_t(x)];
      for (int c = 0; c < comps; ++c) d[x * comps + c] = s[sx * comps + c];
    }
  }
}

template <typename T>
void scalePlaneBilinear(const uint8_t* src, int srcStride, int sw, int sh, uint8_t* dst, int dstStride, int dw, int dh, int comps) {
  std::vector<int> x0(static_cast<size_t>(dw)), x1(static_cast<size_t>(dw)), fx(static_cast<size_t>(dw));
  for (int x = 0; x < dw; ++x) {
    double sx = (double(x) + 0.5) * double(sw) / double(dw) - 0.5;
    if (sx < 0) sx = 0;
    int ix = int(sx);
    if (ix > sw - 1) ix = sw - 1;
    x0[size_t(x)] = ix;
    x1[size_t(x)] = std::min(ix + 1, sw - 1);
    fx[size_t(x)] = int((sx - ix) * 256.0);
  }
  for (int y = 0; y < dh; ++y) {
    double sy = (double(y) + 0.5) * double(sh) / double(dh) - 0.5;
    if (sy < 0) sy = 0;
    int iy = int(sy);
    if (iy > sh - 1) iy = sh - 1;
    int iy1 = std::min(iy + 1, sh - 1);
    int fy = int((sy - iy) * 256.0);
    const T* s0 = reinterpret_cast<const T*>(src + size_t(iy) * size_t(srcStride));
    const T* s1 = reinterpret_cast<const T*>(src + size_t(iy1) * size_t(srcStride));
    T* d = reinterpret_cast<T*>(dst + size_t(y) * size_t(dstStride));
    for (int x = 0; x < dw; ++x) {
      int a = x0[size_t(x)], b = x1[size_t(x)], f = fx[size_t(x)];
      for (int c = 0; c < comps; ++c) {
        int top = s0[a * comps + c] * (256 - f) + s0[b * comps + c] * f;
        int bot = s1[a * comps + c] * (256 - f) + s1[b * comps + c] * f;
        int v = (top * (256 - fy) + bot * fy + 32768) >> 16;
        d[x * comps + c] = T(v);
      }
    }
  }
}

Status scaleGeneric(const VideoFrame& in, int outW, int outH, VideoFrame* dst, bool bilinear) {
  if (!dst) return Status::Error("scaleFrame: null output");
  if (!in.valid() || outW <= 0 || outH <= 0) return Status::Error("scaleFrame: invalid arguments");
  const PixelFormatInfo& info = pixelFormatInfo(in.format);
  if (info.packed && !info.isRgb) {
    // packed 4:2:2 -> planar, scale, back
    VideoFrame planar, scaled;
    Status s = convertFormat(in, PixelFormat::YUV422P, &planar);
    if (!s.ok()) return s;
    s = scaleGeneric(planar, outW, outH, &scaled, bilinear);
    if (!s.ok()) return s;
    return convertFormat(scaled, in.format, dst);
  }
  VideoFrame result;
  result.allocate(outW, outH, in.format);
  copyFrameMetadata(in, &result);
  int memPlanes = info.packed ? 1 : info.planes;
  for (int p = 0; p < memPlanes; ++p) {
    int comps = 1;
    if (info.packed) comps = (in.format == PixelFormat::RGBA || in.format == PixelFormat::BGRA) ? 4 : 3;
    else if (p > 0 && info.semiPlanar) comps = 2;
    int sw = info.packed ? in.width : in.planeWidth(p) / comps;
    int sh = in.planeHeight(p);
    int dw = info.packed ? outW : result.planeWidth(p) / comps;
    int dh = result.planeHeight(p);
    if (info.bytesPerSample == 1) {
      if (bilinear) scalePlaneBilinear<uint8_t>(in.planes[p].data(), in.stride[p], sw, sh, result.planes[p].data(), result.stride[p], dw, dh, comps);
      else scalePlaneNearest<uint8_t>(in.planes[p].data(), in.stride[p], sw, sh, result.planes[p].data(), result.stride[p], dw, dh, comps);
    } else {
      if (bilinear) scalePlaneBilinear<uint16_t>(in.planes[p].data(), in.stride[p], sw, sh, result.planes[p].data(), result.stride[p], dw, dh, comps);
      else scalePlaneNearest<uint16_t>(in.planes[p].data(), in.stride[p], sw, sh, result.planes[p].data(), result.stride[p], dw, dh, comps);
    }
  }
  *dst = std::move(result);
  return Status::Ok();
}

}  // namespace

Status scaleFrameNearest(const VideoFrame& in, int outW, int outH, VideoFrame* dst) { return scaleGeneric(in, outW, outH, dst, false); }
Status scaleFrameBilinear(const VideoFrame& in, int outW, int outH, VideoFrame* dst) { return scaleGeneric(in, outW, outH, dst, true); }

}  // namespace yuv
}  // namespace mats
