#include "mats/core/Frame.h"

#include <cstring>

#include "mats/core/StringUtil.h"

namespace mats {

namespace {
// name, planes, bitDepth, bytesPerSample, chromaShiftX, chromaShiftY, packed, semiPlanar, hasChroma, isRgb
const PixelFormatInfo kInfos[] = {
    {"unknown", 0, 0, 0, 0, 0, false, false, false, false},
    {"yuv420p", 3, 8, 1, 1, 1, false, false, true, false},
    {"yuv422p", 3, 8, 1, 1, 0, false, false, true, false},
    {"yuv444p", 3, 8, 1, 0, 0, false, false, true, false},
    {"yuv420p10le", 3, 10, 2, 1, 1, false, false, true, false},
    {"yuv422p10le", 3, 10, 2, 1, 0, false, false, true, false},
    {"yuv444p10le", 3, 10, 2, 0, 0, false, false, true, false},
    {"yuv420p12le", 3, 12, 2, 1, 1, false, false, true, false},
    {"yuv422p12le", 3, 12, 2, 1, 0, false, false, true, false},
    {"yuv444p12le", 3, 12, 2, 0, 0, false, false, true, false},
    {"yuv420p16le", 3, 16, 2, 1, 1, false, false, true, false},
    {"nv12", 2, 8, 1, 1, 1, false, true, true, false},
    {"nv21", 2, 8, 1, 1, 1, false, true, true, false},
    {"p010le", 2, 10, 2, 1, 1, false, true, true, false},
    {"gray", 1, 8, 1, 0, 0, false, false, false, false},
    {"gray10le", 1, 10, 2, 0, 0, false, false, false, false},
    {"gray16le", 1, 16, 2, 0, 0, false, false, false, false},
    {"yuyv422", 1, 8, 1, 1, 0, true, false, true, false},
    {"uyvy422", 1, 8, 1, 1, 0, true, false, true, false},
    {"rgb24", 1, 8, 1, 0, 0, true, false, false, true},
    {"bgr24", 1, 8, 1, 0, 0, true, false, false, true},
    {"rgba", 1, 8, 1, 0, 0, true, false, false, true},
    {"bgra", 1, 8, 1, 0, 0, true, false, false, true},
};
constexpr int kFormatCount = int(sizeof(kInfos) / sizeof(kInfos[0]));
}  // namespace

const PixelFormatInfo& pixelFormatInfo(PixelFormat f) {
  int i = int(f);
  if (i < 0 || i >= kFormatCount) i = 0;
  return kInfos[i];
}

std::vector<PixelFormat> allPixelFormats() {
  std::vector<PixelFormat> v;
  for (int i = 1; i < kFormatCount; ++i) v.push_back(PixelFormat(i));
  return v;
}

PixelFormat pixelFormatFromName(const std::string& nameIn) {
  std::string n = toLower(trim(nameIn));
  // aliases
  if (n == "i420" || n == "yv12" || n == "iyuv" || n == "420" || n == "yuv420") return PixelFormat::YUV420P;
  if (n == "i422" || n == "yv16" || n == "422" || n == "yuv422") return PixelFormat::YUV422P;
  if (n == "i444" || n == "444" || n == "yuv444") return PixelFormat::YUV444P;
  if (n == "yuv420p10" || n == "i420_10" || n == "420p10" || n == "yuv420p10be") return PixelFormat::YUV420P10;
  if (n == "yuv422p10" || n == "422p10") return PixelFormat::YUV422P10;
  if (n == "yuv444p10" || n == "444p10") return PixelFormat::YUV444P10;
  if (n == "yuv420p12") return PixelFormat::YUV420P12;
  if (n == "yuv422p12") return PixelFormat::YUV422P12;
  if (n == "yuv444p12") return PixelFormat::YUV444P12;
  if (n == "yuv420p16") return PixelFormat::YUV420P16;
  if (n == "p010") return PixelFormat::P010;
  if (n == "y800" || n == "gray8" || n == "y8" || n == "grey") return PixelFormat::GRAY8;
  if (n == "gray10") return PixelFormat::GRAY10;
  if (n == "gray16" || n == "y16") return PixelFormat::GRAY16;
  if (n == "yuy2" || n == "yuyv" || n == "v422") return PixelFormat::YUYV422;
  if (n == "uyvy" || n == "2vuy") return PixelFormat::UYVY422;
  if (n == "rgb") return PixelFormat::RGB24;
  if (n == "bgr") return PixelFormat::BGR24;
  if (n == "argb" || n == "rgb32") return PixelFormat::RGBA;
  for (int i = 1; i < kFormatCount; ++i)
    if (n == kInfos[i].name) return PixelFormat(i);
  return PixelFormat::Unknown;
}

size_t rawFrameSize(PixelFormat f, int width, int height) {
  const PixelFormatInfo& info = pixelFormatInfo(f);
  if (width <= 0 || height <= 0 || f == PixelFormat::Unknown) return 0;
  if (info.packed) {
    if (info.isRgb) {
      int comps = (f == PixelFormat::RGBA || f == PixelFormat::BGRA) ? 4 : 3;
      return size_t(width) * size_t(height) * size_t(comps) * size_t(info.bytesPerSample);
    }
    return size_t(width) * size_t(height) * 2;  // 4:2:2 packed
  }
  size_t luma = size_t(width) * size_t(height) * size_t(info.bytesPerSample);
  if (!info.hasChroma) return luma;
  size_t cw = size_t((width + (1 << info.chromaShiftX) - 1) >> info.chromaShiftX);
  size_t ch = size_t((height + (1 << info.chromaShiftY) - 1) >> info.chromaShiftY);
  return luma + 2 * cw * ch * size_t(info.bytesPerSample);
}

int VideoFrame::planeWidth(int plane) const {
  const PixelFormatInfo& info = pixelFormatInfo(format);
  if (plane == 0) {
    if (info.packed) return width;
    return width;
  }
  if (!info.hasChroma) return 0;
  int cw = (width + (1 << info.chromaShiftX) - 1) >> info.chromaShiftX;
  return info.semiPlanar ? cw * 2 : cw;
}

int VideoFrame::planeHeight(int plane) const {
  const PixelFormatInfo& info = pixelFormatInfo(format);
  if (plane == 0) return height;
  if (!info.hasChroma) return 0;
  return (height + (1 << info.chromaShiftY) - 1) >> info.chromaShiftY;
}

void VideoFrame::allocate(int w, int h, PixelFormat f) {
  width = w;
  height = h;
  format = f;
  const PixelFormatInfo& info = pixelFormatInfo(f);
  for (int p = 0; p < 4; ++p) {
    planes[p].clear();
    stride[p] = 0;
  }
  if (!valid()) return;
  if (info.packed) {
    int comps = info.isRgb ? ((f == PixelFormat::RGBA || f == PixelFormat::BGRA) ? 4 : 3) : 2;
    stride[0] = w * comps * info.bytesPerSample;
    planes[0].assign(size_t(stride[0]) * size_t(h), 0);
    return;
  }
  for (int p = 0; p < info.planes; ++p) {
    stride[p] = planeWidth(p) * info.bytesPerSample;
    planes[p].assign(size_t(stride[p]) * size_t(planeHeight(p)), 0);
  }
}

int VideoFrame::sample(int plane, int x, int y) const {
  const PixelFormatInfo& info = pixelFormatInfo(format);
  if (info.packed) {
    if (plane < 0 || plane > 2 || x < 0 || y < 0 || x >= width || y >= height) return 0;
    const uint8_t* r = row(0, y);
    if (format == PixelFormat::YUYV422) {  // Y0 U Y1 V
      if (plane == 0) return r[x * 2];
      return r[(x & ~1) * 2 + (plane == 1 ? 1 : 3)];
    }
    if (format == PixelFormat::UYVY422) {  // U Y0 V Y1
      if (plane == 0) return r[x * 2 + 1];
      return r[(x & ~1) * 2 + (plane == 1 ? 0 : 2)];
    }
    int comps = (format == PixelFormat::RGBA || format == PixelFormat::BGRA) ? 4 : 3;
    return r[x * comps + plane];
  }
  if (plane < 0 || plane >= info.planes + (info.semiPlanar ? 1 : 0)) return 0;
  int memPlane = plane;
  int px = x, py = y;
  if (plane > 0) {
    px = x >> info.chromaShiftX;
    py = y >> info.chromaShiftY;
    if (info.semiPlanar) {
      memPlane = 1;
      bool swap = (format == PixelFormat::NV21);
      px = px * 2 + ((plane == 1) != swap ? 0 : 1);
    }
  }
  if (memPlane >= 4 || px < 0 || py < 0 || py >= planeHeight(memPlane)) return 0;
  const std::vector<uint8_t>& pl = planes[memPlane];
  size_t off = size_t(py) * size_t(stride[memPlane]) + size_t(px) * size_t(info.bytesPerSample);
  if (off + size_t(info.bytesPerSample) > pl.size()) return 0;
  if (info.bytesPerSample == 1) return pl[off];
  int v = pl[off] | (pl[off + 1] << 8);
  if (format == PixelFormat::P010) v >>= 6;
  return v;
}

void VideoFrame::setSample(int plane, int x, int y, int value) {
  const PixelFormatInfo& info = pixelFormatInfo(format);
  if (info.packed) return;  // not supported for packed formats
  int memPlane = plane;
  int px = x, py = y;
  if (plane > 0) {
    px = x >> info.chromaShiftX;
    py = y >> info.chromaShiftY;
    if (info.semiPlanar) {
      memPlane = 1;
      bool swap = (format == PixelFormat::NV21);
      px = px * 2 + ((plane == 1) != swap ? 0 : 1);
    }
  }
  if (memPlane >= 4 || px < 0 || py < 0 || py >= planeHeight(memPlane)) return;
  std::vector<uint8_t>& pl = planes[memPlane];
  size_t off = size_t(py) * size_t(stride[memPlane]) + size_t(px) * size_t(info.bytesPerSample);
  if (off + size_t(info.bytesPerSample) > pl.size()) return;
  if (info.bytesPerSample == 1) {
    pl[off] = uint8_t(value);
  } else {
    if (format == PixelFormat::P010) value <<= 6;
    pl[off] = uint8_t(value & 0xFF);
    pl[off + 1] = uint8_t((value >> 8) & 0xFF);
  }
}

size_t VideoFrame::totalBytes() const {
  size_t n = 0;
  for (const auto& p : planes) n += p.size();
  return n;
}

std::string VideoFrame::describe() const {
  return strf("%dx%d %s %d-bit pts=%lld type=%c key=%d", width, height, pixelFormatInfo(format).name, bitDepth(),
              static_cast<long long>(pts), char(pictType), keyFrame ? 1 : 0);
}

}  // namespace mats
